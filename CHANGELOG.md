# Changelog

All notable changes to this project. Versions follow [semantic versioning](https://semver.org/); each entry links to its full release notes on GitHub, which also say how each change was tested.

## [0.1.1] — 2026-12-31

The first version with a download ([#2](https://github.com/davidteles/thread-share/pull/2)). The app is the same as in 0.1.0.

- **Fixed:** the release build started two groups of tests at once, and both unpacked the encryption library into the same folder. One of them failed, so 0.1.0 was published without the app.
- **Tests:** the failure was reproduced in a fresh copy of 0.1.0. With the fix, the same steps pass and build the zip file.

_Upgrading:_ nothing to do. If you built 0.1.0 yourself, you don't need this one.

## [0.1.0] — 2026-12-31

First version: add another border router to the Thread network you already have, with a one-time code from your Mac ([#1](https://github.com/davidteles/thread-share/pull/1)).

- **Mac app:** finds the Thread networks at home, gets their details from Home Assistant or from a line you paste, and shows a one-time code and a QR code.
- **Command line** for macOS and Linux.
- **What works so far:** a Samsung soundbar joined an Apple network through SmartThings. Other border routers and apps are untested.
- **Safe by design:** the code works for one device, for five minutes or ten wrong tries. The network's details stay on your Mac, encrypted.
- **Log for bug reports**, without the code, network names, keys or addresses.
- **Known issue:** after the soundbar joined, the network split into two parts for ten minutes, and some devices couldn't be reached. The parts merged by themselves. We don't know why yet.
- **Limits:** the download is for Macs with Apple silicon. It isn't notarized by Apple, so macOS blocks it until you choose **Open Anyway**.
- **Tests:** 380 checks of the engine, 52 end-to-end tests, 22 tests of the app, OpenThread's own commissioner, and a login to a real Home Assistant, all with a published example network. Used once in a real home.

_Upgrading:_ nothing to do, this is the first version.

[0.1.1]: https://github.com/davidteles/thread-share/releases/tag/v0.1.1
[0.1.0]: https://github.com/davidteles/thread-share/releases/tag/v0.1.0
