# /// script
# requires-python = ">=3.11"
# dependencies = ["aiohttp>=3.10"]
# ///
"""A stand-in for Home Assistant's login and Thread commands. Prints its address, then runs for a minute at most.

    uv run tests/fake_home_assistant.py [allow|deny|not-admin|empty]

Follows homeassistant/components/auth and homeassistant/components/thread/websocket_api.py.
"""

import asyncio
import sys
from urllib.parse import urlsplit

from aiohttp import web

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from harness import EXAMPLE

MODE = sys.argv[1] if len(sys.argv) > 1 else "allow"
DATASETS = {} if MODE == "empty" else {"1": EXAMPLE, "2": "0e08"}  # the second one is incomplete
codes: dict[str, str] = {}
signed_in: set[str] = set()


async def authorize(request: web.Request) -> web.Response:
    """Home Assistant shows its login page here; this one agrees (or not) at once."""
    client, back = request.query["client_id"], request.query["redirect_uri"]
    assert request.query["response_type"] == "code"
    assert urlsplit(client)[:2] == urlsplit(back)[:2] and urlsplit(client).hostname == "127.0.0.1"
    if MODE == "deny":
        raise web.HTTPFound(f"{back}?error=access_denied&state={request.query['state']}")
    codes["one-time+code"] = client
    raise web.HTTPFound(f"{back}?code=one-time%2Bcode&state={request.query['state']}")


async def token(request: web.Request) -> web.Response:
    form = await request.post()
    if form["grant_type"] != "authorization_code" or codes.pop(form["code"], None) != form["client_id"]:
        return web.json_response({"error": "invalid_request"}, status=400)
    signed_in.add("refresh")
    return web.json_response({"access_token": "access", "refresh_token": "refresh", "expires_in": 1800})


async def revoke(request: web.Request) -> web.Response:
    signed_in.discard((await request.post())["token"])
    return web.Response()


async def sessions(request: web.Request) -> web.Response:
    return web.Response(text=str(len(signed_in)))


async def websocket(request: web.Request) -> web.WebSocketResponse:
    socket = web.WebSocketResponse()
    await socket.prepare(request)
    await socket.send_json({"type": "auth_required", "ha_version": "2026.12.3"})
    if (await socket.receive_json()) != {"type": "auth", "access_token": "access"}:
        await socket.send_json({"type": "auth_invalid", "message": "Invalid access token or password"})
        return socket
    await socket.send_json({"type": "auth_ok", "ha_version": "2026.12.3"})
    async for message in socket:
        question = message.json()
        answer = {"id": question["id"], "type": "result", "success": True}
        if MODE == "not-admin":
            answer |= {"success": False, "error": {"code": "unauthorized", "message": "Unauthorized"}}
        elif question["type"] == "thread/list_datasets":
            answer["result"] = {"datasets": [{"dataset_id": i, "preferred": i == "1"} for i in DATASETS]}
        elif question["type"] == "thread/get_dataset_tlv":
            answer["result"] = {"tlv": DATASETS[question["dataset_id"]]}
        await socket.send_json(answer)
    return socket


def main() -> None:
    async def run() -> None:
        app = web.Application()
        app.add_routes(
            [
                web.get("/auth/authorize", authorize),
                web.post("/auth/token", token),
                web.post("/auth/revoke", revoke),
                web.get("/api/websocket", websocket),
                web.get("/sessions", sessions),
            ]
        )
        runner = web.AppRunner(app)
        await runner.setup()
        site = web.TCPSite(runner, "127.0.0.1", 0)
        await site.start()
        print(f"http://127.0.0.1:{site._server.sockets[0].getsockname()[1]}", flush=True)
        await asyncio.sleep(60)  # never outlives a test that crashed

    asyncio.run(run())


if __name__ == "__main__":
    main()
