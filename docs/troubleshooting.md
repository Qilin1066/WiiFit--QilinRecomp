# Troubleshooting

What the launcher and the game say when something is wrong, and what helps. The words in quotes are the messages' own, in English; much of the launcher and the menu shows them in your language.

The data folder of each game holds its saves, its settings (`wiifit.ini`, `wiifitplus.ini`), its log (`wiifit.log`, `wiifitplus.log`) and the log of the run before (`.old.log`). **Open the data folder** on the menu's Game page (F1 or Esc) opens it. On Android, **Save troubleshooting log** on the start screen collects the logs.

## The game doesn't build

| Message | What to do |
|---|---|
| "Building the game needs about", "the drive is full" | Make room on the drive named, or move the whole download to another. |
| "ran out of memory" | Close other programs, then build again. |
| "This download is incomplete" | An antivirus program may have taken a file, or the zip was opened without unpacking all of it. **Repair this download**, or unpack it again. |
| "Smart App Control" (Windows) | It refuses programs that nobody has signed, and has no exception for a single one. Turning it off lowers the protection of the whole PC, so that is for you to decide. |
| "which can be too long for the compiler" (Windows) | Move the download to a short path, such as `C:\Games`. |
| Apple's command line tools are missing (Mac) | Install them with the button there. |

If nothing else helps, **Build again from scratch** compiles everything anew.

## An update doesn't finish

| What you see | What to do |
|---|---|
| "The download failed", "The download size differs from the published size" | Nothing was changed, and the version you have still plays. Try again. |
| "Can't move the kit folder aside" | A program has a file of the download open: a build, the game, an antivirus scan. Close it and try again. |

Saves and settings aren't part of an update and stay as they are.

## The game doesn't start

- "no Vulkan loader was found" or "no GPU here has what the renderer needs": install the newest driver for the graphics card from its maker. The game needs Vulkan 1.3.
- "This account may not use the graphics card" (Linux): add your account to the groups `render` and `video`, then log in again.
- A setting makes it unplayable: close the game and rename `wiifit.ini` (Wii Fit Plus: `wiifitplus.ini`) in the data folder. The next start has the default settings.

## While you play

- "The game's files can't be reached": the drive or network folder with the disc's files went away. Connect it again and the game goes on where it was.
- **An earlier save:** **Previous saves** on the Game page lists the copies kept of each one.

## A Wii Fit save in Wii Fit Plus

Wii Fit Plus takes over Wii Fit's save when it makes its own, at its first start. Once it has a save, it doesn't look for the other again. If you have already started Wii Fit Plus here, open its settings menu, **Game** page, and press **Start again with Wii Fit's save**. The game restarts and begins its save anew, so what you did in it since is not in the new one. The save it had is kept in the data folder, in `save-before-wii-fit-` and a number.

The button is there when Wii Fit's save is found and whole (the game checks its sums, and would begin an empty save from a damaged one): `nand/title/00010000/52464e45/data/RPHealth.dat` in Wii Fit's data folder, beside Wii Fit Plus's (`wiifit` and `wiifitplus` in one folder). If you played Wii Fit here, it is there already. The same file from a Wii's memory, not encrypted, goes there too, or to the same place in Wii Fit Plus's own data folder (on an iPad, where the two apps can't see each other).

To go back to the save you had: **Saves put aside** on the same page lists it with its day and time; **Put back and restart** gives it its place again, and the one you have by then is put aside instead, so you can change your mind as often as you like. (By hand, with the game closed: move the files now in `nand/title/00010000/52465045/data` of Wii Fit Plus's data folder away, and put those of `save-before-wii-fit-...` there.)

Wii Fit's save is only read. With `FIT_SAVE_DIR` set, the two games' folders aren't found from each other.

## Picture

- **Slow:** F3 shows the frame times and what holds the rate back. If it is the graphics card, press **Light** on the menu's Display page.
- **It looks wrong:** tick **Original** at the top of the Display page. If the fault goes, one of the settings there causes it.
- **The wrong graphics card draws** (a laptop with two): Display page, **Graphics device**.

## Sound

- **It is heard late:** wireless headphones add a tenth of a second or more, which the game can't take away. Use a cable or the speakers, then press **Least delay** on the Display page.
- **Crackling:** raise **Sound latency** on the Controls page a little.
- **Too loud and too quiet by turns:** **Night mode** there. With a single earbud, **One channel for both ears**.
- **No sound at all:** **Sound off** there is ticked, or the wrong sound device is chosen.

## Controllers

- **Test the controllers** on the Controls page shows what each one sends: a stick that moves by itself or a button that does nothing is the controller's.
- "connected, but this account may not read it" (Linux): install your distribution's `steam-devices` package, then connect the controller again.
- **The Balance Board does nothing:** the Controls page says which board is used. A real one is new and experimental; [balance-board.md](balance-board.md#testing-a-real-board) has the steps. Without one, the simulated board is moved with the keyboard or a controller.

## Reporting a problem

Press F9 when it happens: the next pictures, the log and the settings go into one file in the data folder. If the game stopped, **Save crash report** in the launcher packs the logs into one file. Say in which exercise it happened, in which of the two games, and whether it happens there again.
