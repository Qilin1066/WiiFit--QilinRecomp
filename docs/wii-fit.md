# Wii Fit and Wii Fit Plus

What this project knows of its two games, from their `main.dol`s. The
Balance Board has a page of its own: [balance-board.md](balance-board.md).

| | Wii Fit | Wii Fit Plus |
|---|---|---|
| Disc | `RFNE01`, revision 1 (USA) | `RFPE01`, revision 0 (USA) |
| `main.dol` SHA-256 | `ba637709...5375acc` | `5a03d9e4...a71365` |
| Program | `wiifit` (`fit/games/RFNE01.cpp`) | `wiifitplus` (`fit/games/RFPE01.cpp`) |
| Plan | `data/RFNE01/plan.tsv` | `data/RFPE01/plan.tsv` |
| Entry, `main` | `80006124`, `80184EDC` | `80006310`, `801D8B24` |
| r1, r2, r13 | `806ADC20`, `8069E5E0`, `8069C240` | `808338B0`, `8081F980`, `8081BAA0` |
| SDK | close to Wii Sports's | close to Wii Sports Resort's (the same `.init`, the 2009 OS) |
| Balance Board libraries | none: the game reads WPAD itself | WBC (weight and balance sums) and KPR, lifted |
| Engine | RP on EGG, as Wii Sports | RP on EGG, as Wii Sports Resort |

Both games' SDK functions are named in `fit/src/sdk_symbols.inc` (two
columns), most by matching the code of the family's Wii Sports and Wii Sports
Resort builds (`tools/analysis/sdk_symbols.py`); those it can't match are read
from each build and listed in that script's READ table with their addresses.

## What differs from Wii Sports

- **The content library (CNT)** sits between Bluetooth and DB (Wii Fit
  `8010EB6C`-`8010EDDC`, Wii Fit Plus `8011E050`-`8011E6B8`): content files
  over ARC, DVD and the e-ticket calls. It is pure code and lifted; Wii Fit
  Plus's walks the disc's file table itself (`DVDGetFSTLocation`, `8011F920`),
  so the runtime puts the FST in guest memory as the apploader does
  (`fit/src/dvd.cpp`, `place_fst`).
- **The Wii Fit Channel.** The games can install a channel and read its
  data. There is no Wii Menu to install it on, so the check for its room
  (Wii Fit `8013E8EC`, Wii Fit Plus `8014FF60`) answers with the game's own
  bit for it (4: message `0x403`, "There are not enough available Channel
  slots on your Wii Menu."), after which the player goes back to the game;
  its data (`8013F564`/`80150C10`) reads as missing, as on a Wii without the
  channel. Should the game start the channel all the same
  (`80135E1C`/`80147750`) or go to the console's Data Management screen, it
  starts again. `801302B4`/`801418A0` is NAND's error log, whose lines go to
  this program's log (`fit/src/sdk_fit.cpp`, `fit_sdk_fit_test`).
- **The Balance Board** on WPAD channel 3: [balance-board.md](balance-board.md).
- **The remote's first connection** comes after RP's controller manager is
  made: the runtime connects remotes 1.5 s after `WPADInit` (Wii Fit's connect
  handler `801B4204` reads the manager from `r13-25224`).
- **KPAD's sensor bar height** table: Wii Fit `80682300` (from
  `KPADSetSensorHeight`, `80126D98`), Wii Fit Plus `80800840` (`80136D90`).

## First run

On a fresh save both games show the strap warning, create their save
(the NAND's free-space check passes), then the board introduces itself,
asks to check the date and time, and has you choose or make a Mii. Wii Fit
then talks about balance, asks your height and date of birth, and has you
step on the board for the body test (weight, centre of balance, BMI). The
simulated board takes the steps: hold the left trigger while the game says
to step off, let go to step on.
