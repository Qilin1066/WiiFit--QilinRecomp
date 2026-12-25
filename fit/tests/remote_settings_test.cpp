// The Wii Remote settings kept in wii-remote.txt, and read from a console's SYSCONF (remote_settings.hpp).
#include "remote_settings.hpp"

#include <cstdio>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what), ++failures;
}
bool same(const fit::ConsoleSettings& a, const fit::ConsoleSettings& b) {
    return a.sensor_bar_top == b.sensor_bar_top && a.ir_sensitivity == b.ir_sensitivity && a.rumble == b.rumble &&
           a.speaker_volume == b.speaker_volume;
}
// A SYSCONF of byte items.
struct Item {
    std::string name;
    uint8_t value;
};
std::string sysconf(const std::vector<Item>& items, unsigned type = 3) {
    std::string head = "SCv0", body;
    const size_t start = 6 + 2 * items.size();
    head += char(items.size() >> 8), head += char(items.size() & 0xFF);
    for (const auto& [name, value] : items) {
        const size_t at = start + body.size();
        head += char(at >> 8), head += char(at & 0xFF);
        body += char(type << 5 | (name.size() - 1)), body += name, body += char(value);
    }
    return head + body;
}
}  // namespace

int main() {
    fit::ConsoleSettings mine;
    mine.sensor_bar_top = true, mine.ir_sensitivity = 5, mine.rumble = false, mine.speaker_volume = 0;
    fit::ConsoleSettings read;
    std::vector<std::string> mistakes;
    fit::take_remote_text(fit::remote_text(mine), read, mistakes);
    check(same(mine, read) && mistakes.empty(), "wii-remote.txt reads back as written");

    fit::ConsoleSettings kept;
    fit::take_remote_text("\xEF\xBB\xBFrumble=off\r\nir_sensitivity = 6\nspeaker_volume = 128\nsensor_bar = left\nvolume = 3\nrumble\n", kept, mistakes);
    check(!kept.rumble && kept.ir_sensitivity == 3 && kept.speaker_volume == 88 && !kept.sensor_bar_top,
          "a line that isn't understood changes nothing, the others are taken");
    check(mistakes.size() == 5 && mistakes[0].starts_with("line 2: "), "and each is said with its line");

    fit::ConsoleSettings console;
    check(fit::take_sysconf_remote(sysconf({{"IPL.LNG", 1}, {"BT.BAR", 1}, {"BT.SENS", 4}, {"BT.MOT", 0}, {"BT.SPKV", 40}}), console) == 4 &&
              console.sensor_bar_top && console.ir_sensitivity == 4 && !console.rumble && console.speaker_volume == 40,
          "a console's SYSCONF gives all four");
    fit::ConsoleSettings none;
    check(fit::take_sysconf_remote(sysconf({{"IPL.LNG", 1}, {"BT.SENS", 9}, {"BT.SPKV", 200}}), none) == 0 && same(none, fit::ConsoleSettings{}),
          "values a console can't have are left");
    check(fit::take_sysconf_remote(sysconf({{"BT.BAR", 0}, {"BT.MOT", 0}, {"BT.SPKV", 0}}), none) == 0 && same(none, fit::ConsoleSettings{}),
          "one an earlier version's game wrote, without a console's own settings, isn't read");
    std::string cut = sysconf({{"IPL.LNG", 1}, {"BT.BAR", 1}});
    cut.pop_back();
    check(fit::take_sysconf_remote(cut, none) == 0 && fit::take_sysconf_remote("SCv0\xFF\xFF\xFF", none) == 0 &&
              fit::take_sysconf_remote("", none) == 0,
          "a file cut short is read no further than it goes");
    if (!failures) std::printf("remote settings: every check passed\n");
    return failures ? 1 : 0;
}
