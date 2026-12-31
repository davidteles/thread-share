# /// script
# requires-python = ">=3.14.2"
# dependencies = [
#     "homeassistant==2026.12.3",
#     # What this Home Assistant would otherwise install by itself for the few parts used here:
#     "ha-ffmpeg==3.2.2",
#     "hassil==3.13.1",
#     "home-assistant-frontend==20261125.7",
#     "mutagen==1.48.1",
#     "numpy==2.3.2",
#     "pymicro-vad==1.0.1",
#     "pyroute2==0.9.6",
#     "pyspeex-noise==1.0.2",
#     "python-otbr-api==3.1.0",
#     "pyturbojpeg==1.8.3",
# ]
# ///
"""Runs a real, empty Home Assistant in a temporary folder and lets the app log in to it.

    uv run tests/real_home_assistant.py

It has one made-up user and one made-up Thread network. Your own Home Assistant isn't involved.
"""

import asyncio
import os
import secrets
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

import aiohttp

sys.path.insert(0, str(Path(__file__).parent))
from harness import EXAMPLE


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


async def wait_until_ready(session: aiohttp.ClientSession, process: subprocess.Popen, log: Path) -> None:
    for _ in range(600):
        assert process.poll() is None, log.read_text()[-3000:]
        try:
            async with session.get("/api/onboarding") as answer:
                if answer.status == 200:
                    return
        except aiohttp.ClientError:
            pass
        await asyncio.sleep(0.2)
    raise TimeoutError(log.read_text()[-3000:])


async def set_up(session: aiohttp.ClientSession, client: str, password: str) -> None:
    """Creates the user and stores the example network, like the phone app does for Apple's networks."""
    user = {"name": "Test", "username": "test", "password": password, "client_id": client, "language": "en"}
    async with session.post("/api/onboarding/users", json=user) as answer:
        code = (await answer.json())["auth_code"]
    form = {"grant_type": "authorization_code", "code": code, "client_id": client}
    async with session.post("/auth/token", data=form) as answer:
        token = (await answer.json())["access_token"]
    async with session.ws_connect("/api/websocket") as ws:
        await ws.receive_json()
        await ws.send_json({"type": "auth", "access_token": token})
        assert (await ws.receive_json())["type"] == "auth_ok"

        # The login works before everything has started, so wait for Thread too.
        async with asyncio.timeout(60):
            state, question = "", 0
            while state != "RUNNING":
                await asyncio.sleep(0.2)
                question += 1
                await ws.send_json({"id": question, "type": "get_config"})
                state = (await ws.receive_json())["result"]["state"]

        question += 1
        await ws.send_json({"id": question, "type": "thread/add_dataset_tlv", "source": "test", "tlv": EXAMPLE})
        answer = await ws.receive_json()
        assert answer["success"], answer


async def main() -> int:
    port, password = free_port(), secrets.token_urlsafe()
    address = f"http://127.0.0.1:{port}"
    with tempfile.TemporaryDirectory() as folder:
        config = Path(folder)
        (config / "configuration.yaml").write_text(
            f"http:\n  server_host: 127.0.0.1\n  server_port: {port}\nonboarding:\nthread:\n"
        )
        log = config / "output.log"
        process = subprocess.Popen(
            [sys.executable, "-m", "homeassistant", "--config", folder, "--skip-pip"],
            stdout=log.open("w"),
            stderr=subprocess.STDOUT,
        )
        try:
            async with aiohttp.ClientSession(address) as session:
                await wait_until_ready(session, process, log)
                await set_up(session, f"{address}/", password)
            environment = os.environ | {
                "REAL_HOME_ASSISTANT": address,
                "REAL_HOME_ASSISTANT_PASSWORD": password,
            }
            environment.pop("VIRTUAL_ENV", None)
            command = ["swift", "test", "--filter", "getsNetworksFromARealHomeAssistant"]
            return await asyncio.to_thread(subprocess.call, command, env=environment)
        finally:
            process.terminate()
            process.wait(timeout=30)


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main()))
