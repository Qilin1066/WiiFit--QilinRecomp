// The Wii Remote settings a Wii keeps in its SYSCONF (the sensor bar's place, the IR sensitivity, the
// rumble, the speaker's volume), as text the player can edit (<data folder>/wii-remote.txt, sc.cpp) and
// as a console's own SYSCONF holds them.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "sc.hpp"

namespace fit {

// Those of a SYSCONF's bytes that it holds and that make sense, into `to`; how many.
unsigned take_sysconf_remote(std::string_view sysconf, ConsoleSettings& to);
// wii-remote.txt's lines, into `to`: one that isn't understood is said in `mistakes` ("line 4: ...")
// and changes nothing.
void take_remote_text(std::string_view text, ConsoleSettings& to, std::vector<std::string>& mistakes);
// wii-remote.txt for these settings, with what each line means.
std::string remote_text(const ConsoleSettings& settings);

}  // namespace fit
