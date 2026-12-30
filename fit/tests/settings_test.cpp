// The settings file (fit/src/settings.cpp): what it writes reads back
// the same, edits are read, and mistakes are reported with their line.
#include <chrono>
#include <cstdio>
#include <limits>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "settings.hpp"
#include "qilin/host/pad.hpp"
#include "qilin/rt/options.hpp"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool same(const fit::Settings& a, const fit::Settings& b) {
    if (a.scale != b.scale || a.fullscreen != b.fullscreen || a.monitor != b.monitor ||
        a.scaling != b.scaling || a.smooth != b.smooth || a.smaa != b.smaa || a.fsr != b.fsr || a.sharpness != b.sharpness || a.look != b.look || a.scanlines != b.scanlines || a.mask != b.mask ||
        a.anisotropy != b.anisotropy || a.msaa != b.msaa || a.fsr3 != b.fsr3 || a.fsr3_frame_generation != b.fsr3_frame_generation || a.draw_distance != b.draw_distance || a.lod_bias != b.lod_bias || a.true_color != b.true_color || a.vsync != b.vsync || a.low_latency != b.low_latency || a.gpu != b.gpu || a.rumble != b.rumble || a.second_player != b.second_player || a.speaker != b.speaker ||
        a.controller1 != b.controller1 || a.controller2 != b.controller2 || a.stick_threshold != b.stick_threshold ||
        a.trigger_threshold != b.trigger_threshold || a.pointer_deadzone != b.pointer_deadzone || a.rumble_strength != b.rumble_strength || a.phone_rumble != b.phone_rumble ||
        a.brightness != b.brightness || a.contrast != b.contrast || a.gamma != b.gamma || a.saturation != b.saturation ||
        a.colour_aid != b.colour_aid || a.colour_aid_strength != b.colour_aid_strength || a.muted != b.muted || a.mono != b.mono || a.balance != b.balance || a.night_mode != b.night_mode ||
        a.volume != b.volume || a.mute_unfocused != b.mute_unfocused || a.language != b.language || a.widescreen != b.widescreen || a.sound != b.sound ||
        a.aspect_w != b.aspect_w || a.aspect_h != b.aspect_h || a.aspect_auto != b.aspect_auto || a.hud != b.hud || a.sound_device != b.sound_device || a.sound_latency_ms != b.sound_latency_ms || a.window_width != b.window_width || a.window_height != b.window_height ||
        a.window_x != b.window_x || a.window_y != b.window_y || a.window_maximized != b.window_maximized || a.pause_unfocused != b.pause_unfocused ||
        a.pause_on_disconnect != b.pause_on_disconnect || a.pause_asleep != b.pause_asleep || a.hud_placement != b.hud_placement || a.hud_inset_x != b.hud_inset_x || a.hud_inset_y != b.hud_inset_y || a.frame_rate != b.frame_rate ||
        (a.frame_rate == fit::FrameRate::custom && a.frame_rate_hz != b.frame_rate_hz) || a.menu_size != b.menu_size || a.menu_language != b.menu_language ||
        a.texture_dump != b.texture_dump || a.texture_load != b.texture_load || a.board != b.board ||
        a.board_weight != b.board_weight || a.board_motion != b.board_motion || a.jog_pace != b.jog_pace || a.board_preset != b.board_preset ||
        a.board_preset_auto != b.board_preset_auto)
        return false;
    for (unsigned c = 0; c < fit::kControlCount; ++c) {
        if (a.controls[c].size() != b.controls[c].size()) return false;
        for (size_t i = 0; i < a.controls[c].size(); ++i) {
            const auto &x = a.controls[c][i], &y = b.controls[c][i];
            if (x.kind != y.kind || x.pad != y.pad || x.key != y.key) return false;
        }
    }
    return true;
}

// The error a text gives, or "" if it reads.
std::string error_of(const std::string& text, bool legacy = false) {
    fit::Settings s;
    std::string e;
    return fit::parse_settings(text, s, e, legacy) ? "" : e;
}

#include "settings_cross_regressions.inc"

// Every setting recomplauncher.json (the RecompLauncher frontend's description) writes into the
// game's settings file, as "section/name": a slider's key at its minimum, or a choice's value,
// must read: a section or name the game doesn't know sets the whole file aside as .ini.bad.
void check_frontend_keys() {
    std::ifstream in(std::filesystem::path(FIT_SOURCE_DIR) / "recomplauncher.json", std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(!json.empty(), "recomplauncher.json is read");
    // "key": "section/name", ... "min": N (a slider), and "section/name": "value" (defaults and choices).
    const std::regex slider(R"re("key"\s*:\s*"([a-z_]+)/([a-z_0-9]+)"[^}]*?"min"\s*:\s*(-?[0-9.]+))re");
    const std::regex value(R"re("([a-z_]+)/([a-z_0-9]+)"\s*:\s*"([^"]*)")re");
    int keys = 0;
    for (const std::regex* r : {&slider, &value})
        for (auto it = std::sregex_iterator(json.begin(), json.end(), *r); it != std::sregex_iterator(); ++it) {
            const std::smatch& m = *it;
            const std::string text = "[" + m[1].str() + "]\n" + m[2].str() + " = " + m[3].str() + "\n";
            const std::string error = error_of(text);
            if (!error.empty()) std::printf("  %s/%s = %s: %s\n", m[1].str().c_str(), m[2].str().c_str(), m[3].str().c_str(), error.c_str());
            check(error.empty(), "a setting recomplauncher.json writes is one the game reads");
            ++keys;
        }
    check(keys > 0, "recomplauncher.json has settings to check");
}

}  // namespace

int main() {
    {
        using qilin::rt::parse_press_timing;
        const auto tap = parse_press_timing("2.5");
        const auto held = parse_press_timing("1e+2+1.25");
        check(tap && tap->start == 2.5 && tap->duration == 0.2 &&
                  held && held->start == 100.0 && held->duration == 1.25,
              "press schedules read default and explicit durations, including exponential start times");
        check(!parse_press_timing("") && !parse_press_timing("4+") && !parse_press_timing("4+0") &&
                  !parse_press_timing("nan") && !parse_press_timing("4+inf") && !parse_press_timing("1e308+1e308"),
              "press schedules require complete, finite start and duration values");
    }
    {
        fit::Settings display;
        display.scale = 3;
        display.anisotropy = 8;
        display.scaling = qilin::host::Scaling::stretch;
        const std::string saved = fit::settings_text(display);
        fit::set_original_display(display, true);
        check(display.scaling == qilin::host::Scaling::fit, "Original keeps the console picture's shape");
        check(display.scale == 1 && display.anisotropy == 1, "Original uses native resolution and filtering");
        check(fit::settings_text(display) == saved, "Original does not change the saved picture settings");
        fit::set_original_display(display, false);
        check(display.scaling == qilin::host::Scaling::stretch, "leaving Original restores stretch scaling");
        check(display.scale == 3 && display.anisotropy == 8, "leaving Original restores the enhanced settings");
    }
    test_cross_game_settings();
    {
        std::vector<std::string> errors;
        const auto settings = fit::parse_settings_keeping_going("[display]\nvsync = invalid\nvsync = false\nvsync = true\n", errors);
        check(!settings.vsync && errors.size() == 2 && errors.back().find("set twice") != std::string::npos,
              "settings recovery keeps the first valid declaration of a key");
        errors.clear();
        const auto recovered = fit::parse_settings_keeping_going("[old]\nfuture = \"unterminated\n  [display]\nvsync = false\n", errors);
        check(!recovered.vsync && errors.size() == 1, "recovery skips unknown section contents until the next header");
    }
    using fit::Binding;
    namespace host = qilin::host;
    const fit::Settings d = fit::default_settings();

    {
        fit::Settings s;
        std::string e;
        check(fit::parse_settings(fit::settings_text(d), s, e) && same(s, d), "the defaults read back as written");
    }
    {
        fit::Settings s;
        std::string e;
        check(fit::parse_settings("", s, e) && same(s, d), "an empty file means the defaults");
    }
    {
        // Saved by an editor as UTF-16 (Notepad's "Unicode", either byte order) or with a lone CR at
        // each line's end: the same settings (each was set aside as unreadable, all back to defaults).
        const std::string utf8 = "[display]\r\nmonitor = \"\xC3\x89" "cran #2 \xF0\x9F\x8E\xAE\"\r\nfullscreen = true\r\n";
        std::u16string wide = u"[display]\r\nmonitor = \"\u00C9cran #2 \U0001F3AE\"\r\nfullscreen = true\r\n";
        std::string le = "\xFF\xFE", be = "\xFE\xFF";
        for (char16_t c : wide) le += char(c & 0xFF), le += char(c >> 8), be += char(c >> 8), be += char(c & 0xFF);
        std::string cr = utf8;
        std::erase(cr, '\n');
        fit::Settings want, s;
        std::string e;
        check(fit::parse_settings(utf8, want, e) && want.fullscreen && want.monitor == "\xC3\x89" "cran #2 \xF0\x9F\x8E\xAE", ("UTF-8 with CR LF: " + e).c_str());
        for (const auto& [text, what] : {std::pair{le, "UTF-16 LE"}, std::pair{be, "UTF-16 BE"}, std::pair{cr, "lone CR line ends"}}) {
            s = d;
            check(fit::parse_settings(text, s, e) && same(s, want), (std::string(what) + " reads as the same settings: " + e).c_str());
        }
    }
    {
        // pad:A is the button printed A: on a Switch Pro Controller (BAYX), its east button.
        using L = host::FaceLabel;
        const auto faces = host::face_buttons({L::b, L::a, L::y, L::x});  // south, east, west, north
        check(!d.controls[fit::kCtlA].empty() && d.controls[fit::kCtlA][0].pad == faces[1] &&
                  !d.controls[fit::kCtlB].empty() && d.controls[fit::kCtlB][0].pad == faces[0],
              "the defaults put the remote's A on a Switch pad's A (east) and B on its B (south)");
        check(d.controls[fit::kCtlOne][0].pad == faces[3] && d.controls[fit::kCtlTwo][0].pad == faces[2],
              "and 1 on its X (north), 2 on its Y (west)");
    }
    {
        fit::Settings s, written = d, back;
        std::string e;
        written.texture_dump = true, written.texture_load = false;
        check(!d.texture_dump && d.texture_load &&
                  fit::parse_settings("[display]\ntexture_dump = true\ntexture_load = false\n", s, e) && s.texture_dump && !s.texture_load &&
                  error_of("[display]\ntexture_dump = yes\n").find("texture_dump is true or false") != std::string::npos &&
                  fit::parse_settings(fit::settings_text(written), back, e) && same(back, written),
              "texture packs: dumping off and loading on by default, both switches read and written");
    }
    {
        fit::Settings s;
        std::string e;
        const bool ok = fit::parse_settings(
            "[Display]\n"
            "internal_scale = 3   # sharper\n"
            "\n"
            "[controls]\n"
            "  TWO = pad:Y , KEY:Right Shift,mouse\n"
            "home =\n",
            s, e);
        check(ok && s.scale == 3, "internal_scale is read, sections and names in any case");
        check(ok && s.controls[fit::kCtlTwo].size() == 3 && s.controls[fit::kCtlTwo][0].pad == host::kPadY &&
                  s.controls[fit::kCtlTwo][1].kind == Binding::kKey &&
                  s.controls[fit::kCtlTwo][1].key == "Right Shift" &&
                  s.controls[fit::kCtlTwo][2].kind == Binding::kMouse,
              "a control takes pads, keys with spaces in their names, and the mouse");
        check(ok && s.controls[fit::kCtlHome].empty(), "an empty list leaves a control unused");
        fit::Settings untouched = s;
        untouched.scale = d.scale;
        untouched.controls[fit::kCtlTwo] = d.controls[fit::kCtlTwo];
        untouched.controls[fit::kCtlHome] = d.controls[fit::kCtlHome];
        check(ok && same(untouched, d), "controls not mentioned keep their defaults");
    }
    check(error_of("[controls]\njab = pad:A\n").rfind("line 2: 'jab' isn't a Wii Remote button", 0) == 0,
          "an unknown control is reported with its line");
    check(error_of("[controls]\none = pad:Z\n").rfind("line 2: 'Z' isn't a pad button", 0) == 0, "an unknown pad button");
    check(error_of("[controls]\none = Z\n").rfind("line 2: 'Z' isn't an input", 0) == 0, "an input without its kind");
    check(error_of("[display]\ninternal_scale = 9\n").rfind("line 2: internal_scale is a whole number from 1 to 8", 0) == 0,
          "a scale out of range");
    {
        fit::Settings s;
        std::string e;
        check(fit::parse_settings("[display]\ninternal_scale = auto\nmatch_refresh = false\nvariable_refresh = true\n", s, e) &&
                  s.scale == 0 && !s.match_refresh && s.variable_refresh,
              "auto scale and the refresh switches");
    }
    check(error_of("[video]\nscale = 2\n").rfind("line 1: there's no section [video]", 0) == 0, "v0.17.0's [video] only in the old file");
    {
        fit::Settings s;
        std::string e;
        const bool ok = fit::parse_settings("[video]\nscale = 4\n[controls]\nhome = pad:Guide, key:Escape\n", s, e, true);
        check(ok && s.scale == 4, "the old file's scale carries over");
        check(ok && s.controls[fit::kCtlHome].size() == 2 && s.controls[fit::kCtlHome][1].key == "H",
              "the old file's Escape (now the menu's) becomes H");
    }
    check(error_of("[controls]\nplus = key:F1\n").find("kept for the program") != std::string::npos, "F1 can't be bound");
    check(error_of("[controls]\nplus = key:escape\n").find("kept for the program") != std::string::npos, "nor Escape");
    check(error_of("[controls]\nplus = key:F9\n").find("kept for the program") != std::string::npos, "nor F9 (a capture)");
    {  // the comma key, as the menu binds it (SDL names it ","), is written key:, and read back
        fit::Settings s = fit::default_settings(), back;
        s.controls[fit::kCtlA] = {Binding{Binding::kKey, 0, ","}, Binding{Binding::kPad, host::kPadB, {}}};
        s.controls[fit::kCtlOne] = {Binding{Binding::kPad, host::kPadA, {}}, Binding{Binding::kKey, 0, ","}};
        s.controls[fit::kCtlTwo] = {Binding{Binding::kKey, 0, "Keypad ,"}, Binding{Binding::kPad, host::kPadX, {}}};  // the keypad's
        s.controls[fit::kCtlPlus] = {Binding{Binding::kPad, host::kPadY, {}}, Binding{Binding::kKey, 0, "Keypad ,"}};
        std::string e;
        check(fit::parse_settings(fit::settings_text(s), back, e) && back.controls[fit::kCtlA] == s.controls[fit::kCtlA] &&
                  back.controls[fit::kCtlOne] == s.controls[fit::kCtlOne] && back.controls[fit::kCtlTwo] == s.controls[fit::kCtlTwo] &&
                  back.controls[fit::kCtlPlus] == s.controls[fit::kCtlPlus],
              "the comma key reads back from the file, first or last in a list");
        check(error_of("[controls]\na = key:, pad:B\n").find("needs a key's name") != std::string::npos,
              "but key: followed by another input is still a key without a name");
    }
    {  // a key whose name has a # (SDL's "Keypad #") isn't cut short there, as a comment
        fit::Settings s = fit::default_settings(), back;
        s.controls[fit::kCtlA] = {Binding{Binding::kKey, 0, "Keypad #"}, Binding{Binding::kPad, host::kPadB, {}}};
        std::string e;
        check(fit::parse_settings(fit::settings_text(s), back, e) && back.controls[fit::kCtlA] == s.controls[fit::kCtlA],
              "a key named with a # reads back from the file");
    }
    {
        fit::Settings s;
        std::string e;
        const bool ok = fit::parse_settings("[display]\npreset = desktop\nanisotropy = 4\n", s, e);
        check(ok && s.scale == 0 && s.anisotropy == 4, "a preset, then a key that overrides it");
        check(!fit::parse_settings("[display]\npreset = huge\n", s, e) && e.find("presets are") != std::string::npos,
              "an unknown preset");
        check(error_of("[display]\nanisotropy = 3\n").find("1, 2, 4, 8 or 16") != std::string::npos, "anisotropy is a power of two");
        check(!error_of("[display]\nmenu_language = klingon\n").empty(), "a language the menu doesn't have");
        check(s.msaa == 4 && fit::Settings{}.msaa == 1, "multisampling: off by default, 4x in the desktop preset");
        {
            fit::Settings o, l;
            std::string eo;
            check(fit::parse_settings("[display]\npreset = original\n", o, eo) && o.msaa == 1 &&
                      fit::parse_settings("[display]\npreset = low-end\n", l, eo) && l.msaa == 1,
                  "multisampling: off in the original and low-end presets");
        }
        check(fit::parse_settings("[display]\nmsaa = off\n", s, e) && s.msaa == 1 && fit::parse_settings("[display]\nmsaa = 2\n", s, e) &&
                  s.msaa == 2 && fit::settings_text(s).find("\nmsaa = 2\n") != std::string::npos &&
                  fit::settings_text(fit::Settings{}).find("\nmsaa = off\n") != std::string::npos,
              "msaa: off, 2, 4 or 8, written back as read");
        check(error_of("[display]\nmsaa = 3\n").find("msaa is off, 2, 4 or 8") != std::string::npos &&
                  error_of("[display]\nmsaa = 16\n").find("msaa is off, 2, 4 or 8") != std::string::npos &&
                  error_of("[display]\nmsaa = lots\n").find("msaa is off, 2, 4 or 8") != std::string::npos,
              "msaa that isn't off or a power of two up to 8");
        check(fit::Settings{}.fsr3 == fit::Fsr3::off && !fit::Settings{}.fsr3_frame_generation &&
                  fit::settings_text(fit::Settings{}).find("\nfsr3 = off\nfsr3_frame_generation = false\n") != std::string::npos,
              "FSR 3: off by default, and written so");
        check(fit::parse_settings("[display]\nfsr3 = quality\nfsr3_frame_generation = true\n", s, e) && s.fsr3 == fit::Fsr3::quality &&
                  s.fsr3_frame_generation && fit::settings_text(s).find("\nfsr3 = quality\nfsr3_frame_generation = true\n") != std::string::npos &&
                  error_of("[display]\nfsr3 = ultra\n").find("fsr3 is off, native") != std::string::npos,
              "fsr3: its modes, written back as read");
        check(!fit::fsr3_allowed(fit::Fsr3::native, 1) && fit::fsr3_allowed(fit::Fsr3::native, 2) &&
                  !fit::fsr3_allowed(fit::Fsr3::quality, 2) && fit::fsr3_allowed(fit::Fsr3::quality, 3) &&
                  !fit::fsr3_allowed(fit::Fsr3::balanced, 3) && fit::fsr3_allowed(fit::Fsr3::balanced, 4) &&
                  !fit::fsr3_allowed(fit::Fsr3::performance, 3) && fit::fsr3_allowed(fit::Fsr3::performance, 4) &&
                  !fit::fsr3_allowed(fit::Fsr3::off, 8),
              "FSR 3 is offered where it's given at least twice the console's resolution");
        fit::Settings o, l, t;
        std::string eo;
        check(fit::parse_settings("[display]\npreset = original\n", o, eo) && !o.true_color &&
                  fit::parse_settings("[display]\npreset = low-end\n", l, eo) && l.true_color &&
                  fit::parse_settings("[display]\npreset = original\ntrue_color = true\n", t, eo) && t.true_color && s.true_color,
              "true colour: off in the original preset alone, and a key of its own");
    }
    {
        // An older file names the Nunchuk's C and Z on the pad's shoulder buttons and the C and Z keys, and
        // none of the board's feet: the feet keep their other defaults, not those inputs as well.
        fit::Settings old;
        std::string e;
        check(fit::parse_settings("[controls]\nc = pad:LB, key:C\nz = pad:RB, key:Z\n", old, e) &&
                  old.controls[fit::kCtlLeftFootOff].empty() && old.controls[fit::kCtlRightFootOff].empty() &&
                  old.controls[fit::kCtlC].size() == 2 && old.controls[fit::kCtlNunchukPlug] == d.controls[fit::kCtlNunchukPlug],
              "a control added since the file was written doesn't share an input the file gives another");
        fit::Settings mine;
        check(fit::parse_settings("[controls]\nleft_foot_off = key:C\nc = key:C\n", mine, e) &&
                  mine.controls[fit::kCtlLeftFootOff].size() == 1 && mine.controls[fit::kCtlC].size() == 1,
              "an input the file itself gives two controls stays on both");
        fit::Settings pace;
        check(!fit::parse_settings("[controls]\njog_pace = 99\n", pace, e) && fit::parse_settings("[controls]\njog_pace = 220\n", pace, e) &&
                  pace.jog_pace == 220,
              "the running pace is kept to 100-220 steps a minute");
        fit::Settings mapping;
        check(d.board_preset == 0 && fit::parse_settings("[controls]\nboard_preset = Tilt\n", mapping, e) && mapping.board_preset == 3 &&
                  !fit::parse_settings("[controls]\nboard_preset = surfing\n", mapping, e) && e.find("hula") != std::string::npos &&
                  mapping.board_preset == 3,
              "the board's exercise mapping by its name (any case); an unknown one is refused, naming them, the old kept");
        fit::Settings older;
        check(fit::parse_settings("[controls]\none = key:F6\n", older, e) && older.controls[fit::kCtlBoardPreset].empty() &&
                  d.controls[fit::kCtlBoardPreset].size() == 1,
              "the next-mapping control, added since, leaves F6 to a file that gives it to another control");
    }
    {
        fit::Settings s = d;
        s.fullscreen = true, s.monitor = "DELL U2720Q", s.scaling = qilin::host::Scaling::integer;
        s.smooth = false, s.look = qilin::host::Look::crt, s.scanlines = 80, s.mask = 0, s.scale = 5, s.anisotropy = 8, s.msaa = 8, s.fsr3 = fit::Fsr3::balanced, s.fsr3_frame_generation = true;
        s.vsync = false, s.gpu = "AMD Radeon RX 6600", s.rumble = false, s.second_player = 1, s.speaker = false, s.language = 3, s.widescreen = false, s.sound = 0;
        s.controller1 = "guid:n:70616431:0", s.controller2 = "guid:n:70616432:0";
        s.stick_threshold = 20, s.trigger_threshold = 30, s.pointer_deadzone = 10, s.rumble_strength = 45, s.phone_rumble = true;
        s.volume = 65, s.mute_unfocused = true, s.muted = true, s.mono = true, s.balance = -35, s.night_mode = true;
        s.brightness = 110, s.contrast = 90, s.gamma = 120, s.saturation = 80, s.colour_aid = 2, s.colour_aid_strength = 60;
        s.smaa = true, s.fsr = true, s.sharpness = 35;
        s.sound_device = "Speakers (High Definition Audio Device)", s.sound_latency_ms = 15;
        s.window_width = 1600, s.window_height = 900, s.window_x = -1200, s.window_y = 40, s.window_maximized = true;
        s.pause_unfocused = true, s.pause_on_disconnect = true, s.pause_asleep = false;
        s.hud_placement = fit::HudPlacement::custom, s.hud_inset_x = 5, s.hud_inset_y = 25;
        s.aspect_w = 64, s.aspect_h = 27, s.hud = fit::Hud::middle, s.frame_rate = fit::FrameRate::unlimited;
        s.low_latency = false, s.match_refresh = false, s.variable_refresh = true, s.performance_overlay = true, s.menu_size = 140, s.menu_language = 3;
        s.texture_dump = true, s.texture_load = false, s.draw_distance = 16, s.lod_bias = -3, s.true_color = false;
        s.controller3 = "guid:n:70616433:0", s.controller4 = "guid:n:70616434:0", s.nunchuk = 2, s.motion_controls = false;
        s.board = 0, s.board_weight = 75, s.board_motion = true, s.jog_pace = 190, s.board_preset = 6, s.board_preset_auto = false;
        for (unsigned c = 0; c < fit::kControlCount; ++c) s.controls[c] = {{Binding::kKey, 0, "Keypad " + std::to_string(c)}};
        s.controls[fit::kCtlOne] = {{Binding::kPad, host::kPadLT, {}}, {Binding::kKey, 0, "Left Shift"}};
        fit::Settings back;
        std::string e;
        check(fit::parse_settings(fit::settings_text(s), back, e) && same(back, s), "every setting reads back as written");
        // ... every one: each key the file has is written otherwise for s than for the defaults (a key
        // added to the file and not to s above would read back unchecked).
        const auto keys = [](const std::string& text) {
            std::map<std::string, std::string> out;
            std::string section;
            std::istringstream in(text);
            for (std::string l; std::getline(in, l);) {
                if (l.empty() || l[0] == '#') continue;
                if (l[0] == '[') section = l;
                else if (const size_t eq = l.find(" ="); eq != std::string::npos) out[section + l.substr(0, eq)] = l.substr(eq);
            }
            return out;
        };
        const auto written = keys(fit::settings_text(s)), defaults = keys(fit::settings_text(d));
        std::string unchanged;
        for (const auto& [key, value] : defaults)
            if (!written.contains(key) || written.at(key) == value) unchanged += " " + key;
        check(!defaults.empty() && unchanged.empty(), ("every key of the file is in that check (unchanged:" + unchanged + ")").c_str());
        check(fit::settings_text(back) == fit::settings_text(s), "and every one is written back as it was read");
        s.aspect_w = s.aspect_h = 0, s.aspect_auto = true, s.hud = fit::Hud::stretched;
        check(fit::parse_settings(fit::settings_text(s), back, e) && same(back, s), "aspect auto and a stretched HUD read back");
    }
    {
        // The picture's shape: the console's own unless asked for wider, never past 4:1.
        fit::Settings s;
        std::string e;
        check(d.aspect_w == 0 && d.aspect_h == 0 && !d.aspect_auto && d.hud == fit::Hud::edges, "the console's shape by default");
        check(fit::aspect_ratio(d, 3.0f) == 16.0f / 9.0f, "by default the console's 16:9 whatever the screen");
        check(fit::aspect_ratio(d, 3.0f, 4.0f / 3.0f) == 4.0f / 3.0f,
              "a console that started 4:3 stays 4:3 when Widescreen is ticked before its next start");
        check(fit::parse_settings("[display]\naspect = 21:9\nhud = middle\n", s, e) && s.aspect_w == 21 && s.aspect_h == 9 &&
                  s.hud == fit::Hud::middle && fit::aspect_ratio(s, 1.0f) == 21.0f / 9.0f,
              "aspect width:height and the HUD's place");
        check(fit::parse_settings("[display]\naspect = auto\n", s, e) && s.aspect_auto && fit::aspect_ratio(s, 2.4f) == 2.4f &&
                  fit::aspect_ratio(s, 1.25f) == 16.0f / 9.0f && fit::aspect_ratio(s, 6.0f) == 4.0f,
              "auto: the screen's, between the console's and 4:1");
        check(fit::parse_settings("[display]\naspect = 4:3\n[console]\nwidescreen = false\n", s, e) &&
                  fit::aspect_ratio(s, 2.0f) == 4.0f / 3.0f && fit::console_aspect(s) == 4.0f / 3.0f,
              "4:3 with the console's widescreen off");
        check(fit::parse_settings("[display]\naspect = 4:3\n", s, e) && fit::aspect_ratio(s, 2.0f) == 16.0f / 9.0f,
              "never narrower than the console's own");
        check(error_of("[display]\naspect = 5:1\n").find("from 4:3 to 4:1") != std::string::npos, "wider than 4:1 is refused");
        check(error_of("[display]\naspect = 1:1\n").find("from 4:3 to 4:1") != std::string::npos, "narrower than 4:3 is refused");
        check(error_of("[display]\naspect = wide\n").find("aspect is console, auto") != std::string::npos, "an aspect that isn't one");
        check(error_of("[display]\nhud = left\n").find("hud is edges, middle or stretched") != std::string::npos, "a HUD place that isn't one");
        check(d.frame_rate == fit::FrameRate::original, "the game's own frame rate by default");
        check(fit::parse_settings("[display]\nframe_rate = display\n", s, e) && s.frame_rate == fit::FrameRate::display,
              "frame_rate display");
        fit::Settings back;
        check(fit::parse_settings("[display]\nframe_rate = 144\n", s, e) && s.frame_rate == fit::FrameRate::custom && s.frame_rate_hz == 144 &&
                  fit::parse_settings(fit::settings_text(s), back, e) && same(back, s),
              "a frame rate of one's own, and it reads back");
        check(fit::parse_settings("[display]\nframe_rate = 60\n", s, e) && s.frame_rate == fit::FrameRate::original, "60 is the game's own");
        for (const char* bad : {"59", "1001", "fast", "-5", ""})
            check(error_of(std::string("[display]\nframe_rate = ") + bad + "\n").find("frame_rate is original, display, unlimited or") != std::string::npos,
                  "a frame rate that isn't one");
        check(error_of("[display]\nmenu_size = 300\n").find("from 60 to 250") != std::string::npos, "a menu size out of range");
    }
    {
        // The menu's presets, and its "Picture settings back to the defaults".
        fit::Settings s = d;
        s.scale = 4, s.msaa = 8, s.frame_rate = fit::FrameRate::unlimited, s.aspect_auto = true, s.volume = 30, s.gpu = "A card";
        check(fit::apply_preset(s, "low-end") && s.scale == 1 && s.msaa == 1 && s.frame_rate == fit::FrameRate::original && !s.aspect_auto &&
                  s.true_color && s.volume == 30,
              "low-end: the console's picture, the rest left");
        check(fit::apply_preset(s, "desktop") && s.scale == 0 && s.msaa == 4 && s.frame_rate == fit::FrameRate::display && s.aspect_auto,
              "desktop: the screen's");
        check(!fit::apply_preset(s, "none"), "no such preset");
        s.menu_size = 150, s.menu_language = 3, s.fullscreen = true, s.window_x = 12, s.jog_pace = 200, s.language = 3, s.controls[fit::kCtlOne].clear();
        fit::Settings kept = d;
        kept.menu_size = 150, kept.menu_language = 3, kept.fullscreen = true, kept.window_x = 12, kept.jog_pace = 200, kept.language = 3, kept.volume = 30, kept.gpu = "A card";
        kept.controls[fit::kCtlOne].clear();
        fit::default_picture(s);
        check(same(s, kept), "the picture's settings back to the defaults, everything else kept");
    }
    {
        // SMAA and FSR 1 (from Billy Hatcher's): off by default and in the original preset, the display told.
        fit::Settings s;
        std::string e;
        check(!d.smaa && !d.fsr && d.sharpness == 80, "SMAA and FSR off by default, sharpness 80");
        check(fit::parse_settings("[display]\nsmaa = true\nfsr = true\nsharpness = 0\n", s, e) && s.smaa && s.fsr && s.sharpness == 0,
              "SMAA, FSR and its sharpness");
        const auto pic = fit::picture_of(s);
        check(pic.smaa && pic.fsr && pic.sharpness == 0.0f, "and the display is told");
        check(fit::parse_settings("[display]\nsmaa = true\nfsr = true\npreset = original\n", s, e) && !s.smaa && !s.fsr &&
                  fit::parse_settings("[display]\npreset = original\nsmaa = true\n", s, e) && s.smaa,
              "the original preset turns SMAA and FSR off; a key after it turns one on");
        check(error_of("[display]\nsmaa = on\n").find("smaa is true or false") != std::string::npos &&
                  error_of("[display]\nfsr = yes\n").find("fsr is true or false") != std::string::npos,
              "SMAA and FSR are switches");
        check(error_of("[display]\nsharpness = 101\n").find("from 0 to 100") != std::string::npos, "sharpness out of range");
    }
    {
        // The HUD moved in from the edges (Simpsons Road Rage's hud_placement): original by default, 0-25 percent.
        fit::Settings s;
        std::string e;
        check(d.hud_placement == fit::HudPlacement::original && d.hud_inset_x == 0 && d.hud_inset_y == 0, "the HUD where the game puts it by default");
        check(fit::parse_settings("[display]\nhud_placement = custom\nhud_inset_x = 7\nhud_inset_y = 25\n", s, e) &&
                  s.hud_placement == fit::HudPlacement::custom && s.hud_inset_x == 7 && s.hud_inset_y == 25,
              "hud_placement custom and its insets");
        check(error_of("[display]\nhud_placement = moved\n").find("hud_placement is original or custom") != std::string::npos,
              "a placement that isn't one");
        check(error_of("[display]\nhud_inset_x = 26\n").find("from 0 to 25") != std::string::npos &&
                  error_of("[display]\nhud_inset_y = -1\n").find("from 0 to 25") != std::string::npos,
              "insets past 25 percent, or negative, don't read");
    }
    check(error_of("[display]\nlook = vhs\n").find("look is plain or crt") != std::string::npos, "an unknown look");
    check(error_of("[display]\nscanlines = 101\n").find("from 0 to 100") != std::string::npos, "scanlines out of range");
    check(error_of("[console]\nlanguage = 7\n").find("language is 0 (Japanese)") != std::string::npos, "a language no disc has");
    {
        fit::Settings dutch;
        std::string e;
        check(fit::parse_settings("[console]\nlanguage = 6\n", dutch, e) && dutch.language == 6, "Dutch, a European disc's, is taken");
        fit::Settings deep;
        check(!fit::parse_settings("[display]\ndraw_distance = 3\n", deep, e) && deep.draw_distance == 1, "a refused draw distance isn't kept");
        std::vector<std::string> problems;
        check(fit::parse_settings_keeping_going("[display]\ndraw_distance = 3\n", problems).draw_distance == 1,
              "... nor when the rest of the file is read past it");
        fit::Settings o = fit::default_settings();
        o.draw_distance = 8;
        fit::set_original_display(o, true);
        const unsigned shown = o.draw_distance;
        fit::set_original_display(o, false);
        check(shown == 1 && o.draw_distance == 8, "Original draws at the console's distance, and gives the setting back");
    }
    {
        // The phone's own motor: off unless chosen, so in a file from before it too; the controllers' rumble isn't touched.
        fit::Settings t;
        std::string e;
        check(!d.phone_rumble && fit::parse_settings("[controls]\nrumble = true\n", t, e) && !t.phone_rumble && t.rumble,
              "the phone doesn't rumble by itself, nor with a file that doesn't name it");
        check(fit::parse_settings("[controls]\nphone_rumble = true\n", t, e) && t.phone_rumble && t.rumble == d.rumble, "it does when chosen");
        fit::default_picture(t);
        check(t.phone_rumble, "and the picture's defaults leave that");
        check(error_of("[controls]\nphone_rumble = maybe\n").find("phone_rumble is true or false") != std::string::npos, "true or false only");
    }
    check(error_of("[controls]\nrumble = maybe\n").find("rumble is true or false") != std::string::npos, "a boolean that isn't");
    check(error_of("[controls]\nsecond_player = third controller\n").find("second_player is off") != std::string::npos, "a second player that isn't");
    {
        fit::Settings t;
        std::string e;
        check(fit::parse_settings("[controls]\nsecond_player = first controller\n", t, e) && t.second_player == 2 && d.second_player == 0,
              "a second player on the first controller; none by default");
    }
    check(error_of("scale = 2\n").rfind("line 1: 'scale' comes before any [section]", 0) == 0, "a setting outside a section");
    check(error_of("[audio]\n").rfind("line 1: there's no section [audio]", 0) == 0, "an unknown section");
    {
        // The data folder's file: written with the defaults, from v0.17.0's when that's there.
        std::filesystem::path dir = std::filesystem::temp_directory_path() / "wiifit_settings_test";
        dir += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        {
            std::ofstream old(dir / "settings.ini");
            old << "[video]\nscale = 2\n[controls]\nhome = key:Escape\n";
        }
        const fit::Settings s = fit::load_settings(dir);
        check(s.scale == 2 && std::filesystem::exists(dir / "wiifit.ini") && std::filesystem::exists(dir / "settings.ini.old") &&
                  !std::filesystem::exists(dir / "settings.ini"),
              "v0.17.0's settings.ini becomes wiifit.ini");
        fit::Settings changed = s;
        changed.look = qilin::host::Look::crt;
        check(fit::save_settings(dir, changed) && fit::load_settings(dir).look == qilin::host::Look::crt,
              "saving, then loading, keeps a change");
        {
            // Nothing changed: the file isn't written again. Edited meanwhile: the edit is kept beside it.
            const auto file = dir / "wiifit.ini", aside = dir / "wiifit.ini.edited";
            const auto long_ago = std::filesystem::last_write_time(file) - std::chrono::hours(24);
            std::filesystem::last_write_time(file, long_ago);
            const auto then = std::filesystem::last_write_time(file);
            check(fit::save_settings(dir, changed) && std::filesystem::last_write_time(file) == then, "settings that didn't change aren't written again");
            {
                std::ofstream edit(file, std::ios::app | std::ios::binary);
                edit << "# my own line\n";
            }
            fit::Settings next = changed;
            next.volume = 61;
            check(fit::save_settings(dir, next) && std::filesystem::exists(aside), "an edit made while the game ran is kept as wiifit.ini.edited");
            const std::string kept = [&] {  // (closed again before the file is removed: Windows refuses that while it is open)
                std::ifstream in(aside, std::ios::binary);
                return std::string((std::istreambuf_iterator<char>(in)), {});
            }();
            check(kept.find("# my own line") != std::string::npos && fit::load_settings(dir).volume == 61, "with the edit in it, and the new settings in the file");
            std::filesystem::remove(aside);
            next.volume = 62;
            check(fit::save_settings(dir, next) && !std::filesystem::exists(aside), "the game's own changes aren't taken for an edit");
        }
        {
            fit::Settings s2 = fit::default_settings();
            check(fit::changed_settings(s2).empty(), "the defaults have nothing changed");
            s2.volume = 40, s2.sound_device = "Alex's headphones";
            const auto lines = fit::changed_settings(s2);
            check(lines.size() == 2 && lines[0] == "controls.sound_device = (set)" && lines[1] == "controls.volume = 40",
                  "a report has the changed settings, and no device's own name");
        }
        std::filesystem::remove_all(dir);
    }
    {
        // A data folder named outside the system's code page, as a Japanese or
        // accented user name makes %LOCALAPPDATA%: the file is written and read there.
        std::filesystem::path dir = std::filesystem::temp_directory_path() / u8"wiifit_settings_test_設定_Ærø";
        dir += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        fit::Settings changed = fit::load_settings(dir);
        check(changed.first_start && !fit::load_settings(dir).first_start, "the first start is known, once");
        check(std::filesystem::exists(dir / "wiifit.ini"), "the defaults are written in a Unicode-named folder");
        changed.look = qilin::host::Look::crt;
        check(fit::save_settings(dir, changed) && fit::load_settings(dir).look == qilin::host::Look::crt &&
                  !std::filesystem::exists(dir / "wiifit.ini.tmp"),
              "saving, then loading, in a Unicode-named folder");
        {
            const auto old_temporary = dir / "wiifit.ini.tmp";
            std::filesystem::create_directory(old_temporary);
            check(fit::save_settings(dir, changed) && std::filesystem::is_directory(old_temporary),
                  "saving uses a fresh temporary without consuming an existing .tmp path");
            std::filesystem::remove(old_temporary);
        }
        {
            // wiifit.ini held for a moment while it's replaced (a virus scanner or the search indexer reading
            // it, as they do a file just written; the C runtime's open doesn't share deletion, as theirs
            // don't): the save waits for it. (It failed at once.)
            auto held = std::make_unique<std::ifstream>(dir / "wiifit.ini", std::ios::binary);
            check(held->is_open(), "wiifit.ini is opened as a scanner would");
            std::thread release([&held] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                held.reset();
            });
            fit::Settings held_change = changed;
            held_change.volume = 37;
            const bool saved = fit::save_settings(dir, held_change);
            release.join();
            check(saved && fit::load_settings(dir).volume == 37 && !std::filesystem::exists(dir / "wiifit.ini.tmp"),
                  "a save over wiifit.ini held for a moment waits for it and is written");
        }
        std::filesystem::remove_all(dir);
    }
    check(error_of("[controls]\na = pad:A\na = pad:B\n").rfind("line 3: 'a' is set twice", 0) == 0, "a control set twice");
    check(error_of("[controls]\r\na = pad:A\r\n").empty(), "Windows line endings");

    check(error_of("[controls]\nsecond_player = second controller\ncontroller1 = same\ncontroller2 = same\n").find("same explicit controller") !=
              std::string::npos,
          "one device cannot be assigned to both players");
    // A place the mode doesn't play may keep any controller: with player one on the keyboard,
    // controller1 isn't read (it once refused the file after a change of mode); with no second
    // player, controller2 isn't.
    check(error_of("[controls]\nsecond_player = first controller\ncontroller1 = same\ncontroller2 = same\n").empty(),
          "player one on the keyboard: controller1 is unused and may name player two's");
    check(error_of("[controls]\nsecond_player = off\ncontroller1 = same\ncontroller2 = same\n").empty(),
          "no second player: controller2 is unused and may name player one's");
    check(error_of("[controls]\nsecond_player = first controller\ncontroller2 = same\ncontroller4 = same\n").find("same explicit controller") !=
              std::string::npos,
          "players two and four can't share a controller");
    check(error_of("[controls]\nstick_threshold = 0\n").find("from 5 to 95") != std::string::npos, "stick threshold range");
    check(error_of("[controls]\nvolume = 101\n").find("from 0 to 100") != std::string::npos, "volume range");
    {
        fit::Settings s;
        std::string e;
        check(d.sound_latency_ms == 40 && fit::parse_settings("[controls]\nsound_latency = 12\n", s, e) && s.sound_latency_ms == 12,
              "sound latency: 40 ms by default (as before the setting), any from 10");
    }
    check(error_of("[controls]\nsound_latency = 9\n").find("from 10 to 200") != std::string::npos &&
              error_of("[controls]\nsound_latency = 201\n").find("from 10 to 200") != std::string::npos,
          "sound latency's range");
    check(error_of("[display]\nvsync = true\nVSYNC = false\n").find("set twice") != std::string::npos, "duplicate scalar settings rejected");
    {
        // Low latency (Billy Hatcher's): on by default, a switch, and the display is told.
        fit::Settings s;
        std::string e;
        check(s.low_latency && fit::parse_settings("[display]\nlow_latency = false\n", s, e) && !s.low_latency, "low latency: on by default, off when set");
        check(error_of("[display]\nlow_latency = 1\n").find("low_latency is true or false") != std::string::npos, "low latency is a switch");
        check(!fit::picture_of(s).low_latency, "and the display is told");
    }
    {
        // The texture LOD bias (Billy Hatcher's): none by default, in quarters, read back as written.
        fit::Settings s, back;
        std::string e;
        check(fit::Settings{}.lod_bias == 0 && fit::settings_text(fit::Settings{}).find("\ntexture_lod_bias = 0\n") != std::string::npos,
              "no LOD bias by default");
        check(fit::parse_settings("[display]\ntexture_lod_bias = -0.75\n", s, e) && s.lod_bias == -3 &&
                  fit::parse_settings(fit::settings_text(s), back, e) && back.lod_bias == -3 &&
                  fit::settings_text(s).find("\ntexture_lod_bias = -0.75\n") != std::string::npos,
              "texture_lod_bias reads in quarters, and reads back as written");
        check(fit::parse_settings("[display]\ntexture_lod_bias = 2\n", s, e) && s.lod_bias == 8, "a whole number of levels");
        for (const char* bad : {"0.3", "2.25", "-3", "x", "nan", ""})
            check(error_of(std::string("[display]\ntexture_lod_bias = ") + bad + "\n").find("in quarters") != std::string::npos,
                  "a LOD bias out of range or between quarters");
    }
    check(error_of("\xEF\xBB\xBF[display]\ninternal_scale = AUTO\n").empty(), "BOM and case-insensitive auto");
    {
        // A name with a # in it is a comment's start unless the value is in quotes; "" is a quote there.
        fit::Settings s;
        std::string e;
        check(fit::parse_settings("[display]\ngpu = Radeon (#2)\n", s, e) && s.gpu == "Radeon (", "a # outside quotes starts a comment");
        check(fit::parse_settings("[display]\ngpu = \"Radeon (#2)\"   # the second one\nmonitor = \"  LG \"\"27\"\" #1 \"\n", s, e) &&
                  s.gpu == "Radeon (#2)" && s.monitor == "  LG \"27\" #1 ",
              "a quoted value keeps its #, its quotes and its outer spaces");
        check(error_of("[display]\ngpu = \"Radeon #2\n").rfind("line 2: a value that opens with a quote needs its closing quote", 0) == 0,
              "a quote left open");
        check(error_of("[display]\ngpu = \"Radeon\" 2\n").find("unexpected text after the closing quote") != std::string::npos,
              "text after a closing quote");
        // Names from drivers can hold a #, or end in a tab: quoted, so reading doesn't cut or trim them.
        fit::Settings named = d, back;
        named.gpu = "AMD Radeon #2", named.monitor = "Dell\v", named.controller1 = "\tUSB pad\t", named.controller2 = "say \"pad\"";
        check(fit::parse_settings(fit::settings_text(named), back, e) && same(back, named),
              "names with a #, quotes or white space at their ends read back as written");
    }
    {
        // A mistake leaves nothing behind: the lines before and after it read, and it keeps its default.
        std::vector<std::string> errors;
        const fit::Settings kept = fit::parse_settings_keeping_going(
            "[display]\nlook = crt\nvsync = maybe\nanisotropy = 3\n[nonsense]\nvolume = 3\n[controls]\nvolume = 40\n"
            "a = key:Q, pad:Nope\none = key:W\nsecond_player = second controller\ncontroller1 = same\ncontroller2 = same\n", errors);
        check(kept.look == qilin::host::Look::crt && kept.vsync == d.vsync && kept.anisotropy == d.anisotropy && kept.volume == 40 &&
                  kept.controls[fit::kCtlA].size() == d.controls[fit::kCtlA].size() &&
                  kept.controls[fit::kCtlOne].size() == 1 && kept.controls[fit::kCtlOne][0].key == "W" &&
                  kept.controller1 == "same" && kept.controller2.empty(),
              "past its mistakes, every line that reads is kept; the others (and a whole unknown section) are the defaults");
        check(errors.size() == 5 && errors[0].rfind("line 3: vsync is true or false", 0) == 0, "and each mistake is told with its line: five of them");
        check(error_of("[console]\nlanguage = 12\n").rfind("line 2: language is 0 (Japanese)", 0) == 0, "one sentence for one mistake");
    }
    {
        // The file with mistakes: the game starts, the file as it was is kept beside it, and a clean one written.
        std::filesystem::path dir = std::filesystem::temp_directory_path() / u8"wiifit_settings_test_設定_bad";
        dir += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        const std::string broken = "[display]\nlook = crt\nvsync = maybe\n[controls]\nvolume = 40\nplus = key:F1\n";
        { std::ofstream(dir / "wiifit.ini", std::ios::binary) << broken; }
        std::vector<std::string> problems;
        const fit::Settings kept = fit::load_settings(dir, &problems);
        check(kept.look == qilin::host::Look::crt && kept.vsync == d.vsync && kept.volume == 40 &&
                  kept.controls[fit::kCtlPlus].size() == d.controls[fit::kCtlPlus].size(),
              "a file with mistakes doesn't stop the start: its good lines are kept");
        check(!problems.empty() && problems[0].find("2 lines") != std::string::npos && problems[0].find("wiifit.ini.bad") != std::string::npos,
              "and the problems are told: two of them");
        check(std::filesystem::exists(dir / "wiifit.ini.bad") && [&] {
                  std::ifstream in(dir / "wiifit.ini.bad", std::ios::binary);
                  return std::string(std::istreambuf_iterator<char>(in), {}) == broken;
              }(),
              "the file as it was is kept as wiifit.ini.bad");
        std::string e;
        fit::Settings reread;
        check([&] {
                  std::ifstream in(dir / "wiifit.ini", std::ios::binary);
                  return fit::parse_settings(std::string(std::istreambuf_iterator<char>(in), {}), reread, e) && same(reread, kept);
              }(),
              "and wiifit.ini is written back clean");
        // A file the power cut left empty or full of zeros: the last good start's settings are back.
        for (const std::string& lost : {std::string{}, std::string(300, '\0')}) {
            check(same(fit::load_settings(dir), kept) && std::filesystem::exists(dir / "wiifit.ini.last"), "a good start keeps a copy of the settings");
            { std::ofstream(dir / "wiifit.ini", std::ios::binary) << lost; }
            problems.clear();
            check(same(fit::load_settings(dir, &problems), kept) && problems.size() == 1, "a damaged settings file: the last good one is back, and said");
            check(same(fit::load_settings(dir), kept) && std::filesystem::exists(dir / "wiifit.ini.damaged") == !lost.empty(),
                  "in the file too, the damaged one kept unless it was empty");
        }
        // Cut short in the middle of a line: the same, for the lines after it are gone.
        {
            std::ifstream in(dir / "wiifit.ini", std::ios::binary);
            const std::string whole((std::istreambuf_iterator<char>(in)), {});
            in.close();
            { std::ofstream(dir / "wiifit.ini", std::ios::binary | std::ios::trunc) << whole.substr(0, whole.size() / 2 - (whole[whole.size() / 2 - 1] == '\n')); }
            problems.clear();
            check(same(fit::load_settings(dir, &problems), kept) && problems.size() == 1, "a settings file cut short: the last good one is back, and said");
        }
        // A folder nothing can be written in (here: "inside" a file): the defaults, and the game goes on.
        { std::ofstream(dir / "not-a-folder") << "x"; }
        problems.clear();
        const fit::Settings unwritable = fit::load_settings(dir / "not-a-folder", &problems);
        check(same(unwritable, d) && !problems.empty(), "a folder that can't be written: the defaults, without stopping, and said");
        check(!fit::save_settings(dir / "not-a-folder", kept), "and saving there says it failed");
        // An earlier version's settings.ini that can't be read (here: a folder) doesn't stop every start.
        {
            const auto fresh = dir / "legacy";
            std::filesystem::create_directories(fresh / "settings.ini");
            problems.clear();
            const fit::Settings legacy = fit::load_settings(fresh, &problems);
            check(same(legacy, d) && !problems.empty() && std::filesystem::is_directory(fresh / "settings.ini") &&
                      std::filesystem::exists(fresh / "wiifit.ini"),
                  "an unreadable old settings.ini: the defaults, said, and the old one left alone");
        }
        std::filesystem::remove_all(dir);
    }
    check_frontend_keys();
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
