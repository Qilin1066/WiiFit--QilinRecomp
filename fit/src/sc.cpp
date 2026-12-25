// The console settings (revolution/sc) this port's Wii reports (sc.hpp): what
// a console of the disc's region holds in SYSCONF, with the aspect ratio, language, sound and
// the Wii Remote's settings from the settings file. Nothing is read from a
// SYSCONF file; SCInit's load of it finishes at once.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "boot.hpp"
#include "game.hpp"
#include "os.hpp"
#include "remote_settings.hpp"
#include "sc.hpp"
#include "sdk.hpp"
#include "qilin/host/paths.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/file.hpp"
#include "qilin/rt/file_worker.hpp"
#include "qilin/rt/system.hpp"

namespace fit {
namespace rt = qilin::rt;
using rt::Cpu;

namespace {

ConsoleSettings g_settings;
bool g_remote_loaded = false;  // the Wii Remote settings read (load_wii_remote_settings)

}  // namespace

uint32_t product_area() {
    switch (area_of(game().id)) {
    case Area::japan: return 0;
    case Area::europe: return 2;
    case Area::korea: return 7;
    case Area::usa: break;
    }
    return kProductAreaUsa;
}
uint32_t eu_rgb60() { return area_of(game().id) == Area::europe ? 1 : 0; }

namespace {

// The language asked for if the disc has it (its description's, else its region's: game.hpp),
// else the disc's first (English on both USA discs): a game given one it has no text for
// shows none.
uint32_t language() {
    const auto have = game().languages;
    for (uint8_t l : have)
        if (l == g_settings.language) return l;
    return have.empty() ? 1 : have[0];
}

void SCInit(Cpu&) {}
void SCCheckStatus(Cpu& c) { c.r[3] = 0; }  // SC_STATUS_READY
void SCGetAspectRatio(Cpu& c) { c.r[3] = g_settings.widescreen ? 1 : 0; }  // SC_ASPECT_RATIO_16x9 or 4x3
void SCGetEuRgb60Mode(Cpu& c) { c.r[3] = eu_rgb60(); }
void SCGetLanguage(Cpu& c) { c.r[3] = language(); }
void SCGetProgressiveMode(Cpu& c) { c.r[3] = kProgressive; }
// (Anything but mono, stereo or surround is read as stereo, as SC reads a bad value.)
void SCGetSoundMode(Cpu& c) { c.r[3] = g_settings.sound <= 2 ? g_settings.sound : 1; }
void SCGetProductArea(Cpu& c) { c.r[3] = product_area(); }
void SCGetDisplayOffsetH(Cpu& c) { c.r[3] = 0; }  // the picture's sideways shift: none
// () -> u32: the seconds the console's clock is set off its counter, here none. It takes no
// argument and returns the bias itself: it was taken as (u32* bias) -> TRUE, so it wrote a zero
// wherever r3 happened to point and returned a bias of 1 second.
void SCGetCounterBias(Cpu& c) { c.r[3] = 0; }
// (Kept to 1-5 as SC keeps it: the settings could hold 0, or more than the Wii Menu's five steps.)
void SCGetBtDpdSensibility(Cpu& c) { c.r[3] = std::clamp<uint32_t>(g_settings.ir_sensitivity, 1, 5); }
void SCGetWpadSensorBarPosition(Cpu& c) { c.r[3] = g_settings.sensor_bar_top ? 1 : 0; }
void SCGetWpadSpeakerVolume(Cpu& c) { c.r[3] = std::min<uint32_t>(g_settings.speaker_volume, 127); }  // (as SC keeps it)
// (volume) -> TRUE: the HOME Button Menu's, kept in wii-remote.txt as a console keeps it. (SCSet* answer
// whether the item was set: r3 was left holding the argument, so a volume of 0 read as a failure.)
void SCSetWpadSpeakerVolume(Cpu& c) {
    save_wpad_settings(static_cast<uint8_t>(std::min<uint32_t>(c.r[3], 127)), g_settings.rumble);
    c.r[3] = 1;
}
void SCGetWpadMotorMode(Cpu& c) { c.r[3] = g_settings.rumble ? 1 : 0; }
void SCSetWpadMotorMode(Cpu& c) {  // (mode) -> TRUE
    save_wpad_settings(g_settings.speaker_volume, c.r[3] != 0);
    c.r[3] = 1;
}
// MPLS.MOVIE (Wii Sports Resort): whether the MotionPlus introduction movie has
// been shown. Not yet, the game hands over to the movie (OSExecl, exec.cpp),
// which here marks it shown and starts the game again.
void SCGetMplsMoviePlay(Cpu& c) { c.r[3] = mpls_movie_seen() ? 1 : 0; }
// The WiiConnect24 terms (EULA): not agreed to, as on a console that has never
// been online. The simple address (the console's region for online services):
// none set, so the call says it found nothing (FALSE).
void SCGetEULA(Cpu& c) { c.r[3] = 0; }
void SCGetSimpleAddressRegionIdHi(Cpu& c) { c.r[3] = 0; }  // (u8* id) -> BOOL

// Settings the SDK reads from the console's settings file, which SCInit (replaced) never loads: the
// originals read an empty buffer, and SCFlushAsync would write it out through the NAND's IPC.
// Idle mode (SCIdleModeInfo*: WiiConnect24 on standby, the slot's light) -> TRUE: both off.
void SCGetIdleMode(Cpu& c) {
    if (!guest_range_ok(c.r[3], 2)) {  // (written through into the host's memory)
        c.r[3] = 0;
        return;
    }
    rt::poke8(cached_view(c.r[3]), 0);
    rt::poke8(cached_view(c.r[3]) + 1, 0);
    c.r[3] = 1;
}
void SCGetScreenSaverMode(Cpu& c) { c.r[3] = 1; }  // (the screen burn-in reduction: on, as a console ships)
// The registered remotes (SCBtDeviceInfoArray*, 0x461 bytes: a count and 16 devices): none here,
// the remotes are the host's controllers (wpad.cpp). Setting them is kept by nobody.
void SCGetBtDeviceInfoArray(Cpu& c) {
    if (!guest_range_ok(c.r[3], 0x461)) {  // (cleared through into the host's memory)
        c.r[3] = 0;
        return;
    }
    std::memset(rt::guest_ptr(cached_view(c.r[3])), 0, 0x461);
    c.r[3] = 1;
}
void SCSetBtDeviceInfoArray(Cpu& c) { c.r[3] = 1; }
// (callback(SCStatus)): the settings are the program's own, so writing them succeeds at once: the
// callback hears SC_STATUS_OK at the next interrupt.
void SCFlushAsync(Cpu& c) {
    if (const uint32_t cb = c.r[3]) post_interrupt([cb](Cpu& cc) { guest_callback(cc, cb, 0, 0); });
}

const Hle kReplacements[] = {
    {"SCInit", SCInit},
    {"SCGetIdleMode", SCGetIdleMode},
    {"SCGetScreenSaverMode", SCGetScreenSaverMode},
    {"SCGetBtDeviceInfoArray", SCGetBtDeviceInfoArray},
    {"SCSetBtDeviceInfoArray", SCSetBtDeviceInfoArray},
    {"SCFlushAsync", SCFlushAsync},
    {"SCCheckStatus", SCCheckStatus},
    {"SCGetAspectRatio", SCGetAspectRatio},
    {"SCGetEuRgb60Mode", SCGetEuRgb60Mode},
    {"SCGetLanguage", SCGetLanguage},
    {"SCGetProgressiveMode", SCGetProgressiveMode},
    {"SCGetSoundMode", SCGetSoundMode},
    {"SCGetProductArea", SCGetProductArea},
    {"SCGetDisplayOffsetH", SCGetDisplayOffsetH},
    {"SCGetCounterBias", SCGetCounterBias},
    {"SCGetBtDpdSensibility", SCGetBtDpdSensibility},
    {"SCGetWpadSensorBarPosition", SCGetWpadSensorBarPosition},
    {"SCGetWpadSpeakerVolume", SCGetWpadSpeakerVolume},
    {"SCSetWpadSpeakerVolume", SCSetWpadSpeakerVolume},
    {"SCGetWpadMotorMode", SCGetWpadMotorMode},
    {"SCSetWpadMotorMode", SCSetWpadMotorMode},
    {"SCGetMplsMoviePlay", SCGetMplsMoviePlay},
    {"SCGetEULA", SCGetEULA},
    {"SCGetSimpleAddressRegionIdHi", SCGetSimpleAddressRegionIdHi},
};

}  // namespace

void set_console_settings(const ConsoleSettings& settings) { g_settings = settings; }
void save_wpad_settings(uint8_t speaker_volume, bool rumble) {
    const uint8_t volume = std::min<uint8_t>(speaker_volume, 127);
    if (volume == g_settings.speaker_volume && rumble == g_settings.rumble) return;
    g_settings.speaker_volume = volume;
    g_settings.rumble = rumble;
    save_wii_remote_settings();
}
const ConsoleSettings& console_settings() { return g_settings; }

// The settings file's [console] (main.cpp): language, widescreen, sound.
void set_console(unsigned language, bool widescreen, unsigned sound) {
    g_settings.language = static_cast<uint8_t>(language);
    g_settings.widescreen = widescreen;
    g_settings.sound = static_cast<uint8_t>(sound);
    load_wii_remote_settings();
}

namespace {
std::filesystem::path wii_remote_file() { return qilin::host::user_folder() / "wii-remote.txt"; }
}  // namespace

void load_wii_remote_settings() {
    if (std::exchange(g_remote_loaded, true)) return;
    // A console's own settings, if its flash was brought (shared2/sys/SYSCONF, as Dolphin keeps it too).
    std::string text;
    const std::filesystem::path sysconf = qilin::host::user_folder() / "nand" / "shared2" / "sys" / "SYSCONF";
    if (rt::read_file(sysconf, text))
        rt::log("console: %u Wii Remote settings taken from %s", take_sysconf_remote(text, g_settings), qilin::utf8_path(sysconf).c_str());
    // The player's own, over those. (No file until something is changed from the defaults.)
    if (!rt::read_file(wii_remote_file(), text)) return;
    std::vector<std::string> mistakes;
    take_remote_text(text, g_settings, mistakes);
    for (const std::string& m : mistakes) rt::log("console: wii-remote.txt, %s: left as it was", m.c_str());
}

// By the file worker: the game's thread asks (the HOME Button Menu), and the write's sync would hold it up.
void save_wii_remote_settings() {
    if (!g_remote_loaded) return;  // (a test's console has no file)
    rt::file_worker().post([file = wii_remote_file(), text = remote_text(g_settings)] {
        if (!rt::write_file_atomically(file, text))
            rt::log("console: the Wii Remote settings can't be written to %s: the change lasts until the game closes",
                    qilin::utf8_path(file).c_str());
    });
}

std::span<const rt::Provided> sc_replacements() {
    static const auto list = resolve(kReplacements);
    return list;
}

namespace {
std::filesystem::path mpls_movie_mark() { return qilin::host::user_folder() / "mpls_movie_seen"; }
}  // namespace
bool mpls_movie_seen() {
    std::error_code ec;
    return std::filesystem::exists(mpls_movie_mark(), ec);
}
void set_mpls_movie_seen() {
    if (FILE* f = rt::open_file(mpls_movie_mark(), "wb")) std::fclose(f);
}

}  // namespace fit
