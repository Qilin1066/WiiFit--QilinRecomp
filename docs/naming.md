# Naming

**Qilin** is the author's name. It goes on the *tools*, the things that do the recompiling. It doesn't go on the game. This is the same rule as GBTGhoulies--QilinRecomp's.

| Thing | Name | Why |
|---|---|---|
| The repo / project | WiiFit--QilinRecomp | The two games plus the toolchain that ports them |
| The recompiler CLI | `qilin` | The author's tool: short, unique, easy to type |
| C++ namespaces of the recompiler and runtime | `qilin`, `qilin::ppc` (the decoder), `qilin::rt`, `qilin::gen` | Project namespace; avoids collisions with game, SDK or system names |
| Build options, macros, CMake targets | `QILIN_*`, `qilin_*` | Same prefix as the namespace, so it's obvious what owns them |
| The game executables players run | `wiifit`, `wiifitplus` | Named after the game. Players launch the game, not a tool |
| Settings file, save folder, window title | after the game (`<game>.ini`, `qilin/<game>` is the data folder) | Same reason |
| The shared runtime | `fit/`, `FIT_*` environment variables | Named for the games; both are built on Nintendo's RP engine |
| Disc options and plans | `QILIN_FIT_DOL`, `QILIN_FIT_PLUS_DOL`; `data/RFNE01`, `data/RFPE01` | One per game, named by disc ID |
| Downloads | `WiiFit--QilinRecomp-<version>-<system>`, launcher `Play Wii Fit` | One per system carrying both games, each set up from its own disc; releases are tagged `vX.Y.Z` |
| Lifted functions | `fn_<address>`, e.g. `fn_80004050` | Named by their address in the original `main.dol`; library functions get real names where analysis matches them against other decomps (`prior-art.md` §2) |

New code follows the same rule: the prefix marks the toolchain, and anything a player sees is named after the game.
