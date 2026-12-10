// The game this executable is (game.hpp): compiled into each one with
// -DFIT_GAME=<name in fit::games>, by CMake's fit_game() (and for the tests).
#include "game.hpp"

#ifndef FIT_GAME
#error "compile with -DFIT_GAME=wii_fit or wii_fit_plus"
#endif

namespace fit {
const Game& game() { return games::FIT_GAME; }
}  // namespace fit
