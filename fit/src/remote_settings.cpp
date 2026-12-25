// See remote_settings.hpp.
#include "remote_settings.hpp"

#include <algorithm>
#include <cstdint>

namespace fit {
namespace {

// SYSCONF: "SCv0", the item count (a big-endian u16), each item's offset (u16), and the items: a byte
// (type << 5 | the name's length - 1), the name, then the value (type 3: a byte, 4: a u16, 5: a u32,
// 7: a bool; 1 and 2 are arrays with their length, 6 a u64). The number item called `name`, if any.
bool sysconf_number(std::string_view d, std::string_view name, uint32_t& value) {
    const auto byte = [&](size_t at) { return static_cast<uint8_t>(d[at]); };
    if (d.size() < 8 || !d.starts_with("SCv0")) return false;
    const size_t count = size_t{byte(4)} << 8 | byte(5);
    for (size_t i = 0; i < count && 7 + 2 * i < d.size(); ++i) {
        const size_t at = size_t{byte(6 + 2 * i)} << 8 | byte(7 + 2 * i);
        if (at >= d.size()) continue;
        const unsigned type = byte(at) >> 5;
        const size_t length = (byte(at) & 0x1Fu) + 1u, data = at + 1 + length;
        if (length != name.size() || data > d.size() || d.substr(at + 1, length) != name) continue;
        const size_t size = type == 3 || type == 7 ? 1 : type == 4 ? 2 : type == 5 ? 4 : 0;
        if (!size || size > d.size() - data) return false;
        value = 0;
        for (size_t k = 0; k < size; ++k) value = value << 8 | byte(data + k);
        return true;
    }
    return false;
}

std::string_view trimmed(std::string_view s) {
    constexpr std::string_view space = " \t\r";
    const size_t from = s.find_first_not_of(space);
    return from == s.npos ? std::string_view{} : s.substr(from, s.find_last_not_of(space) - from + 1);
}

// A whole number of up to three digits, from lo to hi.
bool number(std::string_view v, unsigned lo, unsigned hi, uint8_t& to) {
    if (v.empty() || v.size() > 3 || !std::all_of(v.begin(), v.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) return false;
    unsigned x = 0;
    for (const char ch : v) x = x * 10 + unsigned(ch - '0');
    if (x < lo || x > hi) return false;
    to = static_cast<uint8_t>(x);
    return true;
}

}  // namespace

unsigned take_sysconf_remote(std::string_view sysconf, ConsoleSettings& to) {
    uint32_t v = 0;
    // A console's own has its language. One without it was written by a game of an earlier version of this
    // port, from settings that were never loaded: its empty values muted the Wii Remote.
    if (!sysconf_number(sysconf, "IPL.LNG", v)) return 0;
    unsigned taken = 0;
    if (sysconf_number(sysconf, "BT.BAR", v)) to.sensor_bar_top = v != 0, ++taken;
    if (sysconf_number(sysconf, "BT.SENS", v) && v >= 1 && v <= 5) to.ir_sensitivity = static_cast<uint8_t>(v), ++taken;
    if (sysconf_number(sysconf, "BT.MOT", v)) to.rumble = v != 0, ++taken;
    if (sysconf_number(sysconf, "BT.SPKV", v) && v <= 127) to.speaker_volume = static_cast<uint8_t>(v), ++taken;
    return taken;
}

void take_remote_text(std::string_view text, ConsoleSettings& to, std::vector<std::string>& mistakes) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // (Notepad's mark)
    for (unsigned number_of_line = 1; !text.empty(); ++number_of_line) {
        const size_t end = text.find('\n');
        const std::string_view line = trimmed(text.substr(0, end));
        text = end == text.npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.front() == '#') continue;
        const size_t equals = line.find('=');
        const std::string_view key = trimmed(line.substr(0, equals));
        const std::string_view value = equals == line.npos ? std::string_view{} : trimmed(line.substr(equals + 1));
        bool ok = false;
        if (key == "sensor_bar") {
            if ((ok = value == "above" || value == "below")) to.sensor_bar_top = value == "above";
        } else if (key == "ir_sensitivity") {
            ok = number(value, 1, 5, to.ir_sensitivity);
        } else if (key == "rumble") {
            if ((ok = value == "on" || value == "off")) to.rumble = value == "on";
        } else if (key == "speaker_volume") {
            ok = number(value, 0, 127, to.speaker_volume);
        }
        if (!ok) mistakes.push_back("line " + std::to_string(number_of_line) + ": \"" + std::string(line) + "\" isn't understood");
    }
}

std::string remote_text(const ConsoleSettings& s) {
    return "# The Wii Remote settings a Wii keeps in its system settings (the Wii Menu's \"Sensor Bar\" and\n"
           "# \"Wii Remote Settings\" pages). Edit them here while the game is closed; the HOME Button Menu's\n"
           "# volume and rumble are written back here. Delete the file to get the defaults back.\n"
           "#   sensor_bar: below or above the screen (the pointer of a real Wii Remote is aimed accordingly)\n"
           "#   ir_sensitivity: 1 to 5 (the Wii Menu's default is 3)\n"
           "#   rumble: on or off\n"
           "#   speaker_volume: 0 to 127 (the Wii Menu's default is 88)\n"
           "sensor_bar = " + std::string(s.sensor_bar_top ? "above" : "below") + "\n"
           "ir_sensitivity = " + std::to_string(s.ir_sensitivity) + "\n"
           "rumble = " + std::string(s.rumble ? "on" : "off") + "\n"
           "speaker_volume = " + std::to_string(s.speaker_volume) + "\n";
}

}  // namespace fit
