"""Starts thread-share with a made-up network and talks to it the way another device would."""

import re
import socket
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path

# The example network from Espressif's article on Thread credential sharing. Not a real home.
EXAMPLE = (
    "0e080000000000010000000300000e4a0300001535060004001fffe0020802784020fbd063770708fd2cc3b9f1fa5de9"
    "0510c3d8c8cf8a427b13facf757d2bab1249030b4553502d42522d343736300102fc3004108001219ca519cdf7103bb5"
    "c814fbf3200c0402a0f7f8"
)


@dataclass
class Share:
    process: subprocess.Popen
    values: dict = field(default_factory=dict)

    @property
    def code(self) -> str:
        return self.values["code"]

    @property
    def port(self) -> int:
        return int(self.values["port"])

    def next_line(self) -> str:
        return self.process.stdout.readline().strip()

    def finish(self, timeout: float = 15) -> tuple[int, list[str]]:
        """Waits for the program to end. Returns its exit code and the last lines it printed."""
        out, err = self.process.communicate(timeout=timeout)
        assert not err, f"thread-share complained: {err}"
        return self.process.returncode, out.split()

    def stop(self) -> None:
        if self.process.poll() is None:
            self.process.kill()
        self.process.communicate()


def free_port() -> int:
    with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as probe:
        probe.bind(("::", 0))
        return probe.getsockname()[1]


def start(build: Path, *options: str, hidden: bool = True, usual_port: bool = False, network: str = EXAMPLE) -> Share:
    """Tests run side by side, so each one gets a port of its own unless it's about the usual port."""
    if usual_port or "--port" in options:
        return launch(build, *options, hidden=hidden, network=network)
    for _ in range(4):
        try:
            return launch(build, *options, "--port", str(free_port()), hidden=hidden, network=network)
        except AssertionError as error:  # another test was faster
            if "that port is in use" not in str(error):
                raise
    return launch(build, *options, "--port", str(free_port()), hidden=hidden, network=network)


def launch(build: Path, *options: str, hidden: bool, network: str) -> Share:
    command = [build / "thread-share", "--plain", *options, *(["--hidden"] if hidden else [])]
    process = subprocess.Popen(
        command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    process.stdin.write(network + "\n")
    process.stdin.close()
    process.stdin = None
    share = Share(process)
    while "port" not in share.values:
        line = process.stdout.readline()
        assert line, f"thread-share didn't start: {process.stderr.read()}"
        key, _, value = line.strip().partition("=")
        share.values[key] = value
    return share


def fetch(
    build: Path, share: Share, code: str | None = None, address: str = "127.0.0.1", like_smartthings: bool = False
) -> str | None:
    """Uses a code. Returns the network details as hex, or None when refused."""
    options = ["--only-read", "--no-goodbye"] if like_smartthings else []
    result = subprocess.run(
        [build / "thread-fetch", address, str(share.port), "--reveal", *options],
        input=(code or share.code) + "\n",
        capture_output=True,
        text=True,
        timeout=20,
    )
    assert "Sanitizer" not in result.stderr, result.stderr
    if result.returncode != 0:
        return None
    fields = re.findall(r"^field (\d+) \((\d+) bytes\): (\w*)$", result.stdout, re.M)
    return "".join(f"{int(kind):02x}{int(size):02x}{value}" for kind, size, value in fields)


def wrong_code(code: str) -> str:
    return code[:-1] + str((int(code[-1]) + 1) % 10)


def own_addresses() -> list[str]:
    """This computer's addresses, IPv4 and IPv6, link-local ones included."""
    import psutil

    found = []
    for name, addresses in psutil.net_if_addrs().items():
        if name.startswith(("utun", "awdl", "llw", "docker")) or not psutil.net_if_stats()[name].isup:
            continue
        for address in addresses:
            if address.family in (socket.AF_INET, socket.AF_INET6):
                found.append(address.address)
    return found


def wait_for(condition, seconds: float, what: str):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if value := condition():
            return value
        time.sleep(0.05)
    raise AssertionError(f"waited {seconds} s for {what}")
