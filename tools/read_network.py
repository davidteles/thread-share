# /// script
# requires-python = ">=3.11"
# dependencies = ["zeroconf>=0.140"]
# ///
"""Shows the network of another border router, and whether a change is waiting to happen to it.

    uv run tools/read_network.py [NAME]

Get a one-time code from that border router's own app, then type it here. This only reads: it changes nothing,
and it never shows the network's keys. Useful when a border router said that it joined a network but didn't move.
NAME picks a border router when several of them show a code.
"""

import getpass
import os
import re
import subprocess
import sys
import time
from datetime import UTC, datetime
from pathlib import Path

from zeroconf import ServiceBrowser, Zeroconf

SERVICE = "_meshcop-e._udp.local."
CHANNEL, EXTENDED_PAN_ID, NAME, VERSION, CHANGE_TIMER, CHANNEL_MASK = 0, 2, 3, 14, 52, 53


def find(name: str, seconds: float = 180) -> tuple[str, str, int]:
    """Waits for a border router that shows a code. Returns its name, address and port."""
    zeroconf = Zeroconf()
    found = {}

    class Listener:
        def add_service(self, zeroconf, kind, instance):
            found[instance] = zeroconf.get_service_info(kind, instance, 3000)

        update_service = add_service

        def remove_service(self, zeroconf, kind, instance):
            found.pop(instance, None)

    try:
        ServiceBrowser(zeroconf, SERVICE, Listener())
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            for instance, info in list(found.items()):
                if info and info.parsed_addresses() and name.lower() in instance.lower():
                    return instance.removesuffix(f".{SERVICE}"), info.parsed_addresses()[0], info.port
            time.sleep(0.2)
    finally:
        zeroconf.close()
    raise SystemExit("No border router shows a code. Start sharing in its app, then try again.")


def read(address: str, port: int, code: str) -> tuple[dict[int, bytes], dict[int, bytes]]:
    """Returns the fields of the network and of the waiting change, without the keys."""
    program = Path(__file__).parent.parent / os.environ.get("BUILD", "build") / "thread-fetch"
    if not program.exists():
        raise SystemExit("Run `make` first, then try again.")
    result = subprocess.run(
        [program, address, str(port), "--only-read"], input=f"{code}\n", capture_output=True, text=True, timeout=30
    )
    if result.returncode != 0:
        raise SystemExit(f"{result.stderr.strip()}\nEach code works once: get a new one and try again.")
    lines = re.findall(r"^(waiting )?field (\d+) \(\d+ bytes\): ([0-9a-f]+)$", result.stdout, re.M)
    now, waiting = ({int(kind): bytes.fromhex(value) for w, kind, value in lines if bool(w) == late} for late in (0, 1))
    return now, waiting


def version(field: bytes) -> str:
    seconds = int.from_bytes(field) >> 16
    return f"{datetime.fromtimestamp(seconds, UTC):%Y-%m-%d %H:%M} UTC" if seconds > 1_000_000_000 else str(seconds)


def channels(mask: bytes) -> str:
    """The channels in a mask, as ranges. The first bit stands for channel 0."""
    bits = int.from_bytes(mask[2:6])
    numbers = [n for n in range(32) if bits >> (31 - n) & 1]
    starts = [n for n in numbers if n - 1 not in numbers]
    ends = [n for n in numbers if n + 1 not in numbers]
    return ", ".join(str(a) if a == b else f"{a}-{b}" for a, b in zip(starts, ends, strict=True))


def describe(fields: dict[int, bytes]) -> str:
    lines = [f"  Name      {fields[NAME].decode(errors='replace')}", f"  ID        {fields[EXTENDED_PAN_ID].hex()}"]
    if CHANNEL in fields:
        lines.append(f"  Channel   {int.from_bytes(fields[CHANNEL][1:])}")
    if CHANNEL_MASK in fields:
        lines.append(f"  May use   channels {channels(fields[CHANNEL_MASK])}")
    if VERSION in fields:
        lines.append(f"  Version   {version(fields[VERSION])}")
    if CHANGE_TIMER in fields:
        minutes, seconds = divmod(int.from_bytes(fields[CHANGE_TIMER]) // 1000, 60)
        lines.append(f"  Happens   in {minutes} min {seconds} s")
    return "\n".join(lines)


def main() -> None:
    print("Waiting for a border router that shows a one-time code...", flush=True)
    name, address, port = find(" ".join(sys.argv[1:]))
    print(f"Found “{name}”.", flush=True)
    code = getpass.getpass("Its code (hidden while you type): ") if sys.stdin.isatty() else sys.stdin.readline()
    now, waiting = read(address, port, re.sub(r"\D", "", code))
    print(f"Its network now:\n{describe(now)}")
    print(f"Waiting to change to:\n{describe(waiting)}" if waiting else "No change is waiting.")


if __name__ == "__main__":
    main()
