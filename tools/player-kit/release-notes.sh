#!/bin/sh
# The text of a release's page, the same whichever system's workflow makes
# the release first (one download per system, the two games in each):
#   tools/player-kit/release-notes.sh <version>
set -eu
[ $# -eq 1 ] && [ -n "$1" ] || { echo "usage: release-notes.sh <version, as 1.2.3>" >&2; exit 2; }
version=${1#v}  # (a tag given as it is, v1.2.3, named the downloads WiiFit--QilinRecomp-v1.2.3-..., which don't exist)
cat <<TEXT
Wii Fit and Wii Fit Plus in one download for each system. You need your own copy of each game you want to play, the USA release: Wii Fit RFNE01 revision 1, Wii Fit Plus RFPE01 revision 0; the Korean Wii Fit (RFNK01 revision 0) is supported too. Another region or revision is recognised but can't be built yet: each needs a library plan of its own (see the README). The disc can be an image (.rvz, .wia, .wbfs, .iso, .gcz or .ciso) or the folder you extracted it into with Dolphin (the one holding sys and files). The download reads .rvz and .wia itself; for the encrypted .wbfs, .iso, .gcz and .ciso, the launcher on Windows downloads Dolphin's disc tool once and runs it in the background; on Linux it uses an installed Dolphin; on a Mac, convert the image to .rvz in Dolphin first, or extract the disc there. Nothing is uploaded. On Linux, those four need an installed Dolphin (Flatpak or your distribution's package), or convert the image to .rvz once (Dolphin: right-click the game, Convert File). The launcher lists the two games: choose a game's disc, or drag either onto the window, and it builds that game from it in a few minutes. No game data is in the downloads.

The games want a Wii Balance Board: a real one connected over the computer's Bluetooth, or a simulated one moved with a gamepad's stick and triggers or the keyboard. The board support is new and experimental.

| System | Download |
|---|---|
| Windows | WiiFit--QilinRecomp-$version-windows-x64.zip |
| Linux | WiiFit--QilinRecomp-$version-linux-x86_64.tar.gz, -linux-arm64.tar.gz |
| Mac (and iPad through it) | WiiFit--QilinRecomp-$version-macos.dmg |
| Android (experimental, ARM64) | WiiFit--QilinRecomp-$version-android.apk |

On Windows: unzip it, open the folder and double-click Play Wii Fit.

On Linux: unpack it and double-click Play Wii Fit. The arm64 tarball is for ARM computers such as a Raspberry Pi 4 or 5 (64-bit Raspberry Pi OS only).

On a Mac (macOS 14.5 or newer, Apple silicon or Intel): open the dmg and drag Wii Fit onto Applications, then open it. The app isn't signed by an Apple developer account, so the first time macOS stops it: open System Settings, Privacy & Security, click Open Anyway beside the app's name and confirm; macOS asks only once. The games are compiled with Apple's own compiler: if the Mac doesn't have Apple's command line tools yet, the app offers Apple's installer.

On Android (experimental: Android 13 or newer, an ARM64 phone or tablet with a Vulkan 1.3 driver): one app for the two games; install the APK on the phone (Android asks you to allow installs from your browser or file manager), choose your extracted disc's folder (the one holding sys and files; the app takes an extracted folder only): the app tells which game it is. Tap that game's Build button: the phone builds it from your disc with the compiler the app carries, which takes a while and needs several GB of free space. Then tap its Play button. The app holds both games at once: add each game's disc folder and each keeps its own copy, build and saves. If you installed 0.2.0's Wii Fit APK, this one updates it in place; 0.2.0's Wii Fit Plus APK stays a separate app, with its saves: keep it installed until you no longer need them (see the README). The board is the simulated one only, leaned by touch.

Changes: CHANGELOG.md.
TEXT
