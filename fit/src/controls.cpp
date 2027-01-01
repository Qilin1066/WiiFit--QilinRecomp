#include "controls.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "board.hpp"
#include "game.hpp"
#include "input.hpp"
#include "phone.hpp"
#include "qilin/host/display.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/file.hpp"
#include "qilin/rt/options.hpp"
#include "qilin/rt/system.hpp"
#if defined(QILIN_ANDROID)
#include "android_touch.hpp"
#endif

namespace fit {
namespace host = qilin::host;
namespace rt = qilin::rt;

namespace {

// WPAD's core buttons.
enum : uint16_t {
    kLeft = 0x0001, kRight = 0x0002, kDown = 0x0004, kUp = 0x0008, kPlus = 0x0010,
    kTwo = 0x0100, kOne = 0x0200, kB = 0x0400, kA = 0x0800, kMinus = 0x1000, kHome = 0x8000,
};
constexpr uint64_t bit(Control c) { return uint64_t{1} << c; }  // (more than 32 controls)
static_assert(kControlCount <= 64, "the controls held are a 64-bit mask");
constexpr double kDeg = motion::kPi / 180;
constexpr float kPointerPerRadian = 4.0f;  // a motion controller's turn to the pointer: the screen is half a radian across
constexpr double kTiltFull = 85 * kDeg;   // a tilt control held: nose up nearly upright (Boxing's guard), or a deep lean

// The scene the game is in, for the log and for scene-dependent controls: RPSysSceneMgr's current
// scene's ID (+0x18), the manager's pointer where the build's description says (game.hpp's
// EngineAddresses); -1 where that isn't known, or before it's made.
bool guest_pointer(uint32_t p) { return (p >= 0x80000000u && p < 0x817FFFE0u) || (p >= 0x90000000u && p < 0x93FFFFE0u); }
int scene() {
    const uint32_t at = game().main_program().engine.scene_manager;
    if (!rt::guest_base() || !at) return -1;
    const uint32_t mgr = rt::peek32(at);
    return guest_pointer(mgr) ? static_cast<int>(rt::peek32(mgr + 0x18)) : -1;
}

// A string the game keeps (a scene's folder or title): printable ASCII only, at most 47 characters; empty
// for anything else (Wii Fit's Japanese titles, a bad pointer).
std::string guest_text(uint32_t at) {
    std::string out;
    if (!guest_pointer(at)) return out;
    for (uint32_t i = 0; i < 47; ++i) {
        const auto ch = static_cast<unsigned char>(*rt::guest_ptr(at + i));
        if (ch == 0) return out;
        if (ch < 0x20 || ch > 0x7E) return {};
        out.push_back(static_cast<char>(ch));
    }
    return {};
}

// The scene's row in the game's scene table (game.hpp's EngineAddresses): its folder (the slash taken off)
// and title. False where the table isn't known or has no such scene.
bool scene_row(int id, std::string& folder, std::string& title) {
    const EngineAddresses& e = game().main_program().engine;
    if (!rt::guest_base() || !e.scene_table || !e.scene_row || id < 0) return false;
    for (uint32_t i = 0; i < e.scene_count; ++i) {
        const uint32_t row = e.scene_table + i * e.scene_row;
        if (rt::peek32(row) != static_cast<uint32_t>(id)) continue;
        folder = guest_text(rt::peek32(row + e.scene_folder));
        title = guest_text(rt::peek32(row + e.scene_title));
        if (!folder.empty() && folder.back() == '/') folder.pop_back();
        return !folder.empty();
    }
    return false;
}

// FIT_RAM_DUMP="dir@30,150.5": MEM1 and MEM2 as they are once game time passes each of those seconds,
// to <dir>/ram-<seconds>.mem1 and .mem2 (big-endian, as the guest has them), for finding where the
// game keeps a state (the scene's ID) by comparing two moments. Each written once.
struct RamDumps {
    std::string dir;
    std::vector<double> at;
    size_t next = 0;
    RamDumps() {
        const char* v = std::getenv("FIT_RAM_DUMP");
        if (!v || !*v) return;
        const std::string all = v;
        const size_t sep = all.rfind('@');
        if (sep == std::string::npos || sep == 0) rt::fatal(nullptr, "FIT_RAM_DUMP: expected dir@seconds,seconds...");
        dir = all.substr(0, sep);
        for (size_t i = sep + 1; i < all.size();) {
            const size_t end = std::min(all.find(',', i), all.size());
            char* stop = nullptr;
            const std::string item = all.substr(i, end - i);
            const double t = std::strtod(item.c_str(), &stop);
            if (item.empty() || !stop || *stop || !std::isfinite(t) || t < 0) rt::fatal(nullptr, "FIT_RAM_DUMP: bad time \"%s\"", item.c_str());
            at.push_back(t);
            i = end + 1;
        }
        std::sort(at.begin(), at.end());
        // (A folder not there yet is made: every dump of a run failed into one.)
        std::error_code ec;
        std::filesystem::create_directories(qilin::native_path(dir), ec);
    }
    void poll(double seconds) {
        for (; next < at.size() && seconds >= at[next]; ++next) {
            if (!rt::guest_base()) continue;
            static constexpr struct {
                const char* ext;
                uint32_t base, size;
            } kRegions[] = {{"mem1", 0x80000000u, 0x01800000u}, {"mem2", 0x90000000u, 0x04000000u}};
            char name[64];
            for (const auto& r : kRegions) {
                std::snprintf(name, sizeof name, "ram-%.1f.%s", at[next], r.ext);
                const std::string path = dir + "/" + name;
                FILE* f = rt::open_file(qilin::native_path(path), "wb");
                const bool ok = f && std::fwrite(rt::guest_ptr(r.base), 1, r.size, f) == r.size;
                if (f && std::fclose(f) != 0) rt::log("FIT_RAM_DUMP: can't finish %s", path.c_str());
                rt::log(ok ? "FIT_RAM_DUMP: %s at %.2f s" : "FIT_RAM_DUMP: can't write %s (at %.2f s)", path.c_str(), seconds);
            }
        }
    }
};

}  // namespace

Controls::Controls() {
    // FIT_INPUT="A@12,Start@20.5": each pad button held for a fifth of a second at that many seconds of game time;
    // "B@12+1.5" holds it a second and a half. A Wii Remote control by its settings name ("swing_up@14+0.3",
    // "thrust@20", "sideways@3") is held as if its binding were: a stroke drawn back while held, struck when let go.
    const auto presses = [](const char* variable) {
        static constexpr struct {
            const char* name;
            uint32_t bit;
        } kNames[] = {{"Up", host::kPadUp},     {"Down", host::kPadDown}, {"Left", host::kPadLeft}, {"Right", host::kPadRight},
                      {"A", host::kPadA},       {"B", host::kPadB},       {"X", host::kPadX},       {"Y", host::kPadY},
                      {"Start", host::kPadStart}, {"Back", host::kPadBack}, {"Guide", host::kPadGuide}, {"LB", host::kPadLB},
                      {"RB", host::kPadRB},     {"LT", host::kPadLT},     {"RT", host::kPadRT},     {"L3", host::kPadL3},
                      {"R3", host::kPadR3}};
        std::vector<Press> out;
        const char* text = std::getenv(variable);
        const std::string all = text ? text : "";
        size_t at = 0;
        while (at < all.size()) {
            const size_t end = std::min(all.find(',', at), all.size());
            const std::string item = all.substr(at, end - at);
            const size_t sep = item.find('@');
            if (sep == std::string::npos) rt::fatal(nullptr, "%s: expected name@seconds at \"%s\"", variable, item.c_str());
            const std::string name = item.substr(0, sep);
            const auto timing = rt::parse_press_timing(std::string_view(item).substr(sep + 1));
            if (!timing) rt::fatal(nullptr, "%s: invalid press start or duration in \"%s\"", variable, item.c_str());
            Press p{timing->start, timing->duration, 0, 0};
            for (const auto& n : kNames)
                if (name == n.name) p.button = n.bit;
            for (unsigned c = 0; c < kControlCount; ++c)
                if (name == control_name(static_cast<Control>(c))) p.controls = bit(static_cast<Control>(c));
            if (!p.button && !p.controls) rt::fatal(nullptr, "%s: no pad button or control called \"%s\"", variable, name.c_str());
            out.push_back(p);
            at = end + 1;
        }
        return out;
    };
    // FIT_POINTER="x,y" holds the pointer there (-1 to 1, y up); "x,y;x,y@40" moves it there at 40 s.
    const auto points = [](const char* variable) {
        std::vector<Point> out;
        const char* p = std::getenv(variable);
        if (!p) return out;
        for (const char* at = p; *at;) {
            Point pt{0, 0, 0};
            int used = 0;
            if (std::sscanf(at, "%f,%f%n", &pt.x, &pt.y, &used) != 2) rt::fatal(nullptr, "%s: expected x,y at \"%s\"", variable, at);
            at += used;
            if (*at == '@') {
                if (std::sscanf(at + 1, "%lf%n", &pt.at, &used) != 1) rt::fatal(nullptr, "%s: expected seconds after @", variable);
                at += 1 + used;
                if (*at == '~') pt.glide = true, ++at;
            }
            if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.at) || pt.at < 0.0)
                rt::fatal(nullptr, "%s: coordinates and times must be finite, with nonnegative times", variable);
            if (!out.empty() && pt.at < out.back().at) rt::fatal(nullptr, "%s: times must increase", variable);
            out.push_back(pt);
            if (*at == ';') ++at;
            else if (*at) rt::fatal(nullptr, "%s: unexpected \"%s\"", variable, at);
        }
        return out;
    };
    presses_[0] = presses("FIT_INPUT");
    presses_[1] = presses("FIT_INPUT2");
    scripted_second_ = std::getenv("FIT_INPUT2") != nullptr;  // (the second Wii Remote is there from the start)
    points_[0] = points("FIT_POINTER");
    points_[1] = points("FIT_POINTER2");
    // FIT_STICK="x,y;x,y@40;x,y@41~;x,y@42": player one's left stick (-1 to 1, y up) from each time on,
    // as a pad's stick lies (the simulated board leans with it through the exercise's mapping); "@41~"
    // moves it evenly from there to the next point. Replays reach the mappings with it, which the lean
    // keys (FIT_INPUT's lean_left...) go round.
    stick_ = points("FIT_STICK");
    for (int i = 0; i < 2; ++i)
        if (!points_[i].empty()) players_[static_cast<size_t>(i)].point_x = points_[i][0].x, players_[static_cast<size_t>(i)].point_y = points_[i][0].y;
}

void Controls::look_up(const Settings& s, const host::Display* display) {
    for (unsigned c = 0; c < kControlCount; ++c) {
        bindings_[c].clear();
        for (const Binding& b : s.controls[c]) {
            int key = -1;
            if (b.kind == Binding::kKey && display && (key = display->key_code(b.key.c_str())) < 0) {
                // (A key this keyboard layout or SDL version doesn't name: left out, not a reason to stop.)
                rt::log("%s.ini: %s = key:%s, but there's no key called '%s' here: left out", game().exe,
                        control_name(static_cast<Control>(c)), b.key.c_str(), b.key.c_str());
                continue;
            }
            bindings_[c].push_back({b.kind, b.pad, key});
        }
    }
}

uint64_t Controls::controls_held(const std::vector<Input>* b, uint32_t pad_buttons, const host::Display* display, bool keys) const {
    uint64_t held = 0;
    int key_count = 0;  // (the keyboard looked at once, not once a key: each asks SDL for the window's focus)
    const bool* down = keys && display ? display->keys_down(key_count) : nullptr;
    for (unsigned c = 0; c < kControlCount; ++c)
        for (const Input& in : b[c]) {
            const bool on = in.kind == Binding::kPad     ? (pad_buttons & in.pad) != 0
                            : in.kind == Binding::kMouse ? keys && (pad_buttons & (in.pad ? in.pad : host::kPadClick)) != 0
                                                         : down && in.key >= 0 && in.key < key_count && down[in.key];
            if (on) held |= bit(static_cast<Control>(c));
        }
    return held;
}

void Controls::release_all(host::Display* display) {
    wait_release_ = true, waiting_since_.reset();
    {
        std::lock_guard lock(g_input_lock);
        for (auto& samples : g_real_samples) samples.clear();
        g_board_input.button = false;
        for (RemoteInput& r : g_remote_input) {
            const bool was = r.present;
            const uint32_t seq[2] = {r.strike_seq[0], r.strike_seq[1]};
            const uint32_t recentre = r.recentre_seq;
            const bool nunchuk = r.nunchuk;
            const bool native = r.native, motion_plus = r.motion_plus;
            r = RemoteInput{};
            r.present = was;
            r.nunchuk = nunchuk;
            r.native = native;
            r.motion_plus = motion_plus;
            r.recentre_seq = recentre;
            r.strike_seq[0] = seq[0], r.strike_seq[1] = seq[1];
        }
    }
    for (Player& p : players_) {
        p.wind[0] = p.wind[1] = {};
    }
    for (auto& knock : g_rumble_knock) knock.store(false, std::memory_order_relaxed);
    if (display) display->rumble(false), phone::rumble(false, 0);
}

void Controls::update(const Settings& s, host::Display* display, double seconds) {
    static RamDumps ram_dumps;
    ram_dumps.poll(seconds);
    const unsigned mode = scripted_second_ ? 1 : s.second_player;
    // The window losing the focus reads as every control let go (display.cpp): a stroke drawn back then
    // is dropped, not struck, as when the menu opens (release_all).
    const bool focused = !display || !display->sdl_window() || display->focused();
    const bool focus_lost = focused_ && !focused;
    focused_ = focused;
    if (focus_lost) release_all(display);
    // Which controller (a place in the order they joined, display.hpp) is whose: -1 every one, -2 none.
    int place[4] = {-2, -2, -2, -2};
    if (display) {
        if (mode == 2) display->set_player_controllers({s.controller2, s.controller3, s.controller4, ""});
        else display->set_player_controllers({s.controller1, mode == 1 ? s.controller2 : "", mode == 1 ? s.controller3 : "",
                                              mode == 1 ? s.controller4 : ""});
        display->set_input_thresholds(s.stick_threshold, s.trigger_threshold, s.pointer_deadzone);
        display->set_rumble_strength(s.rumble_strength);
    }
    // (One player whose chosen controller is unplugged: every controller plays, as with none chosen,
    // rather than none at all until that one comes back.)
    if (mode == 0) place[0] = !s.controller1.empty() && display && display->pad_connected(0) ? 0 : -1;
    else if (mode == 1) place[0] = 0, place[1] = 1, place[2] = 2, place[3] = 3;
    else place[1] = 0, place[2] = 1, place[3] = 2;

    // The scene, logged as it changes (where the build's description knows the scene manager).
    // With the game's scene table known, the board's exercise mapping (board_preset_auto) and the Nunchuk
    // follow the scene itself: the files a scene opens missed those that open none as they start (Basic
    // Step, Wii Fit's scenes all loaded at start-up) and those sharing another's folder (Segway Circuit).
    if (const int now_scene = scene(); now_scene != scene_) {
        scene_ = now_scene;
        std::string folder, title;
        if (now_scene >= 0 && scene_row(now_scene, folder, title)) {
            rt::log("scene 0x%X: %s%s%s", static_cast<unsigned>(now_scene), folder.c_str(), title.empty() ? "" : ", ",
                    title.c_str());
            g_scene_known.store(true, std::memory_order_relaxed);
            const int preset = board::scene_preset(folder, title);
            if (preset != -2 && preset != g_stage_preset.load(std::memory_order_relaxed)) {
                g_stage_preset.store(preset, std::memory_order_relaxed);
                g_stage_changes.fetch_add(1, std::memory_order_relaxed);
                rt::log("board: the %s mapping for this scene", preset >= 0 ? board::preset_info(board::Preset(preset)).name
                                                                            : "player's own");
            }
            const bool wants = board::scene_wants_nunchuk(folder, title);
            if (s.nunchuk == 0 && wants != scene_nunchuk_) {
                // (Only what the scene plugged in is taken out again: one the player plugged in stays.)
                if (wants && !players_[0].nunchuk_in) players_[0].nunchuk_in = true, scene_nunchuk_ = true;
                else if (!wants && scene_nunchuk_) players_[0].nunchuk_in = false, scene_nunchuk_ = false;
                rt::log("player 1: the Nunchuk %s for this scene", players_[0].nunchuk_in ? "plugged in" : "unplugged");
            }
            // (Likewise only a turn the scene made is turned back.)
            const bool handlebars = board::scene_holds_sideways(folder, title);
            if (handlebars && !scene_sideways_ && !players_[0].sideways) {
                players_[0].sideways = scene_sideways_ = true;
                rt::log("player 1: the remote held sideways for this scene");
            } else if (!handlebars && scene_sideways_) {
                players_[0].sideways = scene_sideways_ = false;
                rt::log("player 1: the remote held upright again");
            }
        } else if (now_scene >= 0) {
            rt::log("scene %d (0x%X)", now_scene, static_cast<unsigned>(now_scene));
        }
    }
    // The Nunchuk: always, never, or as each player plugs it in (the game's usual: unplugged until the
    // Nunchuk control or a Nunchuk punch plugs it in, as Rhythm Boxing asks; the control unplugs it again).
    if (s.nunchuk != 0)
        for (Player& p : players_) p.nunchuk_in = false;
    else if (const int asked = g_nunchuk_request.exchange(-1); asked >= 0)
        players_[0].nunchuk_in = asked != 0;
    const uint32_t all = display ? display->buttons() : 0;
    const uint32_t mouse = all & (host::kPadClick | host::kPadMouseRight | host::kPadMouseMiddle);
    float mx = 0, my = 0;
    const bool mouse_moved = display && display->mouse_moved(mx, my);
    const float wheel = display ? display->take_wheel() : 0;

    // A real Balance Board, once its calibration is read, takes the simulated one's place (board.hpp). One
    // whose reports stopped coming (its link stalled: the device stays open) is gone after half a second,
    // so the game says to reconnect it, rather than reading a player frozen in place.
    host::BalanceBoardState rb = display ? display->balance_board() : host::BalanceBoardState{};
    bool board_stalled = false;
    if (rb.present) {
        if (rb.reports != board_reports_ || board_reports_at_ < 0) board_reports_ = rb.reports, board_reports_at_ = seconds;
        else if (seconds - board_reports_at_ > 0.5) rb.present = false, board_stalled = true;
    } else {
        board_reports_at_ = -1;
    }
    // The simulated Balance Board leans with player one's left stick (so it isn't the cross pad then);
    // not while a real board plays, whose player's stick and keys are their own again (nor while a real
    // one has stalled: the simulated one taking its place mid-exercise jumped the weight).
    const bool board = s.board == 1 && !rb.present && !board_stalled;
    BoardInput board_out;
    // The board's exercise mapping (board.hpp's Preset): the settings', or the one its control moved on to
    // since they were last changed (the menu keeps that one in the settings at its next tick).
    // With board_preset_auto, the mapping of the exercise the game loads, in its place (F6 moves on
    // from it until the next exercise is loaded).
    if (s.board_preset != preset_setting_) preset_setting_ = s.board_preset, preset_cycled_ = -1;
    if (const unsigned changes = g_stage_changes.load(std::memory_order_relaxed); changes != stage_changes_)
        stage_changes_ = changes, preset_cycled_ = -1;
    const int stage = s.board_preset_auto ? g_stage_preset.load(std::memory_order_relaxed) : -1;
    board::Preset preset = board::Preset(preset_cycled_ >= 0 ? unsigned(preset_cycled_)
                                         : stage >= 0        ? unsigned(stage)
                                                             : std::min(s.board_preset, unsigned(board::Preset::count) - 1));
    // The merged read discards every controller's queue, including
    // samples generated while the menu held the game paused.
    if (wait_release_ && display) display->take_motion(-1);

    std::array<RemoteInput, kRemotes> out;
    std::array<std::vector<RealSample>, kRemotes> real_out;
    std::array<bool, kRemotes> discard_real{};
    bool analog_held = false;
    // The press thresholds (analog.hpp's axis_pressed) in the units PadState carries: a stick's axes have
    // the pointer dead zone taken out first, the triggers are raw.
    const float stick_zone = static_cast<float>(std::min(s.pointer_deadzone, 95u)) / 100.0f;
    const float stick_press = static_cast<float>(std::clamp(s.stick_threshold, 5u, 95u)) / 100.0f;
    const float stick_held = std::max(0.0f, (stick_press - stick_zone) / (1.0f - stick_zone));
    const float trigger_held = static_cast<float>(std::clamp(s.trigger_threshold, 5u, 95u)) / 100.0f;
    uint64_t any_held = 0;
    for (size_t i = 0; i < kRemotes; ++i) {
        Player& pl = players_[i];
        RemoteInput& r = out[i];
        const int at = place[i];
        bool nunchuk = s.nunchuk == 1 || (s.nunchuk == 0 && pl.nunchuk_in);
        const bool keyboard = i == 0;  // the keyboard and mouse are player one's
        host::PadState ps = display && at != -2 ? display->pad_state(at) : host::PadState{};
        if (i == 0 && !stick_.empty()) {  // FIT_STICK: the scripted stick in the pad's place
            float sx = 0, sy = 0;
            for (size_t k = 0; k < stick_.size() && seconds >= stick_[k].at; ++k) {
                sx = stick_[k].x, sy = stick_[k].y;
                if (stick_[k].glide && k + 1 < stick_.size() && seconds < stick_[k + 1].at) {
                    const double span = stick_[k + 1].at - stick_[k].at;
                    const float t = span > 0 ? static_cast<float>((seconds - stick_[k].at) / span) : 1.0f;
                    sx += (stick_[k + 1].x - sx) * t, sy += (stick_[k + 1].y - sy) * t;
                }
            }
            ps.left_x = std::clamp(sx, -1.0f, 1.0f), ps.left_y = std::clamp(sy, -1.0f, 1.0f);
            ps.left_raw = false;
        }
        host::WiiRemoteState wii = display && at != -2 ? display->wii_remote(at) : host::WiiRemoteState{};
        const host::WiiRemoteState real = wii;  // (what's plugged in: the game's remote has its Nunchuk and MotionPlus)
        // Every controller together: a real remote lying idle doesn't take the others' pointer, stick and motion.
        if (at == -1 && wii.present && !display->wii_remote_leads()) wii = {};
        r.present = i == 0 || (i == 1 && scripted_second_) || (display && at >= 0 && display->pad_connected(at));
        const uint32_t controller_instance = display && at >= 0 ? display->player_controller_instance(at) : 0;
        const bool controller_changed = pl.controller_instance != controller_instance;
        pl.controller_instance = controller_instance;
        if (!r.present || focus_lost || controller_changed) pl.wind[0] = pl.wind[1] = {};
        if (!r.present) {  // (a controller gone: what it held is let go of, and a stroke it drew back dropped)
            pl.held_before = 0;
            continue;
        }
        r.native = real.present;
        r.battery = real.present ? real.battery : -1;
        r.native_idle = real.present && !wii.present;
        r.motion_plus = real.motion_plus;
        r.nunchuk = real.present ? real.nunchuk : nunchuk;
        uint32_t pad = wii.present && at >= 0 ? 0 : ps.buttons;  // (-1: the others' buttons as well as the remote's)
        // (The left stick is the Nunchuk's; with none, held sideways, it turns and tilts the remote.)
        const bool stick_holds = !nunchuk && pl.sideways;
        if (nunchuk || stick_holds || (board && i == 0)) pad &= ~ps.stick_buttons;
        uint64_t scripted = 0;
        if (i < 2)
            for (const Press& p : presses_[i])
                if (seconds >= p.at && seconds < p.at + p.length) pad |= p.button, scripted |= p.controls;
#if defined(QILIN_ANDROID)
        // The touch controls (android_touch.hpp): player one's, as the keyboard's keys. A touch on
        // the picture is the mouse (SDL's), aiming, and clicking unless the overlay's Tap says aim only.
        TouchHeld touch = keyboard ? android_touch::held(r.nunchuk) : TouchHeld{};
        if (keyboard) pad |= android_touch::tap_clicks() ? mouse : mouse & ~host::kPadClick;
        uint64_t held = controls_held(bindings_, pad, display, keyboard) | scripted | touch.controls;
#else
        if (keyboard) pad |= mouse;
        uint64_t held = controls_held(bindings_, pad, display, keyboard) | scripted;
#endif
        // What is held by anything but LT and RT, whose own press bit comes once they pass the
        // trigger threshold: a control bound to a trigger reads as far as it is pressed (level).
        constexpr uint32_t kTriggers = host::kPadLT | host::kPadRT;
        uint64_t held_not_triggers = held;
        if (pad & kTriggers) {
            held_not_triggers = controls_held(bindings_, pad & ~kTriggers, display, keyboard) | scripted;
#if defined(QILIN_ANDROID)
            held_not_triggers |= touch.controls;
#endif
        }
        any_held |= held;
        any_held |= wii.buttons;
        if (wait_release_) {
            // Held means past the player's own press thresholds, as for the D-pad and LT/RT: a resting
            // trigger or a stick drifting under them never reads as pressed, so it can't keep the gate shut.
            const auto moved = [&](float x, float y) { return std::max(std::fabs(x), std::fabs(y)) > stick_held; };
            analog_held |= moved(ps.left_x, ps.left_y) || moved(ps.right_x, ps.right_y) || moved(wii.stick_x, wii.stick_y) ||
                           ps.left_trigger > trigger_held || ps.right_trigger > trigger_held;
#if defined(QILIN_ANDROID)
            analog_held |= moved(touch.stick_x, touch.stick_y);
            touch = {};
#endif
            held = 0;
            ps = {};
            wii = {};
        }
        const uint64_t pressed = held & ~pl.held_before;  // (pressed since the last update)
        // Plugged in or out by its control, and in by a punch with it (as the game's usual only; a real
        // remote's own Nunchuk is what's plugged in there).
        if (s.nunchuk == 0 && !real.present) {
            if (pressed & bit(kCtlNunchukPlug)) pl.nunchuk_in = !pl.nunchuk_in;
            // (A punch plugs it in, but not player one's on the simulated board, whose stick click while
            // leaning hard plugged it in and took the stick over.)
            else if ((pressed & bit(kCtlNunchukThrust)) && !(board && i == 0)) pl.nunchuk_in = true;
            if (pl.nunchuk_in != nunchuk) rt::log("player %zu: the Nunchuk %s", i + 1, pl.nunchuk_in ? "plugged in" : "unplugged");
            nunchuk = pl.nunchuk_in;
            r.nunchuk = nunchuk;
        }

        // The buttons: the cross pad as the player sees it.
        const auto on = [&](Control c) { return (held & bit(c)) != 0; };
        if (pressed & bit(kCtlSideways)) pl.sideways = !pl.sideways;
        r.sideways = pl.sideways;
        uint16_t b = 0;
        if (pl.sideways) {  // turned a quarter: the player's up is the remote's right
            if (on(kCtlUp)) b |= kRight;
            if (on(kCtlDown)) b |= kLeft;
            if (on(kCtlLeft)) b |= kUp;
            if (on(kCtlRight)) b |= kDown;
        } else {
            if (on(kCtlUp)) b |= kUp;
            if (on(kCtlDown)) b |= kDown;
            if (on(kCtlLeft)) b |= kLeft;
            if (on(kCtlRight)) b |= kRight;
        }
        if (on(kCtlA)) b |= kA;
        if (on(kCtlB)) b |= kB;
        if (on(kCtlOne)) b |= kOne;
        if (on(kCtlTwo)) b |= kTwo;
        if (on(kCtlPlus)) b |= kPlus;
        if (on(kCtlMinus)) b |= kMinus;
        if (on(kCtlHome)) b |= kHome;
        r.buttons = b;
        r.c = on(kCtlC), r.z = on(kCtlZ);
        if (wii.present) {
            const uint16_t buttons = wait_release_ ? 0 : wii.buttons;
            r.buttons |= buttons & ~0x6000u;
            r.c |= (buttons & 0x4000) != 0;
            r.z |= (buttons & 0x2000) != 0;
            for (size_t dot = 0; dot < r.dots.size(); ++dot)
                r.dots[dot] = {wii.dots[dot].x, wii.dots[dot].y, uint8_t(wii.dots[dot].size)};
            r.nunchuk_force = {wii.nunchuk_accel[0] / motion::kGravity, -wii.nunchuk_accel[2] / motion::kGravity,
                               wii.nunchuk_accel[1] / motion::kGravity};
        }
        // The Nunchuk's stick: the left stick, or its keys.
        float sx = nunchuk ? ps.left_x : 0, sy = nunchuk ? ps.left_y : 0;
        if (wii.present) sx = wii.stick_x, sy = wii.stick_y;
        if (on(kCtlStickLeft)) sx = -1;
        if (on(kCtlStickRight)) sx = 1;
        if (on(kCtlStickUp)) sy = 1;
        if (on(kCtlStickDown)) sy = -1;
#if defined(QILIN_ANDROID)
        if (std::fabs(touch.stick_x) > std::fabs(sx)) sx = touch.stick_x;
        if (std::fabs(touch.stick_y) > std::fabs(sy)) sy = touch.stick_y;
#endif
        const float len = std::sqrt(sx * sx + sy * sy);
        if (len > 1) sx /= len, sy /= len;
        r.stick_x = sx, r.stick_y = sy;

        // A motion controller: its sensors are the remote's (turned into the remote's axes as it's held:
        // pointing ahead, or sideways), and its turning points.
        const bool read_motion = (s.motion_controls || wii.present) && ps.motion && display && at != -2 && focused;
        uint32_t motion_instance = 0;
        const auto readings = read_motion ? display->take_motion(at, &motion_instance) : std::vector<host::MotionReading>{};
        if (pl.motion_instance != motion_instance) {
            pl.motion_instance = motion_instance;
            pl.real_ns = 0;
            pl.real_due = 0;
            pl.real_force = {0, 0, 1};
            pl.real_rate = {};
            pl.real_roll = 0;
        }
        pl.real = motion_instance != 0;
        if (pl.real) {
            for (const host::MotionReading& m : readings) {
                const motion::Vec3 a{m.accel[0], m.accel[1], m.accel[2]}, g{m.gyro[0], m.gyro[1], m.gyro[2]};
                const auto remote = [&](motion::Vec3 v) {
                    return pl.sideways && !wii.present ? motion::Vec3{-v.z, -v.x, v.y} : motion::Vec3{v.x, -v.z, v.y};
                };
                constexpr uint64_t kMaxMotionGapNs = 100'000'000;
                const bool restart_motion = !pl.real_ns || m.ns < pl.real_ns || m.ns - pl.real_ns > kMaxMotionGapNs;
                // The first reading after a gap gives a new pose. Its rate
                // says nothing about the time when no readings arrived.
                const double step = restart_motion ? 0.0 : std::min((m.ns - pl.real_ns) * 1e-9, 0.05);
                pl.real_ns = m.ns;
                if (restart_motion) {
                    pl.real_due = 0;
                    real_out[i].clear();
                    discard_real[i] = true;
                }
                pl.real_force = remote(a) * (1 / motion::kGravity);
                pl.real_rate = remote(g);
                if (restart_motion) real_out[i].push_back({pl.real_force, pl.real_rate});
                pl.real_due += step;
                while (pl.real_due >= 1 / motion::kSampleHz) {
                    pl.real_due -= 1 / motion::kSampleHz;
                    real_out[i].push_back({pl.real_force, pl.real_rate});
                }
                // The pointer follows its turns: nose up, nose right.
                pl.point_x = std::clamp(pl.point_x + static_cast<float>(-pl.real_rate.z * step) * kPointerPerRadian, -1.5f, 1.5f);
                pl.point_y = std::clamp(pl.point_y + static_cast<float>(pl.real_rate.x * step) * kPointerPerRadian, -1.5f, 1.5f);
            }
            // Its tilt, from gravity while it's fairly still: the twist.
            const motion::Vec3 f = pl.real_force;
            const double n = f.length();
            if (n > 0.7 && n < 1.3) {
                const float roll = static_cast<float>(pl.sideways ? std::atan2(f.y, f.z) : std::atan2(-f.x, f.z));
                const double full_turn = 2 * motion::kPi;
                const double delta = std::remainder(roll - pl.real_roll, full_turn);
                pl.real_roll = static_cast<float>(std::remainder(pl.real_roll + delta * 0.3, full_turn));
            }
        }
        r.real = pl.real;
        r.motion_instance = motion_instance;

        // The mouse aims directly. The right stick turns the virtual remote at up to 180 degrees/s.
        // (Not while the mouse leans the board: the pointer stays where it was.)
        if (keyboard && !wait_release_ && mouse_moved) pl.mouse_x = mx, pl.mouse_y = my;
        const bool mouse_leans = keyboard && board && on(kCtlBoardMouse);
        if (mouse_leans && (pressed & bit(kCtlBoardMouse))) pl.lean_x0 = pl.mouse_x, pl.lean_y0 = pl.mouse_y;
        if (keyboard && !wait_release_ && mouse_moved && !mouse_leans) pl.point_x = mx, pl.point_y = my;
        if (i < 2)
            for (const Point& p : points_[i])
                if (seconds >= p.at && seconds < p.at + 0.2) pl.point_x = p.x, pl.point_y = p.y;
        if (!pl.real && !wait_release_) r.turn = {ps.right_y * motion::kPi, 0, -ps.right_x * motion::kPi};
        if (pressed & bit(kCtlMute)) g_mute_request.store(true, std::memory_order_relaxed);
        if (pressed & bit(kCtlRecentre)) {
            pl.point_x = pl.point_y = 0;
            pl.wheel_twist = 0;
            ++pl.recentre_seq;
        }
        r.recentre_seq = pl.recentre_seq;
        // A real remote points where its own camera sees the sensor bar: its pointer is KPAD's from those
        // dots (the cursor the game draws there is placed by it: hud.hpp's set_aim, and a motion controller's
        // turns go on from it where the bar is lost). It was the gyroscope's sum, which drifts and starts
        // wherever the remote did, so a widened scene's cursor sat away from the game's own pointer.
        bool real_aim = false;
        if (wii.present && !wait_release_) {
            double kx = 0, ky = 0;
            const motion::Vec3 up = pl.real ? pl.real_force : motion::Vec3{0, 0, 1};  // (as KPAD, by the accelerometer)
            if (motion::dots_pointer(r.dots, kpad_sensor_height(unsigned(i)), kx, ky, up, &pl.lights) && std::isfinite(kx) && std::isfinite(ky)) {
                pl.point_x = std::clamp(static_cast<float>(kx), -1.5f, 1.5f);
                pl.point_y = std::clamp(static_cast<float>(-ky), -1.5f, 1.5f);  // (KPAD's y is down)
                real_aim = true;
            }
        } else {
            pl.lights = {};
        }
        r.point_x = pl.point_x, r.point_y = pl.point_y;
        // A remote held sideways points away from the sensor bar: no IR marks.
        r.pointer_on = !pl.sideways && (!display || !display->sdl_window() || display->focused()) &&
                       std::fabs(pl.point_x) <= 1.1f && std::fabs(pl.point_y) <= 1.1f;
        if (wii.present) r.pointer_on = real_aim && focused;

        // The twist: a motion controller's own tilt, or the triggers (as far as pressed), the keys, the wheel.
        // (A wheel's notch is 5 degrees: Pose Mii turns the Mii four times the remote's twist, and wants it within 20.)
        if (keyboard && !wait_release_) pl.wheel_twist = std::clamp(pl.wheel_twist + wheel * 5.0f * static_cast<float>(kDeg), -1.6f, 1.6f);
        float twist = pl.wheel_twist;
        const auto analog = [&](Control c, float value) {
            for (const Input& in : bindings_[c])
                if (in.kind == Binding::kPad && (in.pad == host::kPadLT || in.pad == host::kPadRT)) {
                    // (A dead zone at rest: a trigger resting at a tenth, a worn pad's or an adapter's, took
                    // a tenth of the weight off the board, and its jitter moved it past the Body Test's 0.3 kg.)
                    const float t = in.pad == host::kPadLT ? ps.left_trigger : ps.right_trigger;
                    return std::clamp((t - 0.06f) / 0.94f, 0.0f, 1.0f);
                }
            return value;
        };
        // As far as pressed: all the way when a key or a button holds it, else its trigger's travel
        // (the trigger's own press bit, past the threshold, mustn't jump it to all the way).
        const auto level = [&](Control c) {
            if (wait_release_) return 0.0f;
            if (held_not_triggers & bit(c)) return 1.0f;
            return analog(c, on(c) ? 1.0f : 0.0f);
        };
        const float left = level(kCtlTwistLeft), right = level(kCtlTwistRight);
        twist += (right - left) * static_cast<float>(75 * kDeg);
        // (As handlebars, for the scene, the stick also leans the board: a gentler turn, 30 degrees at full,
        // as Segway Circuit's "a slight tilt" asks; its forward leans the board alone, the remote stays level.)
        const bool handlebars = i == 0 && scene_sideways_ && board;
        if (stick_holds) twist += ps.left_x * static_cast<float>((handlebars ? 30 : 75) * kDeg);
        r.twist = pl.real ? pl.real_roll : twist;
        // The tilt: its keys (all the way, about upright), or the left stick held sideways (Charge!: forward to go).
        float tilt = 0;
        if (on(kCtlTiltBack)) tilt += static_cast<float>(kTiltFull);
        if (on(kCtlTiltForward)) tilt -= static_cast<float>(kTiltFull);
        if (stick_holds && !handlebars) tilt -= ps.left_y * static_cast<float>(kTiltFull);
        r.tilt = pl.real ? 0.0f : std::clamp(tilt, static_cast<float>(-kTiltFull), static_cast<float>(kTiltFull));
        // Running in place (the remote in a pocket, Jogging): steps a second, at the pace set, a trigger
        // down to half of it as it's pressed less.
        // The board's exercise mapping moved on to the next (player one's control), from its start.
        if (i == 0 && (pressed & bit(kCtlBoardPreset))) {
            preset = board::Preset((unsigned(preset) + 1) % unsigned(board::Preset::count));
            preset_cycled_ = int(preset);
            // (Kept in the settings only where it stands for them: over an exercise's own mapping it holds
            // until the next exercise, and saved it would have been taken back at once.)
            if (stage < 0) g_board_preset_request.store(int(preset));
            pl.lean_filter.reset();
            rt::log("board: the %s mapping (%s)", board::preset_info(preset).name, board::preset_info(preset).label);
        }
        const board::PresetInfo& mapping = board::preset_info(preset);
        // The stick that leans the simulated board, player one's: with one round dead zone where the host gives
        // the stick as it lies (pad.hpp), and the touch Lean pad where it's further out.
        float lean_sx = 0, lean_sy = 0;
        if (i == 0 && board) {
            lean_sx = ps.left_x, lean_sy = ps.left_y;
            if (ps.left_raw && !wait_release_) {
                lean_sx = ps.left_raw_x, lean_sy = ps.left_raw_y;
                board::radial_dead_zone(lean_sx, lean_sy, stick_zone);
            }
#if defined(QILIN_ANDROID)
            if (touch.lean_x * touch.lean_x + touch.lean_y * touch.lean_y > lean_sx * lean_sx + lean_sy * lean_sy)
                lean_sx = touch.lean_x, lean_sy = touch.lean_y;
#endif
        }
        float jog = level(kCtlJog);
        // (The run mapping: the stick forward runs, from a tenth of the way, faster as it's pushed further.)
        if (i == 0 && board && mapping.stick_runs) jog = std::max(jog, std::clamp((lean_sy - 0.1f) / 0.9f, 0.0f, 1.0f));
        if (jog > 0) r.jog = static_cast<float>(std::clamp(s.jog_pace, 100u, 220u)) / 60.0f * (0.5f + 0.5f * jog);

        // The simulated board, player one's: the centre of balance from the left stick and the lean keys,
        // the weight the settings' less what stepping off takes (the left trigger: as far as pressed) and
        // more for pushing down (the right: up to half as much again, as landing from a jump).
        if (i == 0 && board) {
            const double dt = pl.board_seconds >= 0 ? std::clamp(seconds - pl.board_seconds, 0.0, 0.1) : 0.0;
            // The stick, as the exercise mapping has it: feet off (steps), marching (walk), running (run, above),
            // or a lean. The stick's round gate reaches only 0.71 each way on a diagonal: squared up, all the
            // way into a corner is all the weight on that corner, as with two lean keys.
            float bx = lean_sx, by = lean_sy;
            float stick_left_off = 0, stick_right_off = 0, stick_march = 0;
            if (mapping.stick_steps) {
                board::stick_feet(bx, by, stick_left_off, stick_right_off);
            } else {
                if (mapping.stick_marches) stick_march = std::clamp((by - 0.15f) / 0.85f, 0.0f, 1.0f), by = 0;
                if (mapping.stick_runs) bx = by = 0;
                // (Not for the hips' circle: squared up, the stick's circle would be a square.)
                if (preset != board::Preset::hula) board::square_lean(bx, by);
                board::shape_lean(preset, bx, by);
            }
            pl.lean_filter.step(mapping, bx, by, dt);
            // (The keys all the way, or gently while the gentle control is held: a small lean held still,
            // as yoga's and the balance games' want, which keys alone couldn't give. Both keys of a way
            // held cancel, as a stick can't be pushed both ways: the later one leaned all the way before.)
            const float key_lean = on(kCtlLeanGentle) ? 0.35f : 1.0f;
            if (on(kCtlLeanLeft) || on(kCtlLeanRight)) bx = key_lean * (float(on(kCtlLeanRight)) - float(on(kCtlLeanLeft)));
            if (on(kCtlLeanForward) || on(kCtlLeanBack)) by = key_lean * (float(on(kCtlLeanForward)) - float(on(kCtlLeanBack)));
            // The mouse, held: half the picture from where it was pressed is all the way (the
            // mouse's place is -1 to 1 across the picture: twice that was a quarter of it).
            if (mouse_leans) bx = pl.mouse_x - pl.lean_x0, by = pl.mouse_y - pl.lean_y0;
            // The hips circled, while held (Hula Hoop): round once in 0.7 s, a trigger slower as it's pressed less.
            {
                const float cw = level(kCtlHipsClockwise), acw = level(kCtlHipsAnticlockwise);
                if (cw > 0 || acw > 0) {
                    // (Each circle starts where the lean is, else at the front: it started at the front
                    // every press, a step from wherever the player stood.)
                    if (!pl.hips_circling)
                        pl.hip_turns = bx != 0 || by != 0 ? std::atan2(double(bx), double(by)) / (2 * 3.14159265358979323846) : 0.0;
                    pl.hips_circling = true;
                    pl.hip_turns += (cw - acw) * dt / 0.7;
                    double hx = 0, hy = 0;
                    board::hip_circle(pl.hip_turns, hx, hy);
                    const float reach = std::max(cw, acw);
                    bx += static_cast<float>(hx) * reach, by += static_cast<float>(hy) * reach;
                } else {
                    pl.hips_circling = false;
                }
                // Marching in place, while held: the feet lifted in turn at half the running pace (a step
                // each), the weight all on the foot still down, as a lifted foot leaves it.
                if (const float march = wait_release_ ? 0.0f : std::max(level(kCtlMarch), stick_march); march > 0) {
                    pl.march_phase += double(std::clamp(s.jog_pace, 100u, 220u)) / 120.0 * dt * (0.5 + 0.5 * march);
                    const double lift = std::sin(3.14159265358979323846 * pl.march_phase);  // + the left foot up, - the right
                    bx += static_cast<float>(board::kFootX * lift * march);
                } else {
                    pl.march_phase = 0;
                }
                pl.board_seconds = seconds;
            }
            // A motion controller held flat: its tilt (gravity, read while it's fairly still), 20 degrees
            // all the way. Right side down leans right, the far edge down leans forward.
            if (s.board_motion && ps.motion && display && at != -2 && (!display->sdl_window() || display->focused())) {
                uint32_t board_motion_instance = motion_instance;
                const auto board_readings = pl.real ? std::vector<host::MotionReading>{}
                                                    : display->take_motion(at, &board_motion_instance);
                if (pl.board_motion_instance != board_motion_instance) {
                    pl.board_motion_instance = board_motion_instance;
                    pl.pad_gravity = {};
                }
                const auto& samples = pl.real ? readings : board_readings;
                // (Smoothed over the readings, about 30 ms: each raw one's noise was the centre of balance's
                // jitter, which the steadiness tests count.)
                for (const auto& m : samples) {
                    const motion::Vec3 g = motion::Vec3{m.accel[0], m.accel[1], m.accel[2]} * (1 / motion::kGravity);
                    pl.pad_gravity = pl.pad_gravity + (g - pl.pad_gravity) * 0.15;
                }
                const motion::Vec3 g = pl.pad_gravity;
                const double n = g.length();
                constexpr double kFull = 0.34202014332566873;  // sin 20 degrees
                if (n > 0.7 && n < 1.3 && g.y > 0.5) {
                    bx += static_cast<float>(-g.x / n / kFull);
                    by += static_cast<float>(g.z / n / kFull);
                }
            } else {
                pl.board_motion_instance = 0;
                pl.pad_gravity = {};
            }
            board_out.present = true;
            board_out.x = std::clamp(bx, -1.0f, 1.0f), board_out.y = std::clamp(by, -1.0f, 1.0f);
            // While the controls wait to be let go (the menu closed, the focus back), the player stays
            // where they stood: one stepped off isn't put back on the board for that moment.
            if (!wait_release_) {
                pl.board_off = level(kCtlStepOff), pl.board_push = level(kCtlPushDown);
                pl.foot_off[0] = std::max(level(kCtlLeftFootOff), stick_left_off);
                pl.foot_off[1] = std::max(level(kCtlRightFootOff), stick_right_off);
                // A jump, from its press: a dip down (0.1 s), off the board (0.3 s), then the landing's
                // push, fading over 0.25 s (it took LT then RT, timed by hand).
                if (pressed & bit(kCtlJump)) pl.jump_at = seconds;
                if (pl.jump_at >= 0) {
                    const double t = seconds - pl.jump_at;
                    float off = 0, push = 0;
                    if (t < 0.1) push = 0.4f;
                    else if (t < 0.4) off = 1.0f;
                    else if (t < 0.65) push = static_cast<float>(1.0 - (t - 0.4) / 0.25);
                    else pl.jump_at = -1;
                    pl.board_off = std::max(pl.board_off, off), pl.board_push = std::max(pl.board_push, push);
                }
                // A flap of the arms, from its let-go (Bird's-Eye Bull's-Eye reads it from the board alone):
                // the arms swung down lift the body a moment (0.12 s lighter), then their stop presses it
                // down (heavier, fading over 0.25 s).
                if (!on(kCtlFlap) && (pl.held_before & bit(kCtlFlap))) pl.flap_at = seconds;
                if (pl.flap_at >= 0) {
                    const double t = seconds - pl.flap_at;
                    float off = 0, push = 0;
                    if (t < 0.12) off = 0.3f;
                    else if (t < 0.37) push = static_cast<float>(0.6 * (1.0 - (t - 0.12) / 0.25));
                    else pl.flap_at = -1;
                    pl.board_off = std::max(pl.board_off, off), pl.board_push = std::max(pl.board_push, push);
                }
            }
            // A foot stepped down onto the floor: the floor takes its share, and the centre goes over to
            // the foot still on the board (Step Basics' steps up and down, one at a time).
            double foot_x = 0;
            const double share = board::feet_share(pl.foot_off[0], pl.foot_off[1], foot_x);
            board_out.x = std::clamp(board_out.x + static_cast<float>(foot_x), -1.0f, 1.0f);
            board_out.weight = board::simulated_weight(s.board_weight, 1 - (1 - pl.board_off) * share, pl.board_push);
            board_out.button = on(kCtlBoardButton);
        }

        // The strokes: swings and thrusts drawn back while held, struck when let go; a flick and a shake at once.
        const motion::GestureCommand kinds[] = {
            {motion::Gesture::swing, -1, 0, 1}, {motion::Gesture::swing, 1, 0, 1}, {motion::Gesture::swing, 0, 1, 1},
            {motion::Gesture::swing, 0, -1, 1}, {motion::Gesture::thrust, 0, 0, 1}, {motion::Gesture::thrust, 0, 0, 1}};
        const Control drawn[] = {kCtlSwingLeft, kCtlSwingRight, kCtlSwingUp, kCtlSwingDown, kCtlThrust, kCtlNunchukThrust};
        motion::GestureCommand wind[2] = {};
        for (size_t k = 0; k < 6; ++k) {
            const size_t hand = drawn[k] == kCtlNunchukThrust ? 1 : 0;
            if (on(drawn[k]) && wind[hand].kind == motion::Gesture::none) wind[hand] = kinds[k];
        }
        // A flap: both hands raised while held and swung down together when let go, the remote and the
        // Nunchuk alike. (The board feels it: board_flap, above.) It goes over the others' draw-backs.
        if (on(kCtlFlap)) wind[0] = wind[1] = {motion::Gesture::swing, 0, -1, 1};
        if (pressed & bit(kCtlFlick)) ++pl.strike_seq[0], pl.strike[0] = {motion::Gesture::flick, 0, 0, 1};
        if (pressed & bit(kCtlShake)) ++pl.strike_seq[0], pl.strike[0] = {motion::Gesture::shake, 0, 0, 1};
        for (size_t hand = 0; hand < 2; ++hand) {
            const motion::GestureCommand& was = pl.wind[hand];
            const bool same = was.kind == wind[hand].kind && was.dir_x == wind[hand].dir_x && was.dir_y == wind[hand].dir_y;
            if (was.kind != motion::Gesture::none && !same) ++pl.strike_seq[hand], pl.strike[hand] = was;  // let go: it strikes
            pl.wind[hand] = wind[hand];
            r.wind[hand] = wind[hand];
            r.strike[hand] = pl.strike[hand];
            r.strike_seq[hand] = pl.strike_seq[hand];
        }
        pl.held_before = held;
    }
    // The real board (read above), in the simulated one's place.
    if (display) {
        if (rb.present) {
            board_out.present = board_out.real = board_out.real_memory = true;
            std::copy(rb.memory.begin(), rb.memory.end(), board_out.memory.begin());
            board_out.reading = {rb.press, rb.temperature, rb.battery};
            any_held |= static_cast<uint64_t>(rb.button);
            board_out.button = rb.button && !wait_release_;
        }
    }
    if (wait_release_) {
        // What was held as the menu closed (or as the focus came back) must be let go first. But a worn stick or
        // trigger never rests, and a key or button may hang: after 1.5 s of wall time (the game's own may stand
        // still) what is held counts as it is, where every control was kept from the game for good.
        using clock = std::chrono::steady_clock;
        if (!focused) {
            waiting_since_.reset();
        } else if (!any_held && !analog_held) {
            wait_release_ = false;
        } else if (const clock::time_point now = clock::now(); !waiting_since_) {
            waiting_since_ = now;
        } else if (now - *waiting_since_ >= std::chrono::milliseconds(1500)) {
            wait_release_ = false;
            rt::log("controls: something is still held after the menu: the game reads it as it is");
        }
    }
    {
        std::lock_guard lock(g_input_lock);
        g_board_input = board_out;
        publish_real_motion(out, real_out, discard_real);
    }
    if (display) {
        if (place[0] == -1) {
            const bool on = rumble_wanted(0) && s.rumble;
            display->rumble(on);
            // (The phone's own motor, if chosen, while no controller is connected.)
            phone::rumble(on && s.phone_rumble && focused && display->controllers().empty(), s.rumble_strength);
        } else {
            phone::rumble(false, 0);  // (a controller has player one's remote now)
            for (size_t i = 0; i < kRemotes; ++i)
                if (place[i] >= 0) display->rumble_pad(place[i], rumble_wanted(i) && s.rumble);
        }
    }
}

}  // namespace fit
