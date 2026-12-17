# Changelog

All notable changes to this project are recorded here, newest first. Past entries are never rewritten.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html):

- **0.x.y** while the recompilation is being built. A **minor** bump (0.**x**) is a milestone, for example a game starting. A **patch** bump (0.x.**y**) is a fix.
- **1.0.0** will be the first build that plays Wii Fit and Wii Fit Plus end to end, on a real Balance Board and a simulated one.

Each release is a git tag (`vX.Y.Z`) with a matching GitHub release, which carries the downloads of both games.

This project started from the QilinRecomp Wii runtime (WiiSports-WiiPlay--QilinRecomp, its `main` of 2026-12-10). The entries below the `Wii Fit` heading of `[Unreleased]` are that project's history, kept for the runtime they describe. The version is set once, in `project(... VERSION ...)` in `CMakeLists.txt`, and `qilin --version` prints it.

## [Unreleased]

- Android: every release now has an APK for each game (`-<game>-android.apk`) that builds the game on the phone from your own extracted disc, with no PC needed. They're signed with the same key every release, so updates install over them; the earlier on-device preview APKs must be uninstalled first. CI builds the APKs and runs their on-device toolchain (the recompiler on a tiny program, then zig's compiler and linker with the game's runtime) in an Android emulator before each release. The PC-assisted Android setup stays, as the older way.

## [0.1.8] - 2026-12-16

- **The build's version and platform are now the first line of every log and crash report**, and of what is printed before the game starts: a mistake on the command line, or the game already running.
- **The settings menu now takes controller and keyboard input every time it is opened, not only the first time** ([issue #11 of Toy Commander QilinRecomp](https://github.com/Qilin1066/ToyCommander--QilinRecomp/issues/11), the same menu): from the second visit on its window opened without focus, so only the mouse could move in it.
- **A Switch Pro Controller's or Joy-Con's A is the Wii Remote's A** ([issue #7 of Rhythm Heaven Fever QilinRecomp](https://github.com/Qilin1066/RhythmHeavenFever--QilinRecomp/issues/7)): SDL 3 names a gamepad's buttons by position, and every pad was read as an Xbox pad, so the defaults put the remote's A on the button printed B on a Nintendo pad, and 1 and 2 on its Y and X (a GameCube-style pad had B and X swapped). `pad:A`, `pad:B`, `pad:X` and `pad:Y` are now the buttons printed with those letters wherever SDL reports a pad's four face buttons lettered (`SDL_GetGamepadButtonLabel`, `pad.hpp`'s `face_buttons`); Xbox and PlayStation pads are as before. The ini isn't changed: whoever swapped A and B by hand in it to make up for this sets them back, or puts the controls back to the defaults on the settings menu's Controls page. `qilin_pad_faces_test`, `fit_settings_test`.
- **The launcher's Volume slider works**: it wrote the volume where the game doesn't read it, so the volume never changed.
- **The disc folder is found more readily**: the folder Dolphin's Extract Entire Disc makes is taken as it is, a folder at a drive's root (`E:\`) reaches the game whole, and a folder or path with `[ ]` in its name is no longer counted as incomplete. A wrong folder gets a message saying which folder to give, and a wrong disc is named for what it is (the other Wii Fit, another region, another revision).
- **Saves and settings that can't be written are said on screen**, with the reason in the log, and on Windows a fatal error is shown in a message box when there is no console to read it in.
- **Controllers and sound**: a controller that can't be opened is reported once, not over and over (and again once it is plugged back in); a chosen sound device that is busy or falls quiet is tried again less and less often, so the sound no longer swaps between it and the default every couple of seconds.
- **The Balance Board**: reading a board's calibration can no longer run past the board's memory, and the log says whether a real board's calibration passes Wii Fit's own check.
- **Messages and guides name the right games**: the Mii editor and the log say Miis are shared by the two games (they said all three), the Raspberry Pi tip no longer shows a garbled "1?", and the player and runtime docs give this project's programs, files and folders, not Wii Sports's.

## [0.1.7] - 2026-12-15

- Include the runtime and player-kit fixes integrated on main since the last release candidate.

### Wii Fit

- **Version 0.1.0**: this project's own numbering starts again (the base project's 0.2.4 is its history below).
- **Two games: Wii Fit (USA, `RFNE01`, revision 1) and Wii Fit Plus (USA, `RFPE01`, revision 0)**, `wiifit` and `wiifitplus`, their data in `qilin/wiifit` and `qilin/wiifitplus`. Both are on Nintendo's RP engine, so the family's runtime fits: it is `fit/` (namespace `fit`, variables `FIT_*`). Wii Sports's, Wii Play's and Wii Sports Resort's descriptions, plans and game-specific input are gone.
- **Library plans and SDK symbols** (`data/RFNE01/plan.tsv`, `data/RFPE01/plan.tsv`, `fit/src/sdk_symbols.inc`, two columns): Wii Fit's SDK is close to Wii Sports's, Wii Fit Plus's to Wii Sports Resort's, with the WBC and KPR libraries. `tools/analysis/sdk_symbols.py` matches Wii Sports's and Resort's functions against both; the rest are read from each build's code and cited in its READ table. The content library (CNT) is lifted; a plan row crossing a library's edge is split there by `identify_libraries.py`.
- **The Wii Balance Board** ([docs/balance-board.md](docs/balance-board.md)): WPAD's channel 3 device (type 3), with its WPADBLStatus (four sensors, temperature, battery), its extension memory and calibration (`WPADGetBLReg`, `WPADGetBLCalibration`), `WPADControlBLC` and `WPADIsRegisteredBLC`, as the games read them (Wii Fit checks the calibration's CRC at `802742C8`). Simulated from player one's controls: the left stick or the lean keys move the centre of balance, the left trigger steps off, the right pushes down; the player's weight is a setting (`[controls] board`, `board_weight`, and the Controls page). A real board connected over Bluetooth takes its place: SDL's Wii driver is extended to recognise it (`cmake/wii-balance-board.cmake`), read its calibration and pass its reports on. `fit_board_test`, `qilin_wii_board_test`.
- **The Wii Fit Channel's side** (`fit/src/sdk_fit.cpp`): the save-space check answers with room enough; opening the channel's content, launching it and reading its data stop the run with their names (a start from the disc doesn't reach them). `DVDPrepareDiskAsync`, `DVDSetAutoFatalMessaging`, `OSGetResetCode` (a cold start) and the disc's file table in guest memory as the apploader leaves it (Wii Fit Plus's CNT walks it).
- **Deterministic replays** (Wii Party QilinRecomp's): `FIT_REPLAY=1` runs a scripted game the same way every time on the guest's own clock, the scripted input sampled at each retrace; `FIT_PICTURE_HASHES` hashes every frame and every retrace's sound; `FIT_REPLAY_RETRACES` ends the run. `tools/check/replay_check.py` with `replay_scenes.json` (Wii Fit's first run): two runs gave the same hashes.
- **Each remote connects once**: the poll posted a connection 20 times a second until the first was delivered, and setting a connect callback connected the remote anew; each connection started Wii Fit's board set-up over (80274C5C). `FIT_BOARD_LOG=1` logs the board's calls and readings.
- **The board's controls work**: with the six board controls there were 37, more than the 32-bit mask of controls held (leaning, stepping off and pushing down were shifted past it). The mask is 64 bits. Stepping off now lets the games zero the board, and both weigh the player and run the Body Test.
- **Wii Fit Plus weighs right**: its WBC library takes the calibration's weights from A40061 (1 for 0, 17 and 34 kg; anything else 0, 12.5 and 25 kg, `80187E18`), and the simulated board had 0 there, so every load read 12.5/17 light (a BMI of 14.95 for 60 kg at 5'7"; now 20.42). `FIT_BOARD_LOG=1` logs Plus's own per-sensor weights. `fit_board_test` checks the byte.
- **Leaning the simulated board with the mouse or a motion controller**: hold M (`board_mouse`) and move the mouse (half the window from where it was is all the way; the pointer stays put); or, with `[controls] board_motion = true` (*Lean with a motion controller*), tilt player one's motion controller held flat (20 degrees is all the way). `fit_settings_test` covers the board's settings, and its file names are this project's (`wiifit.ini`: four of its checks failed on the base's name).
- **Replay scenes into Training** (`tools/check/replay_scenes.json`): `fit_to_training`, Wii Fit's whole first run and on from the Plaza to Soccer Heading's Start; `plus_to_training`, Wii Fit Plus's first run (its deadline-and-password tail not yet checked).
- **The base's tests made this project's**: `qilin_command_line_test` identifies Wii Fit's and Wii Fit Plus's discs (it named Wii Play's); `fit_nand_test` looks for the save in Wii Fit's home folder (`52464e45`; it read Wii Play's, so three save checks saw nothing); `fit_wpad_test` leaves out MotionPlus's checks when the game has no `WPADiControlMpls` (neither Wii Fit links it) and checks the pointer and Nunchuk in the Nunchuk's data format.
- **Soccer Heading plays in `fit_to_training`**: off the board and A to zero it, back on, and leaning to head the balls.
- **Experimental Android (ARM64) download** (Mario Kart: Double Dash!! QilinRecomp's design, as Wii Sports and Wii Play QilinRecomp's): `...-android-arm64.zip`, the two games' runtime (`lib/libwii_android_kit.a`, each game's `lib/<game>.a`) with an SDL3 Gradle app, and `...-android-setup-windows-x64.zip`, a Windows setup (**Set up Wii Fit for Android.exe**) that downloads the build tools, recognises the game from the player's extracted disc with `qilin identify`, lifts it with the game's plan and builds a personal APK for that game (`build-apk.py`), saves it or installs it over USB. Android 13+, ARM64 and Vulkan 1.3; each game is its own app (`io.github.qilin1066.wiifit`, `.wiifitplus`), which copies the disc's folder in from the phone's storage. Touch controls on SDL's touch pointer: a touch points and presses A (or only points), the remote's buttons, a stick that is the Nunchuk's when one is plugged in and the cross pad otherwise, the desktop's motion keys as buttons, and the simulated board: a Lean pad (its centre of balance, as the left stick) with Step off, Push down and its button; the board's limits on a phone are in the README. A Settings button opens the settings menu, which takes touch. The download carries no game code. Not yet tested on a physical device. `fit_touch_test`, `fit_android_builder_test`, `fit_android_touch_layout_test` (with a JDK), and CI's cross-build, link checks and synthetic APK (`player-kit-android.yml`).
- **Scenes for each game's training**: `fit_setup`/`plus_setup` (the first runs) and, starting from their saves (`"after"`, new in `replay_check.py`), Soccer Heading, a yoga pose, a strength exercise and Hula Hoop in each game, played on the simulated board.
- **The board's power button** (`board_button`, keyboard B), as a simulated board's control.
- **The first connections wait a moment** after `WPADInit` (1.5 s), as a console's remotes link once the Bluetooth stack is up: Wii Fit's connect handler reads its controller manager, made after the callback is set.
- **CI builds again**: the release scripts (`tools/player-kit/*.sh`) are executable in git, as in the base (the repo was made on Windows); the thread report's back chain (`describe_running_thread`) is written with `snprintf`, as the runtime's other code, since the macOS (10.15) and iOS (16.0) builds have no `std::format` of numbers; and `qilin_dvd_fst_test`'s guest memory is on the heap, so GCC 14 no longer sees the boot information's addresses (`place_fst`) past a 4096-byte array.

### Added

- **AMD FSR 3** (FidelityFX Super Resolution 3.1.6, from AMD's FidelityFX SDK v2.4.0, MIT; `third_party/fsr3`): temporal anti-aliasing and upscaling of the 3D scene, in MSAA's place, before the HUD and the EFB copies that read it (`[display] fsr3 = off | native | quality | balanced | performance`, and the settings menu's AMD FSR 3 list; off by default). Each mode is offered only where what FSR 3 is given is at least twice the console's 640x528: `internal_scale` 2 for native, 3 for quality, 4 for balanced and performance; below that the menu greys it with the scale to raise to, and MSAA is used. The scene's draws are jittered by AMD's Halton sequence (and, upscaling, drawn smaller into the EFB's corner); the lens comes from the XF projection, and the motion vectors from every 3D draw drawn again with its position matrices as the frame before had them (the camera is in each one), paired as the pictures between frames pair them. Frame generation (`fsr3_frame_generation`) gives FSR 3's made frames as the pictures between frames, with `frame_rate = display` or `unlimited`. `docs/enhancements.md`, C. AMD's passes are compiled once with DXC by `tools/fsr3_sdk.py` (pinned files and SHA-256s), and the motion shader by `tools/build_shaders.py`.
- **Multisample anti-aliasing** (Billy Hatcher's design, renderer, shaders and setting): `[display] msaa = off, 2, 4 or 8` and *Anti-aliasing (MSAA)* on the Display page, at most what the GPU has, changed while a game runs (from the next frame); off by default and in the original and low-end presets, 4x in `desktop`. The draws go into multisampled twins of the EFB's colour and depth; each pass that a copy or a pixel-format conversion follows resolves into the EFB at its end (colour averaged, depth from sample 0), so the games' copies (the frame buffer, effect and shadow textures, depth copies) read the picture as without. Cut-outs' edges are smoothed too: a draw whose alpha test can drop pixels makes the test for each sample (`gx.frag`'s COVERAGE modules, no device feature needed). Pipelines carry the sample count in their keys (`pipelines.keys` and its header are unchanged). Pictures between frames draw into twins of their own, and the EFB kept as a frame starts is kept as samples. Off draws exactly as before (the plain shader modules are byte for byte the same). `fit_render_test` checks a diagonal edge and an alpha-test edge (hard at 1x, mixed at 4x) and the picture carried over a change both ways; `FIT_MSAA=n` runs the whole suite multisampled.
- **SMAA and AMD FSR 1** (Billy Hatcher's and Mario Kart's passes, `host/src/post.cpp`): `[display] smaa`, `fsr` and `sharpness` (0-100), and the Display page's *SMAA anti-aliasing*, *AMD FSR 1 upscaling* and *FSR sharpness*. SMAA runs at the picture's own size; FSR scales it up to the size it is shown at where that is larger (not at whole multiples), and is greyed out on a graphics device whose queue has no compute shaders. Both are off by default and in the original and low-end presets. Their authors' sources are fetched pinned at configure time (`host/shaders/post/third_party.txt`) and their licences go into every download's `LICENSES/`.
- **The HUD moved in from the screen's edges** (Simpsons Road Rage's design, on the GameCube/Wii family's HUD placement): `[display] hud_placement = original|custom` with `hud_inset_x` and `hud_inset_y` (0-25 percent), and the Display page's *HUD placement* with its two sliders and *Reset to original*. Parts at the sides of the view move in by the horizontal inset, those also at the top or bottom by the vertical one; the middle stays. It works at the console's own shape as well as on a wider picture.
- **The sound device** (Billy Hatcher's): `[controls] sound_device`, a playback device by its name, and the Controls page's *Sound device* list, from the next start. One that isn't connected, or won't open, plays on the system's default, as before. `qilin_audio_callback_test` plays through a named device and a missing one.

### Changed

- Launcher 16 (`tools/player-kit/launcher/`): the same launcher folder as every sister project, the union of their copies. Wii Play's DolphinTool unpacking (`dolphin_images`) is kept as it was; new from the sisters: Metropolis Street Racer's bounded file reads and safer program swaps, Road Rage's parser tests, and optional `game.txt` features (image extraction by the kit, shader preparation, a disc library scan, a crash report, Windows data beside the launcher), all off here. ADOPTING.md lists the keys.
- **Performance: primitives of one state joined into one draw** (`recorder.cpp`, from Mario Kart: Double Dash!! QilinRecomp, as in Wii Play QilinRecomp): a primitive straight after a draw with nothing written meanwhile that the state reads, the same vertex layout and the same matrix row is added to that draw as an indexed triangle list instead of making a draw of its own. A pipe flush, a palette load, an EFB copy or a primitive with nothing to draw ends the join; `FIT_JOIN=0` draws each alone. A frame of Wii Fit's first run (the trainer's talk before the illustrations; `FIT_DFF`, `fit_gpu_test --bench-dff`, ten alternated rounds on a machine busy with other builds): 1,848 draws become 255, recording 1.02 ms a frame becomes 0.78 ms, and recording and drawing it 200 times 3.95 ms a loop becomes 3.50 ms. The pictures are the same byte for byte at 1x and 3x, and a replay of `fit_first_run` gives the same hashes with joining on and off.
- **A frame's draw states kept in shared blocks** (`gx::States`, from Mario Kart: Double Dash!! QilinRecomp, as in Wii Play QilinRecomp): each state is 256-byte blocks, and a new one shares every block of the state before that nothing was written to, copying only the matrix words and BP registers written, instead of a whole ~5 KB state per change. That frame's 255 states take 246 KB; recording it takes the same time (1.02 and 1.03 ms with joining off), the pictures the same. `FIT_CHECK_DECODE=1` checks the shared states against states built whole.

### Fixed

- **Two copies of the game on one data folder** (as Mario Kart: Double Dash and Billy Hatcher QilinRecomp): they overwrote each other's saves, settings, pipeline cache and log. A lock file in the data folder is taken at start; a second copy says so and closes (exit code 3). The game's reset starts the new copy after letting go of it. Not on iPadOS/iOS. `qilin_folder_lock_test`.
- **An unplugged sound device is noticed** (as Billy Hatcher QilinRecomp's): a device chosen by name that was unplugged went quiet with no error, and the game stayed silent until it restarted. When its callback has been silent for a second while the game kept playing, the system's default device is opened through the existing retry. `qilin_audio_callback_test` stops a device and checks it recovers.
- **No click when the sound runs dry or its queue is trimmed** (Mario Kart: Double Dash's and Billy Hatcher's `AudioTransitions`): the device is given everything it asks for, what the queue lacks as silence, and each such edge is ramped over 2 ms; continuous sound passes through bit for bit. `qilin_audio_transition_test`.
- **The pipeline cache is written safely and a failed save is retried** (Punch-Out!! QilinRecomp's `host/cache_file`): it was written through a fixed `.tmp` file with no sync before the rename, so a crash or power cut mid-save could leave a broken cache. `qilin_cache_file_test`.
- **A D-pad press could be taken for another controller's stick** when one player reads every controller: the directions the stick alone presses were worked out from the sums, where the test was always true, so a press under a Nunchuk was dropped.
- **Even frames on 300, 360 and 480 Hz displays** (Billy Hatcher's and Mario Kart's `host/pacing.hpp`): fullscreen could pick such a mode as one that shows the game's frames evenly, but the retraces locked only to multiples of 60 Hz up to 4, so they ran free on it and frames landed unevenly. Both now use the same test, multiples up to 8 of 59.94 or 60 Hz within half a percent. Away from such a display the game still runs at its free 60 Hz. `qilin_frame_times_test` checks the rates.
- **Guest memory on 16 KB pages** (from Mario Kart: Double Dash QilinRecomp): the ranges made usable are aligned to the system's page size, not 4 KB, as `mprotect` needs on Apple silicon and some Android devices.
- **`rt::fatal`'s message callback is read once, atomically** (from Mario Kart: Double Dash and Billy Hatcher QilinRecomp): a fatal error can happen on any thread, and the plain pointer was read twice.
- **A signalling NaN keeps its bits when a single becomes a double** (from Billy Hatcher QilinRecomp): `to_d` tests the bits for a NaN instead of comparing the float with itself, which can quiet it.
- **With MSAA on, dots of the wrong colour along texture seams** (from Mario Kart: Double Dash QilinRecomp). A partly covered pixel was shaded at its centre, which can lie past the triangle's edge, so its texture coordinates ran past the edge. Multisampled draws now interpolate their colours and texture coordinates at the centroid (a SPIR-V decoration added as the shader modules are made); with MSAA off the shaders are byte for byte as before. `fit_render_test` checks a texture seam (196 wrong pixels at 4x without the fix, none with).

## [0.1.2] - 2026-12-14

- Fix Windows launchers reporting a complete player kit as incomplete
- Fix a compiler error in the desktop launcher build
- Keep guest clock readings consistent across pauses
- Preserve Wii audio DMA timing across rate changes
- Keep Wii Remote speaker playback synchronized
- Guard deferred Wii Remote interrupts across disconnects
- Keep Nintendo save restores verifiable and retryable
- Handle long Windows launcher input and tool paths
- Fix Windows launcher reopening player kit files
- Publish display state only after a successful present
- Recover playback across audio device and queue changes
- Keep Nintendo save restores from replaying after a committed replacement
- Keep the active Android game intact until its replacement is ready
- Recover Android on-device builds and serialize game imports
- Preserve offscreen frame dump runs and validate capture output
- Record diagnostics only for successfully presented frames
- Preserve pending F9 reports on exit and track accepted presents
- Finish F9 reports with the readable frames collected
- Keep settings navigation in focus and consume picture preview presses
- Route Escape to active settings widgets and reset menu state between visits
- Track settings shortcuts in event order and honor binding deadlines
- Keep settings menus usable after resizing, reopening and controller changes
- Fix Vulkan settings menu initialization and format recovery
- Select a compute-capable Vulkan queue from complete device lists
- Use FSR only for supported viewport upscaling

## [0.1.1] - 2026-12-14

### Fixed

- Fixed Windows launchers reporting a complete player kit as incomplete when opening the icon object or another file with an extended-length path.

## [0.2.4] - 2026-12-08

### Fixed

- Keep compiler cache entries separate when source paths, compiler arguments, or environment overrides differ.
- Preserve complete launcher records during concurrent writes. Keep both streams when child output and errors share a log.
- Validate update names and sizes, honor cancellation before unpacking, and preserve files when a new launcher name is already in use.

## [0.2.3] - 2026-12-07

### Fixed

- Corrected function-pointer discovery for loop-invariant register bases.
- Fixed controller hot swapping, native Wii input handling, and enhanced rendering.

### Changed

- Updated the project code and documentation notices to all rights reserved.

## [0.2.2] - 2026-12-06

### Fixed
- **Disc images unpacked onto a full drive**: DolphinTool reports success even when its writes fail, so a nearly full drive gave empty `sys/main.dol` and missing game files, which 0.2.1 blamed on Dolphin. The launcher now checks for room before unpacking (about the image's size), uses a `QilinRecomp discs` folder beside the image when the data folder's drive is too full, says so plainly if the drive fills up anyway, and tries once more when an unpacking is incomplete for another reason.

## [0.2.1] - 2026-12-06

### Fixed
- **A disc image that Dolphin's DolphinTool unpacks wrongly** (some Dolphin builds leave a WBFS's `sys` files empty and miss game files, yet report success) is now named as that, with what to do: update Dolphin, or extract the disc in Dolphin itself (*Extract Entire Disc*) and choose that folder. An empty `sys/main.dol` is caught too.

## [0.2.0] - 2026-12-06

### Added
- **Disc images in the launcher**: choose or drop a `.wbfs`, `.iso`, `.rvz`, `.wia`, `.gcz` or `.ciso` instead of an extracted folder. The player's own Dolphin unpacks it (`DolphinTool extract`, the game partition) into the launcher's data folder, once per image, and every file is checked against the disc's file table; the launcher finds Dolphin where it installs, on PATH or as a Flatpak, or is shown it once (`Dolphin.exe`, its folder, `Dolphin.app`). No disc reader or console key is in the downloads: reading the disc stays Dolphin's. Extracted folders are taken as before.

## [0.1.0] - 2026-12-06

### Added
- **The project**: Wii Sports (`RSPE01`), Wii Play (`RHAE01`) and Wii Sports Resort (`RZTE01`), USA, revision 1, recompiled into portable C++23 with a Vulkan 1.3 renderer, as three executables (`wiisports`, `wiiplay`, `wiisportsresort`) on one shared runtime (`fit/`), for the engine they share (RP, on EGG and the Revolution SDK).
- **The recompiler and runtime of the family's Wii recompilations**: the Broadway decoder, function discovery, the lifter and its differential and sequence tests; the GX front end and Vulkan renderer, OS, DVD, VI, NAND, AX/DSP sound, input, the settings menu with its display options, texture packs, save protection and frame pacing.
- **Player downloads for all three games**, each its own download for Windows, Linux (x86-64 and ARM64) and macOS (with the iPad kit), built by `tools/player-kit` and attached to one release; the players' launcher (copied from Toy Commander's) identifies the disc with `qilin identify` before building.
- **CI** for Linux (GCC 14, Clang 19, x86-64 and ARM64), macOS (Apple silicon and Intel) and Windows, with sanitizer, ThreadSanitizer and AVX2 lifted-code jobs, and workflows for the downloads.
- **Analysis under way** of the three `main.dol` files: Wii Sports and Wii Play share one Revolution SDK build (2007), Wii Sports Resort's is the 2009 one and needs Wii MotionPlus.
