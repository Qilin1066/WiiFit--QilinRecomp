# WiiFit--QilinRecomp

A static recompilation of two Wii games, in one project:

- **Wii Fit** (Nintendo, 2007), disc `RFNE01`, revision 1
- **Wii Fit Plus** (Nintendo, 2009), disc `RFPE01`, revision 0

Both are played standing on the **Wii Balance Board**: a real one over your computer's Bluetooth, or a simulated one moved with a gamepad's stick and triggers or the keyboard ([docs/balance-board.md](docs/balance-board.md)).

Each is turned into portable C++23 with a Vulkan 1.3 renderer, for 64-bit Windows, Linux and macOS on x86-64 or ARM64, and for the iPad through the Mac download. Both games are built on Nintendo's in-house engine (RP, on EGG and the Revolution SDK), the one the family's Wii Sports and Wii Play recompilation runs, so they share one runtime (`fit/`) and come out as two executables: `wiifit` and `wiifitplus`. Any GPU with a Vulkan 1.3 driver is in scope. Macs run it through MoltenVK.

> **No game data is included, and none ever will be.** You need your own copy of each game you want to play: the USA release (Wii Fit **revision 1**, Wii Fit Plus revision 0), as a disc image (`.rvz`, `.wia`, `.wbfs`, `.iso`, `.gcz`, `.ciso`) or extracted from your disc. The tools read `main.dol` and the disc's files from a path you give them; the launcher reads an `.rvz` or `.wia` image itself and has Dolphin's disc tool unpack the others (downloaded once, or an installed Dolphin), and nothing here decrypts a disc itself.

## Your disc

**Expanded disc inputs.** RVZ and WIA support bzip2 compression, and the launcher accepts the extracted `DATA` folder or `sys/main.dol`. Revisions of `RFNE01` or `RFPE01` can reuse the corresponding build when `main.dol` matches exactly. Other executables and regional builds need their own library plans.

WIA and RVZ images support bzip2 compression.

Point the launcher at the extracted folder with `sys/` and either `files/` or `root/`, or its enclosing folder if the data is in `DATA/`.

Another revision of a supported disc ID can use the existing build if its `main.dol` matches exactly. This verifies the executable. Other disc files in that revision may differ. For a different executable, the plan generator accepts the extracted release with `identify_libraries.py --alternate`. It records that executable's hash in the plan, which the lifter checks before using it.

| Game | Release | Disc ID | Revision | `main.dol` SHA-256 | Standing |
|---|---|---|---|---|---|
| Wii Fit | USA | `RFNE01` | 1 | `ba637709e823aef4aac5ee946d12c4a7784cf795cd06944e948609c825375acc` | supported: played and checked here |
| Wii Fit Plus | USA | `RFPE01` | 0 | `5a03d9e473053fbe76a245ef163a6ae1ff1e5bfbf29c6a89358bbdff66a71365` | supported |
| Wii Fit | Korea | `RFNK01` | 0 | `688b7008c773d6102fba7757283bc242dfa1d07079015cb88c9c1b2ae111c2f6` | supported, less tried than the USA disc: its first start, its set-up and the Body Test up to the weight and BMI were played here (on a Mac), in Korean; its own plan (`data/RFNK01`) |
| Wii Fit or Wii Fit Plus | Europe, Japan (`RFNP01`, `RFPJ01`, ...), Wii Fit Plus from Korea (`RFPK01`), or a revision with a different executable | | any | | not officially supported, and not buildable yet: each needs a library plan of its own; please report yours with its SHA-256 |

No Wii Fit build is described from a decompilation.

The supported releases are the ones played and checked here. Another region or revision of the same game is not refused from its image's header: it is unpacked, and `qilin identify` then names it with its `main.dol`'s SHA-256 and says whether every SDK function the game needs was found in it by its shape. It can't be built until it has a library plan of its own (`data/RFNP01_00/plan.tsv` for a European Wii Fit revision 0); with one it would be an **experimental** build: the game's description with that build's own addresses, and what is known only of the supported build (control and engine addresses found by hand) off until found. Please report such a disc, with the SHA-256 identify gives, in an issue. Once a plan for it is in `data/<ID>_<revision>/`, `qilin identify` accepts that disc (`"checked": false`), and the downloads lift it with it: their lift step takes the plan of `main.dol`'s own build from the kit's plans (`qilin lift --plans`), and `qilin lift` refuses the supported build's plan for any other build.

- **Saves:** one folder per game whatever the disc's region, in the game's data folder (below, "Settings"): `nand/title/00010000/52464e45` for Wii Fit (`wiifit`), `nand/title/00010000/52465045` for Wii Fit Plus (`wiifitplus`). When those data folders sit side by side, as the launcher and the defaults put them, Wii Fit Plus takes the original game's save over by itself when it makes its own save, and only then: once it has a save of its own it doesn't look again, as on a console ([how to take a save over](docs/troubleshooting.md#a-wii-fit-save-in-wii-fit-plus)). The original save stays in `wiifit` and is read-only to Wii Fit Plus. Acceptance of saves from a different region still needs verification.
- **Another region's console:** the console the game sees follows its disc's region: the product area (Japan 0, USA 1, Europe 2, Korea 7), and on a European disc a EuRGB60 console (`SCGetEuRgb60Mode` 1, `VIGetTvFormat` EuRGB60), so it runs at 60 Hz like the others. The languages offered are the game's description's (USA: English, French, Spanish); a disc of another region gets its region's (Europe: English, German, French, Spanish and Italian to choose from, Dutch not yet; Japan and Korea: their own language, used by itself).
- **File types:** a disc image (`.rvz`, `.wia`, `.wbfs`, `.iso`, `.gcz` or `.ciso`), or the folder you extracted the disc into with Dolphin (the one holding `sys` and `files`). Nothing to install, and nothing is uploaded.
- **How they are read:** `.rvz` and `.wia` images keep the game's data unencrypted, and this download reads them itself; for the encrypted ones (`.wbfs`, `.iso`, `.gcz`, `.ciso`), which this project never decrypts, the launcher downloads Dolphin's disc tool once (Dolphin 2609 from dolphin-emu.org, checked against its SHA-256 and kept in `qilin/tools` in your data folder for every QilinRecomp game) and runs it in the background, Dolphin being free software under the [GPL, version 2 or later](https://github.com/dolphin-emu/dolphin/blob/master/COPYING) ([source](https://github.com/dolphin-emu/dolphin)) and no part of this download. That is on Windows. On Linux, which has no Dolphin download to fetch, those four need an installed Dolphin (Flatpak or your distribution's package). On a Mac, whose Dolphin comes without the disc tool, convert the image to `.rvz` once (Dolphin: right-click the game, Convert File), or extract the disc in Dolphin; both work on Linux too.
- **From your own console:** dump your disc with your Wii as in [Dolphin's guide to ripping games](https://dolphin-emu.org/docs/guides/ripping-games/) (Dolphin's Properties, Info tab, shows the disc's ID and revision).
- **Checking a dump:** the launcher checks it when you choose it, and so can you, in the download folder: `kit\qilin.exe identify <image or folder> --json --build "Wii Fit (USA)"` (`kit/qilin` on Linux and macOS). An image is checked by its disc header (ID and revision), the unpacked disc by `sys/main.dol`'s SHA-256 (above). The right disc says `This is Wii Fit (USA), disc RFNE01 revision 1: the right disc.`; anything else says what it is and what is needed, for example a European disc's folder says `This is Wii Fit (Europe and Australia), disc RFNP01 revision 0, main.dol SHA-256 … (SHA-1 …): a build that isn't officially supported (this project supports Wii Fit (USA), disc RFNE01 revision 1).`, then whether its SDK (and the Wii Fit-only SDK calls) was found and the library plan it needs.

## Status

Early: both games boot and run their whole first-time set-up and Body Test with the simulated board, and four of Training's exercises (one of each kind) have been played on it; the other exercises and a real board are experimental.

| Part | State |
|---|---|
| Recompiler: Broadway decoder, function discovery, lifter and its differential test | ✅ the family's Wii tools |
| GX front end and Vulkan renderer, OS, DVD, NAND, VI, AX/DSP sound, input, settings menu | ✅ in the runtime, from the family's Wii recompilations |
| Wii Fit (`RFNE01`) | Boots, creates its save, and goes through the first-time set-up (Mii, height, birth year) and the Body Test with the simulated board (the board zeroed when you step off, weighed, centre of balance, BMI, the balance test, Wii Fit Age, the calendar stamp, a goal), then from the Plaza (the Mii, Begin) into Training: a trainer, Balance Games, and played on the simulated board: Soccer Heading, Deep Breathing (yoga), Single-Leg Extension (strength: plays, few reps counted from scripted shifts), Hula Hoop (aerobics). 🔧 the rest of the exercises are experimental |
| Wii Fit Plus (`RFPE01`) | Boots, creates its save, and goes through the first-time set-up and the Body Test (weighed, centre of balance, BMI, the balance test, Wii Fit Age) the calendar stamp (point at today and press A), the goal, its deadline, the password and family questions, into Training (through the trainer and the exercise switch): Soccer Heading, Deep Breathing, Single-Leg Extension and Hula Hoop played on the simulated board. 🔧 the rest of the exercises are experimental |
| Balance Board, simulated | ✅ the games' WPAD calls, calibration and checksum; weight and balance from the controls (unit-tested through Wii Fit's own conversion) |
| Balance Board, real (Bluetooth) | 🔧 written and unit-tested (SDL's Wii driver extended, the report and calibration passed on as a console does); experimental: [how to test](docs/balance-board.md#testing-a-real-board) |
| Wii Remote: pointer, buttons, a real remote | ✅ in the runtime (the games use it for their menus) |
| Miis: eight starter Miis, a Mii maker in the menu, import and export | ✅ |
| Player downloads: launcher, Windows, Linux (x86-64, ARM64), macOS, iPad | ✅ packaging: one download per system, both games in it (released since 0.1.8) |
| CI | ✅ Linux x64 (GCC 14, Clang 19), Linux ARM64, macOS ARM64 and x64, Windows x64, warnings as errors |

## Features

What the runtime offers, for every game in the project:

**Picture**

- **Ultrawide:** the game's own 16:9 and beyond it, 21:9, 32:9 or the screen's own, with the HUD at the edges, in the middle or stretched, and moved in from the screen's edges by up to a quarter each way if you like.
- **Higher resolution:** the game drawn at 1x to 8x the Wii's native size, or at whatever fills the screen line for line.
- **Anti-aliasing and upscaling:** multisample anti-aliasing (MSAA, 2x, 4x or 8x: polygons' and alpha-tested cut-outs' edges smoothed), SMAA, AMD FSR 1 upscaling with adjustable sharpening, and AMD FSR 3 (temporal anti-aliasing and upscaling of the 3D scene, and its frame generation for the pictures between frames) at internal resolutions of 2x and up.
- **Sharper textures and colour:** anisotropic filtering up to 16x, and 24-bit colour in place of the console's 18-bit dither.
- **Texture packs:** replacement textures as PNG files at any size, with a dump of the game's own to start from.
- **Picture size and look:** whole multiples for the sharpest picture, fit or fill, and an optional CRT look.

**Performance**

- **High frame rates:** your display's own refresh (120, 144 Hz and above) or unlimited, with pictures drawn between the game's frames; the game's timing stays its own 60 steps a second.
- **Low-end hardware:** a Raspberry Pi 4 or 5 is the reference, at the console's own picture size.

**Play**

- **Controls:** the Balance Board, real or simulated (weight and balance from a gamepad's stick and triggers or the keyboard, your weight a setting), and the Wii Remote's pointer and buttons from a mouse, a keyboard and any gamepad, or a real Wii Remote. Virtual inputs are rebound by pressing them in the settings menu.
- **Players:** two or more, as the game allows, each on a controller of their own.
- **Sound device:** the output chosen in the menu.
- **Save protection:** the five newest earlier copies of each changed save, and one a day for the week before, restored from the menu.
- **Settings menu:** in the game (F1 or Esc), pausing it, for every option above.
- **Platforms:** Windows, Linux on x86-64 and ARM64, macOS on Apple silicon and Intel, iPad through the Mac download, and experimental Android (ARM64): an APK that builds the game on the phone, or (the older way) a personal APK built on your PC.

In F1, tick **Original** to compare the original picture with your current display settings. Untick it to restore your settings.

## Playing

**The simulated board:** player one stands on it. The left stick (or W, A, S, D) moves your centre of balance as far as it's pushed, as does the mouse while M is held, or a motion controller held flat and tilted (*Lean with a motion controller*); the left trigger (X) steps off the board, part way or all the way; the right trigger (Left Ctrl) pushes down, as when landing from a jump; B on the keyboard is the board's power button. Your weight is set on the settings menu's Controls page (F1), where the board can be turned off too. The games ask you to step off the board before weighing you: hold the left trigger until they say to step on.

**A real board:** pair it in your system's Bluetooth settings, pressing the red SYNC button under its battery cover; it takes the simulated board's place once connected. See [docs/balance-board.md](docs/balance-board.md#testing-a-real-board): this is new and experimental.

**The Wii Remote** (menus, the pointer): the mouse points and clicks A, or a gamepad's right stick points and A is A. On the keyboard A is Space (or a left click), B Left Shift (or a right click), 1 and 2 are 1 and 2, + Return, − Backspace, Home H, the cross pad the arrow keys, and R (or a middle click) recentres the pointer; the settings menu's Controls page lists the rest (swings J, L, I, K; thrust U; flick Y; shake G; twist Q, E; tilt F, V; sideways Tab). A real Wii Remote connected through the system's Bluetooth settings is played as itself, with a powered sensor bar.

### The downloads

Each release has one download per system, both games in it, `WiiFit--QilinRecomp-<version>-<system>`, on the [releases page](https://github.com/Qilin1066/WiiFit--QilinRecomp/releases):

| System | Download | Then |
|---|---|---|
| Windows 10 or 11, 64-bit | `...-windows-x64.zip` | unzip it, double-click **`Play Wii Fit.exe`** |
| Linux on x86-64 (glibc 2.35 or later) | `...-linux-x86_64.tar.gz` | unpack it, double-click **`Play Wii Fit`** |
| Linux on ARM64: Raspberry Pi 4 or 5 (64-bit Raspberry Pi OS, Trixie or later) | `...-linux-arm64.tar.gz` | unpack it, double-click **`Play Wii Fit`** |
| macOS 14.5 or newer, Apple silicon or Intel | `...-macos.dmg` | drag **Wii Fit** onto Applications and open it (the first time: System Settings, Privacy & Security, *Open Anyway*) |
| iPad, iOS 16 or newer, with a controller | through the Mac download | build a game on the Mac, then **Play on iPad** beside it (needs Xcode and your Apple ID; a free one works): each game is an app of its own on the iPad |
| Android 13 or newer, ARM64 (experimental) | `...-android.apk` on the phone (the older PC-assisted way's kits aren't attached to releases: see [Android](#android)) | see [Android](#android) below |

The launcher lists the two games, each with its state (not set up, building, ready), and builds only the ones you have. Click a game's **Choose your disc** and pick its disc image (`.rvz`, `.wia`, `.wbfs`, `.iso`, `.gcz` or `.ciso`): the launcher reads an `.rvz` or `.wia` itself, and has Dolphin's disc tool (on Windows, downloaded once from dolphin-emu.org; Linux and Mac: "Your disc" above) unpack the others into its data folder; nothing to install, nothing uploaded ("Your disc" above). Or extract the disc yourself in Dolphin (right-click the game, *Properties*, the *Filesystem* tab, right-click the disc, *Extract Entire Disc*) and choose that folder, the one holding `sys` and `files` (or the `DATA` folder inside it). You can also choose `sys/main.dol` inside the extracted folder. Drop the image, folder or boot file onto the window and the launcher finds which game it is, sets that one up, and says at once if it is neither of the two, or another region or revision, and what is needed. Each game is then built from its folder with the compiler the download carries (LLVM-MinGW on Windows, zig on Linux; on a Mac, Apple's command line tools, which the launcher offers to install), which takes a few minutes on a PC and longer on a Raspberry Pi; one builds at a time. After that, a game's **Play** starts it at once, and a game's shortcut (Windows desktop, Linux menu) starts it straight away. **Remove** frees a game's build and keeps its saves and settings. The launcher remembers each game's folder, checks GitHub for updates when asked, and after an update rebuilds only the games set up, and only what changed. Each download's `README.txt` has the details.

The downloads hold everything prebuilt except the games' own code, which is made on your computer from your copy and never distributed: the runtime the two share once (`kit/lib/libwii_kit.a`), each game's own small part, plan and description (`kit/games/<game>.txt`). `tools/player-kit/` builds them (`package.sh`, `package-linux.sh`, `package-macos.sh`, with `games.sh` naming the two games), and `tools/player-kit/launcher/` is the launcher, the same files as in the other QilinRecomp projects (Toy Commander's copy is the master: `ADOPTING.md` there, which describes a download with several games).

### Android

**On Android, on the phone itself** (experimental; Android 13 or newer, an ARM64 phone or tablet with a Vulkan 1.3 driver): no PC build is needed. Download `WiiFit--QilinRecomp-<version>-android.apk` from the release and open it on the phone to install it (Android asks you to allow installs from your browser or file manager). It is one app for the two games, as the desktop download is: in the app, choose your extracted disc's folder, the one holding `sys` and `files`; it is copied into the app and the app tells which game it is (as the desktop launcher does, with `qilin identify`). Then tap that game's button, **Build Wii Fit** say: the phone recompiles that game from your disc and compiles it with the compiler the app carries, which takes a while and needs several GB of free space. Then tap **Play Wii Fit**. The app also reads an `.rvz` or `.wia` image itself; from a `.wbfs`, `.iso`, `.gcz` or `.ciso` one, extract the whole disc with Dolphin on a computer (right-click the game, *Properties*, the *Filesystem* tab, right-click the disc, *Extract Entire Disc*) and copy that folder to the phone, or convert it to `.rvz` there. A copy or build goes on while you use another app, and can be stopped; a game can be removed to free its space, its saves kept; imported saves can be undone. In the game, Back opens the settings, and the touch controls (size and strength in the app) step aside while a controller is used. The APK is signed with the project's own key, the same in every release, so a newer release installs over it and keeps your saves. If you installed the earlier on-device preview APK (the `android-on-device-preview.1` release), uninstall it first: it was signed with another key, and Android won't install over it.

The app holds both games at once: for the other game, tap **Add or change a game folder** and choose its disc folder; it gets its own copy, build, button and saves beside the first's, which is kept. Choosing a game's disc again replaces only that game's copy (and that game is built again). Each game's saves and settings stay in the app, apart from the other's.

**If you installed 0.2.0's per-game APKs:** release 0.2.0 had one app per game (`...-wiifit-android.apk`, `...-wiifitplus-android.apk`). The new APK updates the **Wii Fit** one in place (it has its id, `io.github.qilin1066.wiifit.device`): its disc copy becomes that game's and its saves are kept, and the app asks you to tap **Build Wii Fit** once (if you had already put Wii Fit Plus's disc in the app since, **Build Wii Fit Plus** instead). The **Wii Fit Plus** app is a separate app, and its saves live in its own private storage, which another app can't read (and Android's backup is off for it): installing the new APK doesn't touch it, and it keeps working. Uninstalling it deletes its saves, so keep it installed for as long as you want to play from them; in the new app, Wii Fit Plus starts with a new save.

**The older way, with a PC:** an experimental Android kit (as Mario Kart: Double Dash!! QilinRecomp's) builds a personal app for one game from your own extracted disc on a Windows PC: extract `...-android-setup-windows-x64.zip`, open **Set up Wii Fit for Android.exe**, choose the disc's folder (the one holding `sys` and `files`) and click **Create Android app**. The setup downloads Python, Java and the Android build tools it needs from their official sources. Save the app (`WiiFit-Android.apk` or `WiiFitPlus-Android.apk`), copy it and the disc's folder to the phone, install it, choose that folder in the app and tap **Play**. Each game is its own app. `...-android-arm64.zip` builds the same on Windows, Linux or macOS by hand ([Android instructions](tools/player-kit/android/README.txt)). No game code or playable app is in the downloads. These two kits are no longer attached to releases: they are built on request, by the *Legacy Android kit validation* workflow (`.github/workflows/player-kit-android.yml`), as its artifacts, and the APK above replaces them.

**Android disclaimer:** the phone needs a GPU driver with **Vulkan 1.3**. This ARM64 build is experimental. The touch controls can be switched off in the app, for a controller. A touch on the picture points the Wii Remote there and presses A (the overlay's **Tap** switches to pointing only). The overlay has the remote's A, B, 1, 2, −, Home and +, a stick that is the Nunchuk's when one is plugged in (with C, Z and its thrust) and the cross pad otherwise, the desktop's motion keys (**Swing**, **Tilt**, Thrust, Flick, Shake, Sideways, Recentre) and the simulated board: **Lean** (drag to move your centre of balance; it goes back to the middle when you let go), **Step off**, **Push** (down) and **Board** (its button). **Settings** opens the settings menu, which takes touch.

**The board on a phone, its limits:** it is the simulated board only (a real board or Wii Remote over Bluetooth isn't supported on Android). It knows one centre of balance, from your finger, and the weight set in the menu, so the Body Test weighs you at that weight and the balance tests measure your finger, not your body; steps and runs are what you make with Lean and Step off, and some exercises may be hard to do well this way. The game's reset and restoring a save end the game and bring you back to the app's screen: tap **Play** again.

### Controls

The board and the Wii Remote are mapped to what you have: the mouse and keyboard, a gamepad's sticks, triggers and buttons, or a real board and remote. The settings menu's Controls page lists every input and rebinds each by pressing it.

### Settings

F1 or Esc (on a controller, Back and Start together) opens the settings menu over the paused game; closing it saves.

- **Controls:** the Balance Board (simulated or off, your weight; a real one's battery), every input of the Wii Remote and the board, rebound by pressing it; controller assignments per player; stick and trigger thresholds, pointer dead zone, rumble strength, volume and background muting, and the sound device (from the next start).
- **Display:** full screen (also F11 or Alt+Enter) and which display; picture size, smooth or sharp, SMAA, AMD FSR 1 with its sharpness, plain or a CRT look; vsync; internal resolution, anisotropic filtering, MSAA anti-aliasing (off, 2x, 4x or 8x); the pictures a second, a number of your own too (61 to 1000); *Light*, *Balanced* and *Best*, which set these at once, and a way back to the defaults, asked first; the size of the menu; the graphics device; texture packs. F3 shows the frame rate, F9 captures the next frames for a bug report, F12 saves a screenshot. 24-bit colour is enabled by default.
- **Game:** the Wii settings the game reads (language, widescreen or 4:3, mono or stereo). Previous saves lists the five newest earlier copies of each changed save file and the newest of each of the seven days before ([recovery details](docs/reliability-and-recovery.md)).

The settings (`<game>.ini`, editable by hand), the saves (`nand/`), the pipeline cache and the log live in `qilin/<game>` in your per-user application data (Windows: `%LOCALAPPDATA%\qilin\<game>`; macOS: `~/Library/Application Support/qilin/<game>`; Linux: `~/.local/share/qilin/<game>`, or under `$XDG_DATA_HOME`), with `<game>` `wiifit` or `wiifitplus`, or in `FIT_SAVE_DIR` when it is set, or `QILIN_SAVE_DIR` (the launcher's): the download's launcher gives each game `<its folder>/<game>`. A save that can't be written there (a full disk, a read-only or synced folder) is said on screen with what to do. Send a capture (F9) or `<game>.log` with any bug report.

If something goes wrong, [docs/troubleshooting.md](docs/troubleshooting.md) says what helps.

### Texture packs

Replacement textures, as PNG files, drawn in place of the game's own at any size. To make a pack, set `texture_dump = true` in `<game>.ini` (or tick **Dump textures** on the menu's Display page), play the parts you want to change, copy the files you want from `textures/dump` to `textures/load` in the data folder, edit them keeping their names, and start the game. A file's name is the texture's identity, `<hash>_<format>_<width>x<height>.png` (a paletted texture's with `_<palette hash>` after the size), the same scheme as Billy Hatcher QilinRecomp's. A pack made for Dolphin loads as it is: its `tex1_...` PNG files are found by their own names, in folders too (their `_mip` files aren't needed; DDS files aren't read). **Reload texture pack** on the Display page reads the folder again while the game runs.

## Building

The whole project (recompiler, runtime and generated code) is C++23. You need CMake 3.25 or newer and one of:

| Compiler | Minimum | Notes |
|---|---|---|
| GCC | 14 | Debian 13 / Raspberry Pi OS (Trixie) and Ubuntu 24.04 (`g++-14`) have it |
| Clang | 19 | Older Clang can't use libstdc++'s `std::expected` |
| Apple Clang | Xcode 16 | |
| MSVC | Visual Studio 2022 17.10 | |

CMake stops with a message if the compiler is older or the target is 32-bit. It fetches the rest at pinned versions and builds it in: SDL3, the Vulkan headers, volk, Dear ImGui, and the few source files of SMAA and AMD FSR 1 that the picture's passes are built from (pinned in `host/shaders/post/third_party.txt`). Running needs a Vulkan 1.3 driver.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

That builds the recompiler, the runtime and the tests, which need no game files. To build a game, extract its disc first (Dolphin: *Extract Entire Disc*) and give CMake the `main.dol`; each game has its own option, and they can be combined:

```sh
cmake -S . -B build-game -DCMAKE_BUILD_TYPE=Release \
      -DQILIN_FIT_DOL="<Wii Fit disc>/sys/main.dol" \
      -DQILIN_FIT_PLUS_DOL="<Wii Fit Plus disc>/sys/main.dol"
cmake --build build-game --parallel --config Release --target wiifit   # or wiifitplus
build-game/wiifit "<Wii Fit disc>"   # Visual Studio: build-game/Release/wiifit.exe
```

The easy way from source does all of that: on Windows double-click **Play Wii Fit.bat** or **Play Wii Fit Plus.bat** (Visual Studio 2022 17.10 or newer; it asks for the extracted disc the first time and remembers it), and **Update.bat** gets the latest code and rebuilds; on Linux and macOS `./fit.sh fit` or `./fit.sh plus`, with `update`, `build` or `--disc <folder>` (`./fit.sh --help`).

The game takes the folder holding `sys` and `files`, the folder Dolphin's *Extract Entire Disc* made around it (it uses the `DATA` partition inside), or the disc's `sys` folder. Given a disc image, a folder missing part of the disc, the other game's disc, or another region's or revision's, it stops and says which, and what to do (on Windows in a message box too when it was started without a console to read).

`-DQILIN_SANITIZE=address,undefined` builds with the sanitizers (GCC, Clang). CI builds and tests on every platform in the Status table (graphics tests under Xvfb and Mesa on Linux), runs the scheduler, save and audio tests under ASan/UBSan and the decoder sweep, and checks the committed SPIR-V shaders against their sources.

**Raspberry Pi 4** (4 GB or more, 64-bit Raspberry Pi OS based on Debian 13 "Trixie"):

```sh
sudo apt install git cmake make g++-14 libx11-dev libxext-dev libwayland-dev libxkbcommon-dev libegl-dev \
                 libasound2-dev libpulse-dev libudev-dev libdbus-1-dev
git clone https://github.com/Qilin1066/WiiFit--QilinRecomp && cd WiiFit--QilinRecomp
```

then build as above. Set the internal resolution to 1x (`internal_scale = 1`), keep vsync on, and play full screen (F11). `tools/check/arm64_build.sh` cross-builds everything for the Pi's Cortex-A72.

## Using the recompiler

Extract `main.dol` from your disc first (`docs/dol-analysis.md` says how).

```sh
build/qilin info     path/to/main.dol [--json info.json]   # SHA-256, supported build, entry point, sections, BSS
build/qilin insns    path/to/main.dol [-o listing.txt]     # every word of the code, decoded
build/qilin cfg      path/to/main.dol [--json cfg.json]    # function discovery and control flow, summary
build/qilin coverage path/to/main.dol [--list]             # every word: code, padding, dead or unknown (exit 3 if any unknown)
build/qilin suspects path/to/main.dol                      # functions with problems, and rejected starts, for review
build/qilin lift     path/to/main.dol -o generated         # every function as C++ (or a stub saying why not); keep out of git
build/qilin --version
```

`python3 tools/analysis/identify_libraries.py` and `hardware_access.py` list the libraries in a `main.dol` and every hardware access, `tools/check/verify_decoder.py` compares the decoder with GNU objdump over the game's code (or `--sweep` over the encoding space, which CI runs). Their output is derived from the games: don't commit it.

## Layout

| Path | What |
|---|---|
| `recomp/src/` | Recompiler: `dol` loader, `sha256`, `decoder` (Broadway), `cfg` (function discovery and control flow), `lift` (the lifter), `main` (the `qilin` CLI) |
| `recomp/tests/` | Unit tests on synthetic inputs; `difftest/`: the lifter's differential test |
| `runtime/` | The guest CPU state, the 4 GB guest address space, system and error reporting for lifted code |
| `host/` | The platform layer: window, Vulkan, audio, paths, shaders |
| `fit/` | The runtime the two games share: boot, OS, DVD, VI, NAND, WPAD, GX front end and renderer, sound, settings and the menu |
| `data/<disc ID>/` | `plan.tsv`: the lift / replace / drop plan for each library range, per game |
| `tools/check/` | Decoder, picture and timing checks; the ARM64 cross-build |
| `tools/analysis/` | Library identification, hardware access, replacement checks, profiling and FIFO-log tools |
| `tools/player-kit/` | The Windows, Linux and macOS downloads, the iOS kit the Mac download carries, and the experimental Android kit (`android/`, `android-builder/`): packaging, checks, README templates; `launcher/` is the players' launcher |
| `third_party/fsr3/` | AMD FidelityFX SDK v2.4.0's licence (MIT), for FSR 3's passes compiled into `host/src/fsr3/` |
| `third_party/rhf/` | The Rhythm Heaven Fever decomp's symbols and splits (CC0), for the libraries the games share with it |
| `docs/` | Roadmap and design targets, prior art, naming, analysis and status notes |

## Versions and changes

Releases are tagged `vX.Y.Z` on GitHub, one release for both games, and every release is recorded in [`CHANGELOG.md`](CHANGELOG.md). The version lives in one place, `project(... VERSION ...)` in `CMakeLists.txt`, and `qilin --version` prints it. A minor bump (0.**x**) marks a milestone and a patch bump (0.x.**y**) a fix. 1.0.0 will be the first build that plays both games.

## Licence

All rights reserved. No licence is granted for this project's own code or documentation: nobody may use, copy, change or distribute it without the owner's explicit written permission ([LICENSE](LICENSE)). Previously released versions remain subject to the licenses under which they were distributed. `third_party/ogws/`, `third_party/rhae/` and `third_party/rhf/` (symbols and splits from the Wii Sports, Wii Play and Rhythm Heaven Fever decompilations) keep their own licence, CC0 1.0 (the `LICENSE` in each). The glyphs of the system font the runtime makes for the games (`fit/src/rom_font.cpp`, standing in for the console's boot ROM font) are Daniel Hepper's font8x8, public domain. The dependencies CMake fetches keep theirs: SDL3 (zlib), the Vulkan headers (Apache-2.0 or MIT), volk (MIT), Dear ImGui (MIT), SMAA (MIT) and AMD FidelityFX FSR 1 (MIT); each download carries them under `LICENSES/`, with its compiler's (llvm-mingw, zig) and, on macOS, MoltenVK's. AMD FSR 3's passes in `host/src/fsr3/` keep their licence, MIT (`third_party/fsr3/LICENSE.txt`).

Wii Fit and Wii Fit Plus, their code and data, belong to Nintendo and are not covered by anything here: you need your own copy, and nothing built from it may be shared.

This is an unofficial fan project, not affiliated with or endorsed by Nintendo. Nintendo, Wii, Wii Fit, Wii Fit Plus and Wii Balance Board are trademarks of Nintendo; they are used here only to name the games this project works with. The repository and its downloads carry no Nintendo artwork, logos, code or data.

## Design targets

- **Efficiency and reliability come first.** Every choice is judged by whether it makes the games cheaper to run on low-end hardware, with a Raspberry Pi 4-class board as the reference, and whether it fails loudly instead of misbehaving quietly.
- **Static recompilation, PowerPC to C++, compiled ahead of time.** No interpreter and no JIT. Hand-written C++ can override any lifted function.
- **Vulkan 1.3 only**, with a small baseline feature set, so one render path runs everywhere. GX is translated at API level.
- **One runtime for two games:** what the games share (the RP engine, EGG, the SDK) is written once in `fit/`; what differs is data (`data/<disc ID>/`) and small per-game parts.
- **Ground truth is Dolphin** running the original game.

See [`docs/`](docs/) for the roadmap and the analysis notes. Before changing anything, read [docs/shared-lessons.md](docs/shared-lessons.md): how faults are found, how improvements are judged, and what each fault taught, for all 18 sister ports.
