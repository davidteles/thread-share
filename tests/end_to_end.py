# /// script
# requires-python = ">=3.11"
# dependencies = ["pytest>=8", "pytest-xdist>=3", "psutil>=6", "zeroconf>=0.140", "zxing-cpp>=2.2", "pillow>=10"]
# ///
"""Runs the real programs against each other over this computer's own network.

uv run tests/end_to_end.py build/checked
"""

import os
import pty
import random
import re
import signal
import socket
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent))
from harness import EXAMPLE, fetch, own_addresses, start, wait_for, wrong_code

BUILD = Path(os.environ.get("BUILD", "build/checked")).resolve()


@pytest.fixture
def share():
    running = start(BUILD)
    yield running
    running.stop()


def test_right_code_hands_over_exactly_the_same_network(share):
    assert share.values["network"] == "ESP-BR-4760"
    assert share.values["channel"] == "14"
    assert re.fullmatch(r"\d{9}", share.code)
    assert fetch(BUILD, share) == EXAMPLE
    assert share.finish() == (0, ["state=connected", "state=handed_over", "state=done"])


def test_every_step_is_shown_on_a_busy_computer():
    """The other device can answer so fast that everything happens between two looks at the clock."""

    def exchange(_) -> tuple[int, list[str]]:
        share = start(BUILD)
        try:
            assert fetch(BUILD, share) == EXAMPLE
            return share.finish()
        finally:
            share.stop()

    with ThreadPoolExecutor(16) as pool:
        for result in pool.map(exchange, range(200)):
            assert result == (0, ["state=connected", "state=handed_over", "state=done"])


def test_a_computer_that_freezes_for_a_moment_does_not_break_it():
    """Freezes one of the two sides somewhere in the exchange, so that messages arrive late and twice."""

    def exchange(seed: int) -> str | None:
        rng = random.Random(seed)
        share = start(BUILD)
        try:
            with ThreadPoolExecutor(1) as other_side:
                result = other_side.submit(fetch, BUILD, share)
                time.sleep(rng.uniform(0, 0.05))
                share.process.send_signal(signal.SIGSTOP)
                time.sleep(rng.uniform(0.3, 1.8))
                share.process.send_signal(signal.SIGCONT)
                return result.result()
        finally:
            share.stop()

    with ThreadPoolExecutor(16) as pool:
        assert set(pool.map(exchange, range(48))) == {EXAMPLE}


def test_the_log_tells_what_happened_without_secrets(tmp_path):
    log = tmp_path / "bug report.log"
    share = start(BUILD, "--log", str(log), hidden=False)
    wait_for(lambda: "announced on the network" in log.read_text(), 10, "the announcement")
    assert fetch(BUILD, share, wrong_code(share.code)) is None
    assert fetch(BUILD, share) == EXAMPLE
    assert share.finish()[0] == 0
    text = log.read_text()
    for expected in ["on channel 14", "counted as a wrong code", "the code is right", "POST c/ag", "state: done"]:
        assert expected in text, text

    dataset = bytes.fromhex(EXAMPLE)
    secrets = [share.code, share.code.encode().hex(), "ESP-BR", "127.0.0.1", *own_addresses(), socket.gethostname()]
    # Every run of four bytes of the network's details, as hex and as text.
    secrets += [dataset[i : i + 4].hex() for i in range(len(dataset) - 3)]
    found = [secret for secret in secrets if secret.lower() in text.lower()]
    assert not found, text


def test_a_log_that_cannot_be_written_is_reported(tmp_path):
    result = subprocess.run(
        [BUILD / "thread-share", "--log", tmp_path / "missing" / "file.log"],
        input=EXAMPLE,
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert result.returncode == 2
    assert "log can't be written" in result.stderr


def test_one_wrong_code_counts_once_and_the_right_one_still_works(share):
    assert fetch(BUILD, share, wrong_code(share.code)) is None
    assert fetch(BUILD, share) == EXAMPLE
    assert share.finish() == (0, ["wrong_codes=1", "state=connected", "state=handed_over", "state=done"])


def test_ten_wrong_codes_cancel_it(share):
    for _ in range(10):
        assert fetch(BUILD, share, wrong_code(share.code)) is None
    status, lines = share.finish()
    assert status == 3
    assert lines[-1] == "state=locked"
    assert "wrong_codes=10" in lines


def test_a_code_works_only_once(share):
    assert fetch(BUILD, share) == EXAMPLE
    assert share.finish()[0] == 0
    assert fetch(BUILD, share) is None


def test_every_start_gives_a_new_code():
    shares = [start(BUILD) for _ in range(5)]
    try:
        assert len({s.code for s in shares}) == 5
        assert len({s.port for s in shares}) == 5
    finally:
        for s in shares:
            s.stop()


def test_an_unused_code_expires():
    share = start(BUILD, "--seconds", "2")
    began = time.monotonic()
    assert share.finish() == (3, ["state=expired"])
    assert 1.5 < time.monotonic() - began < 4


def test_ctrl_c_stops_it(share):
    share.process.send_signal(signal.SIGINT)
    assert share.finish()[0] == 130


@pytest.mark.parametrize("address", own_addresses())
def test_every_address_of_this_computer_answers(share, address):
    # A reply that leaves from another address than the one asked would be ignored.
    assert fetch(BUILD, share, address=address) == EXAMPLE


def test_noise_on_the_port_changes_nothing(share):
    rng = random.Random(1)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as noise:
        noise.setblocking(False)
        for size in [0, 1, 12, 13, 14, 100, 1200, 1500, 1501, 9000] * 20:
            noise.sendto(rng.randbytes(size), ("127.0.0.1", share.port))
        # Something that looks like the start of an encrypted session, damaged.
        for _ in range(200):
            header = b"\x16\xfe\xfd" + bytes(8) + b"\x00\x40"
            noise.sendto(header + b"\x01" + rng.randbytes(63), ("127.0.0.1", share.port))
    assert fetch(BUILD, share) == EXAMPLE
    assert share.finish() == (0, ["state=connected", "state=handed_over", "state=done"])


def relay(share, drop):
    """Passes datagrams on, except those drop() picks. Returns its port and a stop function."""
    import threading

    front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    back = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    front.bind(("127.0.0.1", 0))
    back.connect(("127.0.0.1", share.port))
    client = []

    def forward(source, send):
        try:
            while True:
                data, sender = source.recvfrom(4096)
                if source is front:
                    client[:] = [sender]
                if not drop():
                    send(data)
        except OSError:
            pass

    for pair in ((front, back.send), (back, lambda data: front.sendto(data, client[0]))):
        threading.Thread(target=forward, args=pair, daemon=True).start()

    def stop():
        front.close()
        back.close()

    return front.getsockname()[1], stop


@pytest.mark.parametrize("seed", range(6))
def test_lost_datagrams_are_sent_again(share, seed):
    rng = random.Random(seed)
    lost = 0

    def drop():
        nonlocal lost
        if lost < 4 and rng.random() < 0.3:
            lost += 1
            return True
        return False

    port, stop = relay(share, drop)
    real, share.values["port"] = share.values["port"], str(port)
    try:
        got = fetch(BUILD, share)
        # The handshake repairs itself. A lost request or answer after it isn't repeated by our small
        # test client, so then the code is used up; the network must never arrive damaged.
        assert got in (EXAMPLE, None)
        if got is None:
            assert lost
    finally:
        share.values["port"] = real
        stop()


def test_a_device_that_goes_silent_does_not_block_the_next_one():
    share = start(BUILD, "--seconds", "40")
    try:
        answers = iter([False] * 4 + [True] * 1000)  # silence in the middle of the handshake
        port, stop = relay(share, lambda: next(answers))
        real, share.values["port"] = share.values["port"], str(port)
        assert fetch(BUILD, share) is None
        stop()
        share.values["port"] = real
        wait_for(lambda: fetch(BUILD, share) == EXAMPLE, 25, "the line to be free again")
        assert share.finish()[0] == 0
    finally:
        share.stop()


def test_the_code_works_once_even_without_a_goodbye(tmp_path):
    """SmartThings takes the network without a goodbye, and connects again when something is wrong. A real border
    router doesn't answer then."""
    log = tmp_path / "log"
    share = start(BUILD, "--log", str(log))
    try:
        assert fetch(BUILD, share, like_smartthings=True) == EXAMPLE
        assert [share.next_line(), share.next_line()] == ["state=connected", "state=handed_over"]
        assert fetch(BUILD, share, like_smartthings=True) is None
        assert "the same device tries again" in log.read_text()
        assert share.process.poll() is None, "a real border router keeps the session open for a while"
        assert share.finish(20) == (0, ["state=done"])
    finally:
        share.stop()


def test_it_uses_the_name_of_a_border_router_of_the_network():
    """With any other name, SmartThings takes the network but its border router stays where it is."""
    from zeroconf import ServiceInfo, Zeroconf

    example_id, own_id = "02784020fbd06377", "2222222222222222"  # the tests beside this one share the example network
    name = f"Test Router {os.getpid()}"
    routers = [
        ServiceInfo(
            "_meshcop._udp.local.",
            f"{label}._meshcop._udp.local.",
            addresses=[socket.inet_aton("127.0.0.1")],
            port=9,
            properties={"nn": "ESP-BR-4760", "xp": bytes.fromhex(extended_pan_id)},
            server=f"test-router-{os.getpid()}.local.",
        )
        for label, extended_pan_id in [(f"Other {name}", "1111111111111111"), (name, own_id)]
    ]
    zeroconf = Zeroconf()
    share = None
    try:
        for router in routers:
            zeroconf.register_service(router)
        share = start(BUILD, hidden=False, network=EXAMPLE.replace(example_id, own_id))
        kind = "_meshcop-e._udp.local."
        info = wait_for(lambda: zeroconf.get_service_info(kind, f"{name}.{kind}", 500), 10, "the announcement")
        assert info.port == share.port
    finally:
        if share:
            share.stop()
        zeroconf.unregister_all_services()
        zeroconf.close()


def test_the_reader_shows_a_network_without_its_keys():
    name = f"Thread Share reader test {os.getpid()}"
    share = start(BUILD, "--name", name, hidden=False)
    try:
        result = subprocess.run(
            [sys.executable, "tools/read_network.py", name],
            input=share.code,
            env={**os.environ, "BUILD": str(BUILD)},
            capture_output=True,
            text=True,
            timeout=30,
        )
        assert result.returncode == 0, result.stderr
        for text in ["ESP-BR-4760", "02784020fbd06377", "Channel   14", "11-26", "Version   1", "No change is waiting"]:
            assert text in result.stdout
        assert "c3d8c8cf" not in result.stdout and "8001219c" not in result.stdout
        assert share.finish()[0] == 0
    finally:
        share.stop()


def test_the_reader_explains_a_change_that_is_waiting():
    sys.path.insert(0, "tools")
    from read_network import describe

    text = describe(
        {
            2: bytes.fromhex("02784020fbd06377"),
            3: b"ESP-BR-4760",
            0: bytes.fromhex("000019"),
            14: (1793095767 << 16).to_bytes(8),
            52: (200_500).to_bytes(4),
            53: bytes.fromhex("0004001fffc0"),
        }
    )
    assert "Channel   25" in text and "channels 11-25" in text
    assert "2026-10-27" in text and "in 3 min 20 s" in text


def test_the_code_is_announced_only_while_it_works():
    from zeroconf import Zeroconf

    name = f"Thread Share test {os.getpid()}"
    share = start(BUILD, "--name", name, hidden=False)
    zeroconf = Zeroconf()
    try:
        service = "_meshcop-e._udp.local."
        info = wait_for(lambda: zeroconf.get_service_info(service, f"{name}.{service}", 1000), 10, "the announcement")
        assert info.port == share.port
        assert info.parsed_addresses()
        assert fetch(BUILD, share) == EXAMPLE
        assert share.finish()[0] == 0
        gone = Zeroconf()
        try:
            assert gone.get_service_info(service, f"{name}.{service}", 1500) is None
        finally:
            gone.close()
    finally:
        zeroconf.close()
        share.stop()


def run_with(text: str, *options: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [BUILD / "thread-share", "--hidden", "--plain", "--seconds", "1", *options],
        input=text,
        capture_output=True,
        text=True,
        timeout=10,
    )


@pytest.mark.parametrize(
    ("text", "reason"),
    [
        ("", "it is empty"),
        ("not a network", "something other than the digits"),
        (EXAMPLE[:-1], "a character is missing"),
        (EXAMPLE[:-2], "it is cut off"),
        (EXAMPLE.replace("0510c3d8c8cf8a427b13facf757d2bab1249", ""), "the network key is missing"),
        (EXAMPLE * 3, "it is too long"),
        ("a" * 5000, "it is too long"),
    ],
)
def test_bad_details_are_refused_without_repeating_them(text, reason):
    result = run_with(text)
    assert result.returncode == 2
    assert reason in result.stderr
    assert result.stdout == ""
    assert text[:20].strip() == "" or text[:20] not in result.stderr


@pytest.mark.parametrize("options", [["--seconds", "0"], ["--seconds", "601"], ["--port", "x"], ["--wat"], ["--name"]])
def test_bad_options_are_refused(options):
    result = run_with(EXAMPLE, *options)
    assert result.returncode == 2
    assert "Usage:" in result.stderr


def test_a_port_in_use_is_reported():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as taken:
        taken.bind(("0.0.0.0", 0))
        result = run_with(EXAMPLE, "--port", str(taken.getsockname()[1]))
    assert result.returncode == 1
    assert "that port is in use" in result.stderr


def test_the_usual_port_is_used_when_it_is_free():
    """People who separate their networks need to know it for their firewall."""

    def port() -> int:
        share = start(BUILD, usual_port=True)
        share.stop()
        return share.port

    wait_for(lambda: port() == 46500, 20, "the usual port, which another test may be using")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as taken:
        while True:
            try:
                taken.bind(("0.0.0.0", 46500))
                break
            except OSError:
                time.sleep(0.05)
        assert port() != 46500


def test_on_a_terminal_the_details_stay_hidden_and_the_qr_code_can_be_scanned():
    main, side = pty.openpty()
    process = subprocess.Popen(
        [BUILD / "thread-share", "--hidden", "--seconds", "4"], stdin=side, stdout=side, stderr=side
    )
    os.close(side)
    output = b""
    try:
        while b"stays hidden): " not in output:
            output += os.read(main, 4096)
        time.sleep(0.3)  # typed input is dropped while the terminal switches to hidden
        os.write(main, EXAMPLE.encode() + b"\r")
        while True:
            try:
                chunk = os.read(main, 4096)
            except OSError:
                break
            if not chunk:
                break
            output += chunk
    finally:
        process.wait(timeout=10)
        os.close(main)
    text = output.decode()
    assert EXAMPLE[:12] not in text
    code = re.search(r"Code: (\d{3}) (\d{3}) (\d{3})", text)
    assert code, text
    assert "Nobody used the code in time" in text
    assert scan(text) == "".join(code.groups())


def scan(terminal_text: str) -> str:
    """Draws the printed QR code as a picture and reads it like a camera would."""
    import zxingcpp
    from PIL import Image

    rows = re.findall(r"\x1b\[38;5;16;48;5;231m([ ▀▄█]+)\x1b\[0m", terminal_text)
    size = len(rows[0])
    picture = Image.new("L", (size, 2 * len(rows)), 255)
    for y, row in enumerate(rows):
        for x, block in enumerate(row):
            if block in "▀█":
                picture.putpixel((x, 2 * y), 0)
            if block in "▄█":
                picture.putpixel((x, 2 * y + 1), 0)
    found = zxingcpp.read_barcodes(picture.resize((size * 8, 16 * len(rows)), Image.NEAREST))
    assert len(found) == 1
    return found[0].text


if __name__ == "__main__":
    if len(sys.argv) > 1:
        os.environ["BUILD"] = sys.argv[1]
    raise SystemExit(pytest.main([__file__, "-q", "-n", "8", "-p", "no:cacheprovider", *sys.argv[2:]]))
