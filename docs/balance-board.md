# The Wii Balance Board

Wii Fit and Wii Fit Plus are played standing on the Wii Balance Board. This
page says how the console presents the board to the games, how the runtime
does the same (simulated, or a real board over the PC's Bluetooth), and how
to test a real board.

## What the games see

On a console the board is a Bluetooth HID device like a Wii Remote (it calls
itself `Nintendo RVL-WBC-01`, vendor 057E, product 0306) with an extension
that identifies as `00 00 A4 20 04 02`. WPAD keeps it in the fourth slot:
channel 3. The games find it there by `WPADProbe(3)` returning device type 3
(`WPAD_DEV_BALANCE_CHECKER`), and read it with what WPAD hands them:

| What | Where | Read by |
|---|---|---|
| The four sensors | `WPADBLStatus` (after `WPADStatus`'s 0x2A bytes): `press[4]` at +0x2A, u16, raw counts, in the report's order: top right, bottom right, top left, bottom left | Wii Fit `80273D98` (`WPADRead(3, ...)` each frame) |
| Temperature | +0x32, s8 | Wii Fit `80274D5C` corrects the weight by its difference from the calibration's |
| Battery | +0x33, u8 | Wii Fit `80276294`: low below 0x69 |
| Data format | 12 (`WPAD_FMT_BALANCE_CHECKER`) | RP `801A1280` sets it on the board's connection, then `WPADControlBLC(3, 0xAA)` |
| Calibration | extension memory A40024-A4003B: for 0, 17 and 34 kg, the four sensors' readings (u16 big-endian, the same order) | `WPADGetBLCalibration(3, buf, 0x24, 16)` and `(0x34, 8)` (Wii Fit `802746F4`, `802745E4`, `80274544`) |
| Checksum | A4003C-A4003F: CRC-32 of A40024-A4003B, then A40020, A40021, A40060, A40061 | Wii Fit `802742C8` (table `802741FC`); the board's set-up stops until it matches |
| Registers | A40020, A40021 (one byte each) | `WPADGetBLReg` (Wii Fit `80274BCC`, `80274C18`) |
| Reference temperature | A40060 | `WPADGetBLCalibration(3, buf, 0x60, 16)` (its callback `80274494`) |
| Calibration weights | A40061: 1 when the readings are for 0, 17 and 34 kg | Wii Fit Plus's WBC keeps it (`80187FD0`) and at `80187E18` takes any other value for 0, 12.5 and 25 kg; Wii Fit doesn't read it |
| A board registered | `WPADIsRegisteredBLC` (WUD's search for a linked "Nintendo RVL-WBC") | Wii Fit's calls at `8028FCA4` and `8028FED0` |

The weight is each sensor's reading put through its calibration: linear
between the 0 and 17 kg readings, and from 17 kg on along the 17-34 kg line
(past 34 kg too), summed over the four. The centre of balance is the right
side's share less the left's, and the front's less the back's.

Wii Fit Plus links Nintendo's WBC library for the same sums, and KPR; both
are lifted and read the board through the same WPAD calls. `WPADGetBLReg` and `WPADGetBLCalibration` are
the SDK's small wrappers over WPAD's register read (address `04A400xx`):
Wii Fit `801537DC` and `80153814`, Wii Fit Plus `80161660` and `801616F8`.

## In the runtime

`fit/src/board.hpp` has the board's memory, reports and conversions;
`fit/src/wpad.cpp` serves the WPAD calls above from it, as channel 3's
device while a board is there (in place of a fourth Wii Remote).

**Simulated** (`[controls] board = simulated`, the default): the board's
memory is made with a plausible calibration (about 100 counts a kilogram on
each sensor) and a correct checksum. Player one stands on it:

- the **left stick** (as far as it's pushed; a full diagonal reaches the
  corner) or the **lean keys** (W, A, S, D by default) move the centre of
  balance;
- the **mouse**, while **M** (`board_mouse`) is held: from where it was when
  M went down, half the picture is all the way (the pointer stays put
  meanwhile);
- a **motion controller** held flat (DualSense, DualShock 4, Switch Pro,
  Joy-Con), with `board_motion = true` (*Lean with a motion controller*):
  tilted 20 degrees is all the way, right side down leaning right and the
  far edge down leaning forward (read from gravity while it's fairly
  still);
- the **left trigger** (X) steps off: all the way, nobody is on the board;
  part way, that much of the weight is off it (the trigger's press threshold
  doesn't change that; X is all the way);
- the **right trigger** (Left Ctrl) pushes down, up to half as much again
  (landing from a jump, standing up fast);
- the **left and right feet** (LB and RB, or Z and C: `left_foot_off`,
  `right_foot_off`) step down onto the floor while held: the floor takes
  that foot's share and the centre of balance goes over to the foot still on
  the board, so Step Basics' steps are one key a foot (both held: off the
  board);
- **,** and **.** (`hips_anticlockwise`, `hips_clockwise`) circle the hips
  while held, once in 0.7 s (Hula Hoop), a trigger bound to them slower and
  smaller as it's pressed less;
- **B** on the keyboard (`board_button`) presses the board's power button;
- the weight is `board_weight` (kg, 20-150), on the Controls page as *Your
  weight*.

Exercises that use the Wii Remote: **P** (`jog`) runs in place with the
remote in a pocket (Jogging counts the steps from its accelerometer: a jolt
each footfall, a sway each stride) at `jog_pace` steps a minute (100-220,
the Controls page's *Running pace*); **N** (`nunchuk_plug`) plugs the
Nunchuk in or out, for Rhythm Boxing (which asks for it) and Jogging (which
asks for no extension). With `nunchuk = game` a Nunchuk punch plugs it in
too.

With *Second player* set to *The first controller (player one on the
keyboard)*, player one has no controller: the board leans and steps off with
the keyboard and mouse only (W, A, S, D, M, X, Left Ctrl). Opening the menu
or switching windows while stepped off leaves you stepped off until you let
go. While a board is in use it is WPAD's fourth channel, so a fourth player
has no Wii Remote.

The sensors are the loads a rigid plate puts on its corners for that weight
and centre, converted back through the calibration, so the games read the
weight and balance asked for. The temperature is the calibration's own (no
correction) and the battery full.

**Real** board: SDL's Wii driver (pinned SDL 3) is extended by
`cmake/wii-balance-board.cmake`. When a Wii Remote-like device's extension
identifies as 0402 it is named *Nintendo Wii Balance Board*; its calibration
(A40020-A4003F, A40060-A4006F) is read once; reports are asked for in format
0x34 (the board's 11 extension bytes need more than 0x32's 8); and each
report's sensors, temperature, battery and buttons are put in the joystick's
properties (`qilin/host/wii_board.h`), so the device is opened only once.
The host keeps the board out of the players' controllers
(`Display::balance_board`). Once its calibration is read, it takes the
simulated board's place on channel 3, with its own memory: the games check
its checksum and convert its readings as on a console.

## Exercise mappings

Without a board, the left stick stands on the simulated one. How it does depends on the exercise, so the
stick has a mapping per kind of exercise: `board_preset` in `[controls]`, the Controls page's *Stick for the
exercise*, the launcher's *Simulated board: the stick for the exercise*, or the `next_board_preset` control
(F6, and the touch overlay's *Stick* button) to move on to the next while playing (it is said on screen
and kept in the settings). The lean keys, the mouse, a motion controller and the other board controls
(step off, push down, feet, hips, march, jump) work the same in every mapping.

With `board_preset_auto` (on by default; the Controls page's *Each exercise's own mapping*) the stick takes
each exercise's mapping as the game starts it. Each scene has a folder name, the same in both games
(`RPHealthSki` is Ski Slalom, `RPHealthHulaHoop` Hula Hoop, `RPHealthTraining` yoga and strength, and so on;
`board::stage_preset`). The game's scene manager keeps the scene's number (at +0x18), and its scene table
gives each number its folder and an internal title (game.hpp's `EngineAddresses`: Wii Fit's 31 scenes,
0x1C to 0x3A, Wii Fit Plus's 52, 0 to 0x33); the mapping follows that (`board::scene_preset`), so it
covers the scenes that open no file of their own as they start (Basic Step: Wii Fit loads a dozen
scenes' `Common` folders at start-up and keeps them) and those that share a folder (Wii Fit Plus's Segway
Circuit is in Island Cycling's, and rides `forward`). The log names each scene ("scene 0x32: RPHealthStep,
Step Class") and each change of mapping. In a build whose description doesn't know the scene table, the
files a scene opens as it starts choose it instead: its `Stage/<name>/` folder, its language folder's
`US/<name>/local.carc` (or `FU/`, `SU/`...), or its `Common/<name>/` folder past start-up. A menu's scene
gives back the mapping chosen in `board_preset`; a shared or unknown one changes nothing, and one with no
mapping is said once in the log. F6 moves on from an exercise's mapping until the next exercise starts,
without changing the setting. `FIT_DISC_LOG=1` logs every file the game opens, with the game's time.

With `nunchuk = game`, the scenes played with the Nunchuk in the other hand (Rhythm Boxing, Rhythm Kung-Fu;
`board::scene_wants_nunchuk`) get it plugged in as they start, and out again after (one the player plugged in
stays). The game asks for it first in a scene of its own, the controller check (Wii Fit Plus's 0x11, before
Rhythm Kung-Fu), which gets it too; Rhythm Kung-Fu had waited there at "Connect the Nunchuk". Bird's-Eye
Bull's-Eye (`RPHealthPata`) is flown by flapping the arms, which the board alone feels: the `flap` control
(key `/`) raises the arms while held and flaps them when let go (the board a moment lighter, then heavier,
as the arms swing down and stop; the remote and the Nunchuk swing down too); the stick leans as given
(`standard`). Segway Circuit is steered by tilting the remote held sideways as handlebars: the scene turns
the remote sideways (`board::scene_holds_sideways`), so the stick's left and right tilt it as well as
leaning (a slight tilt, 30 degrees at full, as the game asks; forward leans the board and leaves the remote
level), and turns it back after.

| Mapping | For | The left stick |
|---|---|---|
| `standard` | any exercise, Bird's-Eye Bull's-Eye | the centre of balance, as far as it's pushed |
| `steer` | Ski Slalom, Snowboard Slalom | left and right, finer near the middle; forward and back at half |
| `sideways` | Soccer Heading, Penguin Slide, Snowball Fight, Big Top Juggling | left and right only |
| `tilt` | Table Tilt, Balance Bubble, Tilt City | both ways, finer near the middle, smoothed (0.12 s) |
| `still` | yoga, strength, balance checks | finer near the middle, all the way onto one foot (0.55 of the reach, past `kFootX`), smoothed (0.3 s), a small wobble left out |
| `forward` | Ski Jump, Segway Circuit, Skateboard Arena | forward and back; left and right at half |
| `hula` | Hula Hoop, Super Hula Hoop, Perfect 10 | circled at its edge: the hips' circle, as wide as the hula keys' |
| `walk` | Tightrope Walk, Obstacle Course, Cycling | forward marches in place (faster further out); left and right lean |
| `steps` | Step Basics, Rhythm Kung-Fu, Free Step | towards a foot keeps that foot on, the other off; back steps off |
| `run` | Jogging, Island Run | forward runs in place, the remote in a pocket |

The Controls page draws the board as it stands: a real board's
four sensors (by its calibration), or what the left stick makes through the mapping, each corner's share
of the weight and the centre of balance. Where the host gives the stick as it lies, the board's lean
takes one round dead zone (`pointer_deadzone`) in place of each axis's own, so a lean a little off a
diagonal keeps both its parts.

## The Body Test with the simulated board

Both games zero the board before weighing: they ask you to step off and
press A, read the empty board for a moment (Wii Fit's tare, `80273D98`),
then say "Step on now" and wait up to ten seconds for a steady weight
(Wii Fit `80275918`: over 2 kg, steady within 0.3 kg for a second). So:
hold the left trigger (or X) when asked to step off, press A, and let go
when told to step on. Stepping on too soon or too late makes the game try
again, and after three tries it "reboots" the board and starts over.

Wii Fit Plus weighs through its WBC library: `WBCRead` (`80188430`) turns
each reading into grams with slopes and offsets `80187D90` makes from the
calibration (doubles at `80810860`, 56 bytes a sensor, the zero point at
+48), against the weights A40061 names. The simulated board says 17 and
34 kg there (it once said 0, and Plus read every load 12.5/17 light: a BMI
of 14.95 for 60 kg at 5'7"). With `FIT_BOARD_LOG=1` Plus's own per-sensor
weights and the means it sums for the Body Test (`802B4844`) are logged.

## Testing a real board

Status: the report format and the packing are unit-tested
(`fit_board_test`, `qilin_wii_board_test`); the runtime has **not yet been
tried with a real board**.

1. **Windows:** Settings, Bluetooth & devices, Add device, Bluetooth. Open
   the board's battery cover and press the red **SYNC** button; when
   "Nintendo RVL-WBC-01" appears, choose it. If a PIN is asked for, skip it
   (or leave it empty). **Linux:** `bluetoothctl`, `scan on`, press SYNC,
   then `pair`, `trust` and `connect` its address (if the log never says the
   board connected, the kernel's `hid-wiimote` driver may have it: try
   `sudo rmmod hid_wiimote` while testing). **macOS:** System Settings, Bluetooth,
   press SYNC, Connect.
2. Start `wiifit` (or `wiifitplus`). The log (`wiifit.log` in the data
   folder) says `controllers: a Wii Balance Board connected`. Press F1:
   the Controls page's Balance Board section says *Active board: the real
   Wii Balance Board (Bluetooth)*, with its battery (good or low) and a
   count of reports that rises while you watch. If it still says the
   simulated board, the board's calibration couldn't be read (the log says
   `Wii Balance Board: reading its calibration at ... failed`): the game
   plays the simulated board meanwhile. Turn the board off and connect it
   again.
3. In Wii Fit, the board's set-up passes only if its calibration's checksum
   matches: the game's Balance Board check (step off, then on) and the
   body test should show your weight. If the board is in use but the game
   waits forever at the board check, send the log: it says whether the
   calibration passes Wii Fit's checksum (`board: a real Balance Board
   connects, but its calibration fails the checksum ...`), or the report
   format may differ.
4. Check the weight against a scale, and lean each way: the centre of
   balance should follow (Wii Fit's balance test, or the Yoga poses' red
   dot).

If the board was paired to a Wii before, it pairs with the PC afresh with
SYNC; it then has to be synced to the Wii again to use it there.
