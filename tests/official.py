# /// script
# requires-python = ">=3.11"
# dependencies = ["pytest>=8"]
# ///
"""Lets OpenThread's own commissioner use a code, so we aren't only testing against ourselves.

uv run tests/official.py build     (needs scripts/get-commissioner.sh first)
"""

import json
import os
import pty
import re
import select
import subprocess
import sys
import time
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent))
from harness import start, wrong_code

BUILD = Path(os.environ.get("BUILD", "build")).resolve()
COMMISSIONER = Path("build/ot-commissioner/commissioner-cli").resolve()


def commission(folder: Path, port: int, code: str) -> str:
    config = folder / "config.json"
    # Its "PSKc" setting takes the shared secret as hex. For a one-time code that is the digits themselves.
    settings = {"EnableCcm": False, "LogLevel": "debug", "LogFile": str(folder / "log"), "PSKc": code.encode().hex()}
    config.write_text(json.dumps(settings))
    terminal, side = pty.openpty()  # the tool only works on a terminal
    process = subprocess.Popen([COMMISSIONER, config], stdin=side, stdout=side, stderr=side)
    os.close(side)
    output = ""
    try:
        for command in [f"start 127.0.0.1 {port}", "opdataset get active", "stop"]:
            os.write(terminal, command.encode() + b"\n")
            output += read_answer(terminal)
    finally:
        process.kill()
        process.wait()
        os.close(terminal)
    return output


def read_answer(terminal: int) -> str:
    """Every answer ends with a line that says [done] or [failed]."""
    output = b""
    deadline = time.monotonic() + 25
    while b"[done]" not in output and b"[failed]" not in output:
        assert time.monotonic() < deadline, f"no answer: {output.decode(errors='replace')}"
        if select.select([terminal], [], [], 0.2)[0]:
            output += os.read(terminal, 65536)
    return output.decode(errors="replace")


def test_openthreads_commissioner_gets_the_network(tmp_path):
    share = start(BUILD)
    try:
        output = commission(tmp_path, share.port, share.code)
        assert '"NetworkName": "ESP-BR-4760"' in output, output
        assert '"ExtendedPanId": "02784020fbd06377"' in output, output
        assert '"NetworkMasterKey": "c3d8c8cf8a427b13facf757d2bab1249"' in output, output
        assert share.finish() == (0, ["state=connected", "state=handed_over", "state=done"])
    finally:
        share.stop()


@pytest.mark.parametrize("renew", [False, True])
def test_the_version_only_changes_when_asked(tmp_path, renew):
    share = start(BUILD, *(["--renew"] if renew else []))
    try:
        output = commission(tmp_path, share.port, share.code)
        version = int(re.search(r'"ActiveTimestamp": \{\s*"Seconds": (\d+)', output)[1])
        assert abs(version - time.time()) < 60 if renew else version == 1
        assert '"NetworkMasterKey": "c3d8c8cf8a427b13facf757d2bab1249"' in output, output
    finally:
        share.stop()


def test_openthreads_commissioner_is_refused_with_a_wrong_code(tmp_path):
    share = start(BUILD)
    try:
        output = commission(tmp_path, share.port, wrong_code(share.code))
        assert "c3d8c8cf" not in output
        assert "[failed]" in output, output
        assert share.process.poll() is None
    finally:
        share.stop()


if __name__ == "__main__":
    if len(sys.argv) > 1:
        os.environ["BUILD"] = sys.argv[1]
    raise SystemExit(pytest.main([__file__, "-q", "-p", "no:cacheprovider", *sys.argv[2:]]))
