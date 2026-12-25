// Whether the computer's screens have gone dark (switched off by the system, a laptop's lid closed).
// On a computer with modern standby the clocks of sleep_watch.hpp may not tell a sleep, and on the others
// the screens go dark well before it: nobody plays with them off.
#pragma once

namespace qilin::host {

// Ask the system to tell (Windows; once is enough, and it lasts as long as the program). Elsewhere nothing.
void watch_screen_dark();
// True once after the screens went dark since the last call. A program started with them dark isn't told.
bool take_screen_dark();

}  // namespace qilin::host
