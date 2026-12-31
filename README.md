# Thread Share

Add another border router to the Thread network you already have, even when your app doesn't offer it.

Thread Share runs on your Mac. It finds the Thread networks at home and shows a **one-time code** and a **QR code** for one of them. Type or scan the code in the other app, and its border router joins your network instead of making a second one.

<p>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/screens/networks-dark.png">
    <img src="docs/screens/networks-light.png" width="300" alt="The Thread networks at home, each with a button to share it">
  </picture>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/screens/code-dark.png">
    <img src="docs/screens/code-light.png" width="300" alt="A QR code and the nine-digit code, with the time left">
  </picture>
</p>

_The networks and codes in these pictures are made up._

No Thread radio, extra hardware or special Apple permission is needed. A Linux and macOS command line is included.

> **Status: early.** A Samsung soundbar joined an Apple Thread network with it, through SmartThings. It has also been tested against OpenThread's official commissioner. Other apps and border routers are untested: please [tell us](../../issues/new/choose) how it goes.

## How to use it

1. **Get the app.** Download the zip file from the [latest release](../../releases/latest), open it, and move **Thread Share** to your Applications folder. You need a Mac with Apple silicon and macOS 14 or later.

   macOS blocks the app the first time, because it isn't notarized: that needs a paid Apple developer account. Try to open it once, then go to **System Settings → Privacy & Security** and click **Open Anyway** ([Apple's guide](https://support.apple.com/en-us/102445)). You can also [build it yourself](#build-it-yourself).

   When macOS asks, allow the app to find devices on your local network.

2. **Choose your network** and click **Add Details…**. Get its details in one of two ways:
   - **From Home Assistant.** Your browser opens, you log in as an administrator, and the app reads the networks. Home Assistant needs to know your network first. For a network made by an Apple or Google hub, open the Home Assistant app on your phone, go to **Settings → Connectivity → Thread**, and select **Send credentials to Home Assistant**.
   - **Paste them**, if you have your own OpenThread border router. `ot-ctl dataset active -x` shows the line.

   <p>
     <picture>
       <source media="(prefers-color-scheme: dark)" srcset="docs/screens/details-dark.png">
       <img src="docs/screens/details-light.png" width="300" alt="Get the details from Home Assistant, or paste them">
     </picture>
   </p>

3. **Click Share.** The code works once, for five minutes.
4. **In the other app**, choose to join an existing Thread network, then type or scan the code. In SmartThings, look in the hub's settings under **Manage Thread network → Unify Thread network**.

   The app tells you when the other side has the network. SmartThings then takes about five minutes to move its border router:

   <p>
     <picture>
       <source media="(prefers-color-scheme: dark)" srcset="docs/screens/done-dark.png">
       <img src="docs/screens/done-light.png" width="300" alt="Network shared: the other app has what it needs to join">
     </picture>
   </p>

**Do you separate your networks (VLANs)?** The other border router itself connects to your Mac, not the phone with the app. Let it reach the Mac on **UDP port 46500** while it joins, and let mDNS through between the two networks. You can choose another port in the app under **Thread Share → Settings…**, or with `--port` on the command line.

**Did the other app say that it joined, but nothing happened?** A real move takes about five minutes, and SmartThings shows the time that's left. If the border router is still on its old network after that, get a one-time code from *its* app and run `uv run tools/read_network.py` in a [copy of this repository](#build-it-yourself). It shows that router's network and whether a move is waiting, and changes nothing.

**Should the network get a new version?** Every Thread network has a version number, and devices keep the newest one. Apple's networks can have version 0, so a border router with a newer network of its own might not switch. **Thread Share → Settings… → Give the network a new version** (or `--renew`) hands the network out with today's date as its version. It was on when a Samsung soundbar joined an Apple network, but we don't know whether it was needed. The name and keys stay the same, but the new version spreads to all devices of the network, and that can't be undone.

## Command line

```sh
make
./build/thread-share            # asks for the network's details, hidden while you type
./build/thread-share --help
```

It also reads the details from a pipe, so they don't end up in your shell history. On Linux, install `libavahi-compat-libdnssd-dev` first.

## Build it yourself

You need Xcode 26 or later for the app, and [uv](https://docs.astral.sh/uv/) for the tests and tools.

```sh
git clone https://github.com/davidteles/thread-share.git
cd thread-share
make
make app
open "build/Thread Share.app"
```

## Something doesn't work?

Save a log and attach it to a [bug report](../../issues/new/choose):

- **In the app:** **Help → Save Log for a Bug Report…**, right after it went wrong and before you quit the app.
- **On the command line:** add `--log FILE`.

The log shows each step of the exchange with the other device, and the makers of the border routers nearby. It doesn't contain the code, network names, keys or addresses, and it's only saved when you ask.

## Is it safe?

The details of a Thread network work like a Wi-Fi password: whoever has them can join.

- **They stay on your Mac**, encrypted so that only this Mac can open them. Other programs that you run could still read them, as with most of your files. They go only to the device that proves it has the code, over an encrypted connection.
- **The code works once.** It stops after one device, after five minutes, or after ten wrong tries.
- **Home Assistant:** the app never sees your password, and it signs itself out as soon as it has the networks.
- **Your network isn't changed**, unless you choose to give it a new version. The app only hands out its details, and refuses requests to change them.

There's no way to take the details back from a device that has them, except by changing the network's key.

## How it works

Thread 1.4 has a standard way to do this, called *credential sharing*. A border router announces itself as `_meshcop-e._udp`, under the name it already has on the home network, and the other device connects with a nine-digit code as the password (DTLS with EC J-PAKE). It then asks for the network's *active dataset*. Thread Share plays the border router's part in that conversation. None of it uses the radio, so a computer can do it.

The name matters: when the code is announced under any other name, SmartThings takes the network's details, but its border router stays where it is.

[docs/testing.md](docs/testing.md) describes the tests and the test tools.

## Good to know

- Apple's Home app can't show such a code, and Apple's own function for it is closed to other apps. That's why the details have to come from somewhere else once.
- **The first minutes can be bumpy.** Eight minutes after the soundbar joined, the network split into two parts, and some devices couldn't be reached. The parts merged by themselves ten minutes later. Pick a time when you don't depend on the devices in this network.
- A second border router helps only if both really share one network. Check afterwards that the list in Thread Share shows both under the same name.

## Credits

[OpenThread](https://github.com/openthread/openthread) for the reference behavior, [ot-commissioner](https://github.com/openthread/ot-commissioner) for testing, [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache 2.0) for encryption, and Project Nayuki's [QR Code generator](https://github.com/nayuki/QR-Code-generator) (MIT) for the QR codes.

Licensed under [Apache 2.0](LICENSE). Not affiliated with the Thread Group, Apple, Samsung or Home Assistant.
