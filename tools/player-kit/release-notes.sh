#!/bin/sh
# The text of a release's page, the same whichever system's workflow makes
# the release first (one download per system, the two games in each):
#   tools/player-kit/release-notes.sh <version>
set -eu
version=$1
cat <<TEXT
Wii Fit and Wii Fit Plus in one download for each system. You need your own copy of each game you want to play (the USA release: Wii Fit RFNE01 revision 1, Wii Fit Plus RFPE01 revision 0), as a disc image (.wbfs, .iso or .rvz, which your own Dolphin unpacks) or extracted into a folder with Dolphin (Properties, Filesystem, Extract Entire Disc). The launcher lists the two games: choose a game's disc, or drag either onto the window, and it builds that game from it in a few minutes. No game data is in the downloads.

The games want a Wii Balance Board: a real one connected over the computer's Bluetooth, or one simulated from a gamepad's left stick. The board support is new and experimental.

| System | Download |
|---|---|
| Windows | WiiFit--QilinRecomp-$version-windows-x64.zip |
| Linux | WiiFit--QilinRecomp-$version-linux-x86_64.tar.gz, -linux-arm64.tar.gz |
| Mac (and iPad through it) | WiiFit--QilinRecomp-$version-macos.dmg |

On Windows: unzip it, open the folder and double-click Play Wii Fit.

On Linux: unpack it and double-click Play Wii Fit. The arm64 tarball is for ARM computers such as a Raspberry Pi 4 or 5 (64-bit Raspberry Pi OS only).

On a Mac (macOS 14.5 or newer, Apple silicon or Intel): open the dmg and drag Wii Fit onto Applications, then open it. The app isn't signed by an Apple developer account, so the first time macOS stops it: open System Settings, Privacy & Security, click Open Anyway beside the app's name and confirm; macOS asks only once. The games are compiled with Apple's own compiler: if the Mac doesn't have Apple's command line tools yet, the app offers Apple's installer.

Changes: CHANGELOG.md.
TEXT
