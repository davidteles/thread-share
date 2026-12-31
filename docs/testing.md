# Testing

Every test uses the example network that Espressif publishes, `ESP-BR-4760`. Nothing here touches a real network.

You need [uv](https://docs.astral.sh/uv/). It gets the Python parts by itself.

| Command | What it checks | Time |
|---|---|---|
| `make test` | The engine and the command line, with memory checks on: single use, wrong codes, expiry, lost and damaged messages, IPv4 and IPv6, the announcement, the printed QR code | 20 s |
| `make test-app` | The app's parts, including the login to a stand-in for Home Assistant | 5 s |
| `make official` | [OpenThread's own commissioner](https://github.com/openthread/ot-commissioner) gets the network with the right code, and is refused with a wrong one. Builds the commissioner the first time, which takes several minutes | 1 s |
| `uv run tests/real_home_assistant.py` | The app logs in to a real, empty Home Assistant in a temporary folder and reads a network | 10 s |

GitHub runs all of them on every pull request.

## Tools

- **`build/thread-fetch`** plays the receiving side: `echo CODE | build/thread-fetch ADDRESS PORT`. It hides the keys unless you add `--reveal`. With `--only-read --no-goodbye` it behaves like SmartThings.
- **`uv run tools/read_network.py`** reads the network of a real border router with a one-time code from its own app, and any change that is waiting. It changes nothing and never shows the keys.
- **`tests/fake_home_assistant.py [allow|deny|not-admin|empty]`** is the stand-in for Home Assistant.
- **`ThreadShareApp --demo`** opens the app with made-up networks.
- **`ThreadShareApp --screenshots FOLDER`** draws the app's screens for the README, with made-up networks. They're in `docs/screens`.

## By hand, before a release

Share a network with a real app, then check that the new border router shows the same network name and extended PAN ID as the old one.
