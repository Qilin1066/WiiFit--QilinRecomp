// The recompiled game: wiifit or wiifitplus, one program per
// game, each this file and the shared runtime with its own lifted code and its
// game's description (game.hpp).
//
//   <exe> [--headless | --offscreen] <folder with the extracted disc: sys/main.dol, sys/boot.bin, files/>
//
// The guest runs on threads of its own (threads.cpp); this thread owns the
// window and the GPU: it handles the window's events, draws the frames the
// guest records (renderer.cpp) and shows the frame buffer VI names.
// --headless runs without a window, GPU or sound; --offscreen draws without a
// window (with FIT_DUMP=<folder>, every 60th frame shown is saved there as
// PPM; FIT_DUMP_EVERY=n changes the 60).
// <exe>.ini in the game's data folder (qilin/<exe>) holds the settings (settings.hpp),
// which the settings menu (F1 or Esc, menu.hpp) changes; FIT_SCALE
// overrides the internal resolution.
// FIT_INPUT presses buttons on a schedule, for runs without a player:
// "A@12,Start@20.5" holds each for a fifth of a second at that many seconds
// of game time (the game's frames over 60, so a slow GPU doesn't shift them);
// FIT_POINTER="x,y" holds the pointer there (-1 to 1, y up);
// "x,y;x,y@40;x,y@52" moves it there at those many seconds.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "qilin/program_name.hpp"
#include "background.hpp"
#include "boot.hpp"
#include "audio.hpp"
#include "enhance.hpp"
#include "hud.hpp"
#include "interp.hpp"
#include "between_clock.hpp"
#include "gpu_load.hpp"
#include "phone.hpp"
#include "tuning.hpp"
#include "hw.hpp"
#include "gx.hpp"
#include "gpu.hpp"
#include "controls.hpp"
#include "disc_folder.hpp"
#include "input.hpp"
#include "menu.hpp"
#include "os.hpp"
#include "priority.hpp"
#include "profile.hpp"
#include "settings.hpp"
#include "mii_db.hpp"
#include "save_history.hpp"
#include "save_import.hpp"
#include "sdk_fit.hpp"
#include "speaker.hpp"
#include "game.hpp"
#include "qilin/rt/lifted_build.hpp"
#include "qilin/command_line.hpp"
#include "qilin/host/paths.hpp"
#include "qilin/host/player_language.hpp"
#include "qilin/disc_assets.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/file.hpp"
#include "qilin/rt/fine_condition.hpp"
#include "qilin/rt/thread.hpp"
#include "qilin/rt/file_worker.hpp"
#include "qilin/rt/options.hpp"
#include "qilin/rt/report.hpp"
#include "renderer.hpp"
#include "texture.hpp"
#include "recorder.hpp"
#include "qilin/host/audio.hpp"
#include "qilin/host/display.hpp"
#include "qilin/host/pacing.hpp"
#include "qilin/host/screen_rest.hpp"
#include "qilin/host/quit_request.hpp"
#include "qilin/host/refresh_rate.hpp"
#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_power.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include "threads.hpp"
#include "video.hpp"

#if defined(QILIN_IOS)
// iPadOS and iOS: SDL's own main starts UIKit and calls this file's main
// (renamed SDL_main) on the main thread, as Toy Commander's.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <exception>
#include "qilin/host/ios.hpp"
#include "qilin/rt/memory.hpp"
#endif
#if defined(QILIN_ANDROID)
#include <malloc.h>  // (mallopt)
// Android: SDL's Java activity (tools/player-kit/android, GameActivity) loads
// the game's library and calls this file's main (renamed SDL_main) on a
// thread of its own, with the extracted disc's folder as its argument.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <pthread.h>
#include <exception>
#include "android_touch.hpp"
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

#include "qilin/host/screen_watch.hpp"
#include "qilin/host/thread_priority.hpp"
#include "qilin/host/sleep_watch.hpp"  // (last: Windows' header)
#if !defined(_WIN32)
#include <unistd.h>
#endif

#ifndef FIT_VERSION  // (CMake's project version)
#define FIT_VERSION "?"
#endif

// The lifted code's tables (qilin lift's table.cpp and replaced.cpp), declared
// here rather than through its functions.hpp, so this file builds without the
// lifted code (the Windows download's prebuilt part, tools/player-kit).
namespace qilin::gen {
extern const ::qilin::rt::FunctionEntry kFunctions[];
extern const unsigned kFunctionCount;
extern const ::qilin::rt::ReplacedEntry kReplaced[];
extern const unsigned kReplacedCount;
// The build lifted (its build_record.cpp, lifted_build.hpp): what game() describes.
extern const ::qilin::lifted::Build kLiftedBuild;
}  // namespace qilin::gen
namespace {
[[maybe_unused]] const bool g_lifted_build_known = (qilin::lifted::g_build = &qilin::gen::kLiftedBuild, true);
}  // namespace

namespace {
bool g_display_locked = false;  // the retraces run at the display's refresh (or a whole fraction of it)

// Vblank steering (Beat the Beat's, Windows): with the retraces locked to the
// display, nudge their speed (within 0.2%) so each frame is presented a few
// ms before a vblank, every frame alike: shown as soon after it's drawn as the
// display allows, without the slow drift between the two clocks bringing
// spells where a frame waits most of a refresh. A PI loop on the time from
// the present to the next vblank (the slack), against a target of 1 ms plus
// four standard deviations of its spread, at least 3 ms.
struct VblankSteer {
    double mean = 0, var = 0, integral = 0, delta = 0;
    uint64_t last = 0, frames = 0, late = 0, slack_count = 0;
    double slack_sum = 0, target = 0;
} g_vbl;
// The compositor's vblank (priority.cpp), if it is the window's display's: DWM's clock is the main
// monitor's, and with the window on another refreshing at another rate the steering chased a vblank
// that wasn't its own (the nudge sat at its limit) and pictures were stamped by it.
bool window_vblank(uint64_t& vblank, uint64_t& period) {
    if (!fit::display_vblank(vblank, period) || period == 0) return false;
    const double hz = fit::g_display_hz.load(std::memory_order_relaxed);
    return !(hz > 0) || std::abs(double(period) - 1e9 / hz) <= 0.005 * double(period);
}
void steer_to_vblank() {
    uint64_t vblank = 0, period = 0;
    if (!g_display_locked || !window_vblank(vblank, period)) return;
    const auto now = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    const double dt = g_vbl.last ? double(now - g_vbl.last) : 0;
    g_vbl.last = now;
    if (dt <= 0 || dt > 4.0 * 1e9 / 59.0) {  // a long gap (loading, the menu): start the averages again
        g_vbl.frames = 0;
        return;
    }
    const double p = double(period);
    double since = std::fmod(double(int64_t(now - vblank)), p);
    if (since < 0) since += p;
    const double slack = p - since;  // to the next vblank
    // (At 240 Hz and up half a period is under 3 ms: std::clamp with its bounds the wrong way round
    // is undefined, and a 3 ms target there was one the loop could never reach.)
    g_vbl.target = std::clamp(1e6 + 4.0 * std::sqrt(g_vbl.var), std::min(3.0e6, p / 2), p / 2);
    double e = slack - g_vbl.target;
    if (e > p / 2) e -= p;
    if (e < -p / 2) e += p;
    if (g_vbl.frames >= 16 && std::abs(g_vbl.mean) < 0.5e6 && slack > p - 0.5e6) ++g_vbl.late;  // just missed one
    ++g_vbl.frames;
    constexpr double a = 1.0 / 16;  // about a quarter of a second
    if (g_vbl.frames == 1) g_vbl.mean = e, g_vbl.var = 0;
    const double d = e - g_vbl.mean;
    g_vbl.mean += a * d;
    g_vbl.var = (1 - a) * (g_vbl.var + a * d * d);
    if (g_vbl.frames < 16) return;
    g_vbl.slack_sum += slack, ++g_vbl.slack_count;
    // Presenting early (slack above the target) slows the game a little. Kp 1/s, Ki 0.25/s^2.
    const double es = g_vbl.mean / 1e9, dts = dt / 1e9;
    g_vbl.integral = std::clamp(g_vbl.integral + 0.25 * es * dts, -0.001, 0.001);
    g_vbl.delta = std::clamp(-(1.0 * es + g_vbl.integral), -0.002, 0.002);
    if (g_vbl.frames % 4 == 0) fit::set_retrace_speed(1.0 + g_vbl.delta);
}

// The retrace rate for the display the window is on (video.hpp's
// set_retrace_rate): its refresh, or a whole fraction of it (up to an eighth),
// when that is within half a percent of 59.94 or 60 Hz, as host/pacing.hpp
// chooses it (the same test fullscreen picks an even mode by); otherwise, and
// without vsync, a free 60 Hz (a VRR display follows that on its own). Logged
// when it changes.
void match_retrace_to_display(qilin::host::Display& display) {
    namespace rt = qilin::rt;
    static uint64_t chosen = 0;  // num << 32 | den
    uint32_t num = 60, den = 1;
    double display_hz = 0;
    bool matched = false;
    if (display.picture().vsync && !display.picture().variable_refresh) {  // variable refresh follows the game's own 60 Hz
        auto* window = static_cast<SDL_Window*>(display.sdl_window());
        const SDL_DisplayMode* m = window ? SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)) : nullptr;
        if (m) {
            const auto refresh = qilin::host::display_refresh(m->refresh_rate_numerator, m->refresh_rate_denominator, m->refresh_rate);
            uint32_t n = refresh.num, d = refresh.den;
            display_hz = d ? double(n) / double(d) : 0;
            // (Fullscreen may pick a 300, 360 or 480 Hz mode as even: locking only to
            // multiples up to 4 left such a mode free-running, with uneven frames.)
            if (const qilin::host::RetraceRate r = qilin::host::retrace_rate(n, d, true, false); r.locked) {
                num = r.num, den = r.den;
                matched = true;
            }
        }
    }
    // Unlocked (vsync or variable refresh changed, another display, unlimited pictures), or locked to
    // another rate: the steering's nudge is let go, else the game ran on up to 0.2% fast or slow.
    if ((g_display_locked && !matched) || (uint64_t(num) << 32 | den) != chosen) {
        fit::set_retrace_speed(1.0);
        g_vbl.integral = g_vbl.delta = 0;
        g_vbl.frames = 0;
    }
    g_display_locked = matched;
    fit::g_display_hz.store(display_hz > 0 ? display_hz : 0, std::memory_order_relaxed);
    const uint64_t key = uint64_t(num) << 32 | den;
    if (key == chosen) return;
    chosen = key;
    fit::set_retrace_rate(num, den);
    if (num == 60 && den == 1)
        rt::log("retraces at 60 Hz%s", display_hz > 0 ? " (the display's refresh isn't near a multiple of 60 Hz)" : "");
    else
        rt::log("retraces at %.3f Hz, matching the display's %.3f Hz refresh", double(num) / double(den), display_hz);
}
#if defined(QILIN_ANDROID)
// Once a second: tells GameActivity the rate the screen is asked to follow (host/pacing.hpp's wished_refresh), when it changed.
static void wish_refresh(bool between_frames, double own_hz, double game_hz) {
    static int told = 0;
    if (const int rate = qilin::host::wished_refresh(between_frames, own_hz, game_hz); rate != told && SDL_SendAndroidMessage(0x8001, rate)) {
        told = rate;
        qilin::rt::log("display: asked Android for %d pictures a second (0: as the screen does)", rate);
    }
}
#endif
}  // namespace

// Passes of the main loop, for the watchdog, and what it is at (said when it stops).
static std::atomic<uint64_t> g_main_passes{0};
static std::atomic<const char*> g_main_doing{"starting"};
static void main_doing(const char* what) { g_main_doing.store(what, std::memory_order_relaxed); }

// A thread that only watches: says in the log when the game draws no new
// frame for 10 s while not paused (stuck, or a long load), and when the main
// loop (input, drawing, presenting) stops for 5 s, and when each goes again.
// It changes nothing: the log is for working out what happened.
static void start_watchdog() {
    (void)qilin::rt::start_helper([] {
        namespace rt = qilin::rt;
        fit::set_this_thread_priority(fit::Priority::background);
        rt::set_thread_role("the watchdog");
        uint32_t frames = fit::frame_count();
        uint64_t passes = g_main_passes.load(std::memory_order_relaxed);
        unsigned game_still = 0, main_still = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const uint32_t f = fit::frame_count();
            if (f != frames || fit::game_parked()) {
                if (game_still >= 10) rt::log("watchdog: the game draws again, after %u s without a new frame", game_still);
                frames = f, game_still = 0;
            } else if (++game_still == 10) {
                rt::log("watchdog: the game has drawn no new frame for 10 s (stuck, or a long load); the main loop is at: %s",
                        g_main_doing.load(std::memory_order_relaxed));
                if (fit::replay())
                    for (int i = 0; i < 3; ++i) {  // (FIT_REPLAY: whether its clock moves, and where the game is)
                        rt::log("watchdog: guest clock %.6f s, %s", double(fit::replay_clock()) / double(fit::kTimerHz),
                                fit::describe_running_thread().c_str());
                        std::this_thread::sleep_for(std::chrono::milliseconds(700));
                    }
            }
            const uint64_t p = g_main_passes.load(std::memory_order_relaxed);
            if (p != passes) {
                if (main_still >= 5) rt::log("watchdog: the main loop runs again, after %u s stopped", main_still);
                passes = p, main_still = 0;
            } else if (++main_still == 5) {
                rt::log("watchdog: the main loop (input, drawing, presenting) has been stopped for 5 s, at: %s",
                        g_main_doing.load(std::memory_order_relaxed));
            }
        }
    });
}

// FIT_PICTURE_HASHES=<file> (--offscreen; the family's MKDD_PICTURE_HASHES): each frame's own
// picture, read back as drawn, and the sound of each retrace, hashed (FNV-1a, by 64-bit words) into the file by
// retrace number, to compare two runs byte for byte; with FIT_REPLAY (os.hpp) a run gives the
// same file every time (tools/replay.py). "1": into the log instead. The lines come from two
// threads (pictures from this one, sound from the guest's), so a file is compared sorted.
class HashLog {
public:
    explicit HashLog(const char* where) : to_log_(std::strcmp(where, "1") == 0) {
        if (!to_log_) out_.open(where, std::ios::trunc);
        if (!to_log_ && !out_) qilin::rt::fatal(nullptr, "FIT_PICTURE_HASHES: cannot write %s", where);
    }
    void picture(uint32_t retrace, uint64_t serial, std::span<const uint8_t> rgba) {
        line("%08u picture %06llu %016llX", retrace, static_cast<unsigned long long>(serial), static_cast<unsigned long long>(fnv(kStart, rgba)));
    }
    // The guest's thread: the sound since the last retrace, hashed as it comes, written at the next.
    void sound(std::span<const int16_t> lr) {
        sound_ = fnv(sound_, {reinterpret_cast<const uint8_t*>(lr.data()), lr.size_bytes()});
        sound_frames_ += lr.size() / 2;
    }
    void retrace(uint32_t retrace) {
        if (sound_frames_) line("%08u sound %llu %016llX", retrace - 1, static_cast<unsigned long long>(sound_frames_), static_cast<unsigned long long>(sound_));
        sound_ = kStart, sound_frames_ = 0;
    }

private:
    static constexpr uint64_t kStart = 0xCBF29CE484222325ull;
    static uint64_t fnv(uint64_t h, std::span<const uint8_t> bytes) {  // (eight bytes a step: a picture is 3.7 MB)
        size_t i = 0;
        for (uint64_t w; i + 8 <= bytes.size(); i += 8) std::memcpy(&w, bytes.data() + i, 8), h = (h ^ w) * 0x100000001B3ull;
        for (; i < bytes.size(); ++i) h = (h ^ bytes[i]) * 0x100000001B3ull;
        return h;
    }
    template <class... A>
    void line(const char* format, A... a) {
        char text[96];
        std::snprintf(text, sizeof text, format, a...);
        if (to_log_) return qilin::rt::log("hash %s", text);
        const std::lock_guard l(lock_);
        out_ << text << '\n';
        out_.flush();
    }
    bool to_log_;
    std::ofstream out_;
    std::mutex lock_;
    uint64_t sound_ = kStart, sound_frames_ = 0;  // (the guest's thread alone)
};


// The F3 readout's details (each second) and the timing log (each 5 s).
// The window is gone at once when the player ends the game: what is still to be written (the save's last bytes, the
// pipelines, a report's pictures) is written behind it.
static void put_window_away(qilin::host::Display* display) {
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
    if (display && display->sdl_window()) SDL_HideWindow(static_cast<SDL_Window*>(display->sdl_window()));
#else
    (void)display;
#endif
}

// Pictures between frames that the graphics card can't keep up with (gpu_load.hpp), with a window (what is drawn
// offscreen is compared: FIT_GPU_LOAD=1 turns it on there too). On the main thread, once a second.
static fit::GpuLoad g_gpu_load;
static void watch_gpu_load(const fit::Settings& s, double display_hz, unsigned frames, double gpu_ms, unsigned pictures, double picture_ms, bool window) {
    using Change = fit::GpuLoad::Change;
    static const std::string_view option = [] { const char* e = std::getenv("FIT_GPU_LOAD"); return std::string_view(e ? e : ""); }();
    static std::pair<fit::FrameRate, unsigned> chosen{s.frame_rate, s.frame_rate_hz};
    if (const std::pair now{s.frame_rate, s.frame_rate_hz}; now != chosen) chosen = now, g_gpu_load.reset();
    if (option == "0" || !(window || option == "1") || s.frame_rate == fit::FrameRate::original) return;
    fit::GpuLoad::Second second;
    second.frames = frames, second.gpu_ms = gpu_ms, second.pictures = pictures, second.picture_ms = picture_ms;
    // (Unlimited is as many as the card can draw, always at work: there is no telling how many it would be, so only a
    // late game says that it is too much.)
    second.unlimited = s.frame_rate == fit::FrameRate::unlimited;
    // (With vsync, a number of the player's own above the display's rate shows the display's.)
    const double own_hz = s.vsync && display_hz > 0 ? std::min(double(s.frame_rate_hz), display_hz) : double(s.frame_rate_hz);
    second.picture_hz = s.frame_rate == fit::FrameRate::display ? std::max(display_hz, 60.0)
                        : s.frame_rate == fit::FrameRate::custom ? own_hz : 120.0;
    second.between = !g_gpu_load.off() && !(s.fsr3_frame_generation && s.fsr3 != fit::Fsr3::off) && fit::interp::between_frames();
    const Change c = g_gpu_load.second(second);
    if (c == Change::none) return;
    qilin::rt::log("GPU load: %u frames and %u pictures in the last second, %.1f ms of GPU a frame, %.1f of them a picture between: %s, for now; the settings file is not changed",
                   frames, pictures, gpu_ms, picture_ms,
                   c == Change::drop      ? "no pictures between frames"
                   : c == Change::restore ? "pictures between frames again"
                   : c == Change::fewer   ? "fewer pictures between frames" : "more pictures between frames again");
}

static void report_timing(qilin::host::Display* display, fit::Menu* menu, qilin::host::AudioOut* audio,
                          const fit::Renderer* renderer = nullptr, const fit::Settings* settings = nullptr) {
    namespace rt = qilin::rt;
    using clock = std::chrono::steady_clock;
    static auto next = clock::now() + std::chrono::seconds(1);
    static unsigned seconds = 0;
    const auto t = clock::now();
    if (t < next) return;
    next = t + std::chrono::seconds(1);
    // Per frame over the last second: the game's recording, the main thread's
    // drawing, the GPU's own time, and waiting to present.
    struct Totals {
        uint64_t frames, record, rendered, render, gpu_ns, gpu_timed;
    };
    const fit::gx::RecorderStats& g = fit::gx::recorder_stats();
    const auto rd = [](const std::atomic<uint64_t>& v) { return v.load(std::memory_order_relaxed); };
    const Totals now{rd(g.frames), rd(g.record_ns), rd(g.rendered), rd(g.render_ns), rd(g.gpu_ns), rd(g.gpu_timed)};
    static Totals last = now;
    const auto per = [](uint64_t a, uint64_t b, uint64_t n) { return n ? double(a - b) / 1e6 / double(n) : 0.0; };
    const double record = per(now.record, last.record, now.frames - last.frames);
    const double draw = per(now.render, last.render, now.rendered - last.rendered);
    const double gpu_ms = per(now.gpu_ns, last.gpu_ns, now.gpu_timed - last.gpu_timed);
    const unsigned frames = unsigned(now.rendered - last.rendered);
    last = now;
    static uint64_t between_ns = 0, between_timed = 0;
    double picture_ms = 0, all_gpu_ms = gpu_ms;  // one picture between, and a frame with those after it
    if (renderer) {
        uint64_t ns = 0, timed = 0;
        renderer->between_gpu(ns, timed);
        if (ns < between_ns || timed < between_timed) between_ns = between_timed = 0;  // (another renderer, after a lost device)
        picture_ms = per(ns, between_ns, timed - between_timed);
        if (frames) all_gpu_ms += double(ns - between_ns) / 1e6 / double(frames);
        between_ns = ns, between_timed = timed;
    }
    double present_wait = 0.0;
    if (display) {
        const auto ps = display->take_present_stats();
        present_wait = ps.presents ? ps.wait_ms / ps.presents : 0.0;
        if (settings)
            watch_gpu_load(*settings, fit::g_display_hz.load(std::memory_order_relaxed), frames, all_gpu_ms, unsigned(ps.presents), picture_ms,
                           display->sdl_window() != nullptr);
    }
    // Sound: kept over the 5 s for the log.
    static qilin::host::AudioOut::Stats sound{};
    static uint64_t sound_pushes = 0;
    static double sound_sum = 0;
    double sound_now = 0;
    if (audio) {
        const auto a = audio->take_stats();
        sound_now = a.average_ms;
        sound_sum += a.average_ms * a.pushes, sound_pushes += a.pushes;
        sound.max_ms = std::max(sound.max_ms, a.max_ms);
        sound.empty += a.empty, sound.dropped += a.dropped, sound.dropped_ms += a.dropped_ms, sound.ratio = a.ratio;
        // No sound device, or one that failed: the game goes on without, and the output is tried again each second.
        static bool sound_missing = false;  // (said once, not every second)
        if (a.outage_ms > 0 && !sound_missing) {
            rt::log("sound: no working output device: the game goes on without sound, and tries again each second");
            sound_missing = true;
        }
        if (a.recoveries) {
            rt::log("sound: the output device is back");
            sound_missing = false;
        }
    }
    if (menu && menu->frame_times_shown()) {
        char a[96], b[96];
        std::snprintf(a, sizeof a, "game %.1f ms  draw %.1f ms  GPU %.1f ms", record, draw, gpu_ms);
        std::snprintf(b, sizeof b, "present wait %.1f ms  sound %.0f ms queued", present_wait, sound_now);
        std::vector<std::string> lines{a, b};
        if (const auto limit = fit::what_limits(frames, 60.0, all_gpu_ms, record, draw); limit != fit::Limit::none)
            lines.emplace_back(fit::limit_text(limit));  // (the menu says it in its language)
        menu->set_frame_details(std::move(lines));
    }
    if (++seconds % 5) return;
    const auto ft = display ? display->frame_times().summary() : qilin::host::FrameTimes::Summary{};
    if (ft.frames)
        rt::log("  frame times (last %.0f s): %.1f fps (%.2f ms), 1%% low %.1f fps, 0.1%% low %.1f fps, worst %.1f ms; waiting to present %.2f ms a frame",
                ft.average_ms * double(ft.frames) / 1000.0, ft.fps, ft.average_ms, ft.low1_fps, ft.low01_fps, ft.worst_ms, present_wait);
    if (g_vbl.slack_count) {
        rt::log("  vblank steering: presented %.2f ms before the vblank on average (target %.2f), %llu just missed; game clock %+.3f%%",
                g_vbl.slack_sum / double(g_vbl.slack_count) / 1e6, g_vbl.target / 1e6, static_cast<unsigned long long>(g_vbl.late),
                g_vbl.delta * 100.0);
        g_vbl.slack_sum = 0, g_vbl.slack_count = 0, g_vbl.late = 0;
    }
    // (Said whenever the device ran dry, pushes or not: a game stalled for the whole 5 s too.)
    if (audio && (sound_pushes || sound.empty || sound.dropped)) {
        const double queued = sound_pushes ? sound_sum / double(sound_pushes) : 0.0, period = audio->device_period_ms();
        rt::log("  sound: %.1f ms queued on average (aiming for %.0f), %.1f at most, then the device's %.1f ms: about %.0f ms behind the game; "
                "played at %.4fx; ran dry %u times, dropped %.0f ms in %u times%s",
                queued, audio->target_ms(), sound.max_ms, period, queued + period, sound.ratio, sound.empty, sound.dropped_ms, sound.dropped,
                sound.empty ? " (ran dry: a gap heard each time; a larger sound_latency avoids them)" : "");
        sound = {}, sound_sum = 0, sound_pushes = 0;
    }
}

// --check-speaker: the remote speaker's decoder (speaker.hpp) against the encoder in the game's
// own code (the SDK's WENC, lifted: (state, 0 first or 1 going on, samples, count, bytes out)).
// The encoder keeps the signal as the remote will decode it, and its step, in its state: after
// every block of every test signal both must be exactly the decoder's, and they are looked for
// there (wherever the SDK keeps them). No game runs: only that one function.
static int check_speaker_decoder() {
    namespace rt = qilin::rt;
    const fit::Program& program = fit::game().main_program();
    const uint32_t kEncode = program.wenc_get_encode_data;
    constexpr uint32_t kState = 0x80F00000u, kPcm = 0x80F00100u, kOut = 0x80F00200u;
    if (!kEncode || !program.boot.known()) {
        std::printf("--check-speaker: the game's description has no WENC encoder or start-up addresses yet (game.hpp)\n");
        return 2;
    }
    rt::Cpu c = rt::new_cpu();
    rt::set_thread_cpu(&c);
    unsigned blocks = 0, exact = 0;
    double worst = 0;
    int where_signal = -1, where_step = -1;
    for (int signal = 0; signal < 5; ++signal) {
        fit::SpeakerDecoder d;
        std::memset(rt::guest_ptr(kState), 0, 0x100);
        uint32_t noise = 12345;
        for (int block = 0; block < 400; ++block) {
            int16_t pcm[40];
            for (int i = 0; i < 40; ++i) {
                const double t = (block * 40 + i) / 6000.0;
                noise = noise * 1664525u + 1013904223u;
                const double v = signal == 0   ? 20000 * std::sin(6.283185307179586 * 440 * t)
                                 : signal == 1 ? 32767 * std::sin(6.283185307179586 * (100 + 2000 * t) * t)
                                 : signal == 2 ? (int32_t(noise >> 16) - 32768) * 0.9
                                 : signal == 3 ? ((block / 3) % 2 ? 32767.0 : -32768.0)
                                               : 0.0;
                pcm[i] = static_cast<int16_t>(std::clamp(v, -32768.0, 32767.0));
                rt::poke16(kPcm + 2 * uint32_t(i), static_cast<uint16_t>(pcm[i]));
            }
            c.r[1] = program.boot.stack_top - 0x100, c.r[2] = program.boot.sda2_base, c.r[13] = program.boot.sda_base;
            c.r[3] = kState, c.r[4] = block == 0 ? 0 : 1, c.r[5] = kPcm, c.r[6] = 40, c.r[7] = kOut;
            rt::call(c, kEncode);
            int16_t out[40];
            d.decode(rt::guest_ptr(kOut), 20, out);
            for (int i = 0; i < 40; ++i) worst = std::max(worst, std::fabs(double(out[i]) - pcm[i]));
            // The decoder's signal and step, somewhere in the encoder's state (32-bit words).
            ++blocks;
            bool has_signal = false, has_step = false;
            for (int at = 0; at < 0x40; at += 4) {
                const auto word = static_cast<int32_t>(rt::peek32(kState + uint32_t(at)));
                if (word == d.signal && (where_signal < 0 || where_signal == at) && !has_signal) {
                    if (d.signal != 0) where_signal = at;
                    has_signal = true;
                }
                if (word == d.step && (where_step < 0 || where_step == at)) where_step = at, has_step = true;
            }
            if (has_signal && has_step) ++exact;
            else if (blocks - exact <= 3)
                std::printf("  signal %d, block %d: the decoder has signal %d and step %d; the encoder's state: %08X %08X %08X %08X %08X %08X %08X %08X\n",
                            signal, block, d.signal, d.step, rt::peek32(kState), rt::peek32(kState + 4), rt::peek32(kState + 8),
                            rt::peek32(kState + 12), rt::peek32(kState + 16), rt::peek32(kState + 20), rt::peek32(kState + 24), rt::peek32(kState + 28));
        }
    }
    std::printf("the speaker's decoder against the game's encoder: %u blocks of 40 samples, %u with the encoder's signal and step exactly the "
                "decoder's (kept at +%d and +%d of its state); the codec's own largest error, on a full-scale square wave: %.0f\n",
                blocks, exact, where_signal, where_step, worst);
    std::fflush(nullptr);
    return blocks == exact ? 0 : 1;
}

#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
static int run(int argc, char** argv) {  // (main is at the end: iOS's disc from Documents, on a big stack; Android's thread)
#else
int main(int argc, char** argv) {
#endif
    namespace rt = qilin::rt;
    qilin::host::set_app(fit::game().exe, fit::game().title);  // the data folder, qilin/<exe>
    // The build (rt::build: the game, its version and the platform), first in the log, before a usage
    // error, and named in a fatal error's or a crash's report (which may be sent on its own, or be all
    // that is left of a log past its 64 MiB).
    rt::set_build((std::string(fit::game().title) + " QilinRecomp " FIT_VERSION).c_str());
    // Windows: the arguments in UTF-8 from the UTF-16 command line, not the
    // ANSI code page (a disc folder named in Japanese, or one with accents on a Japanese system).
    const qilin::CommandLine command_line(argc, argv);
    argc = command_line.count();
    argv = command_line.values();
    fit::set_command_line(argc, argv);  // for the game's reset
    fit::start_profiler();              // FIT_PROFILE, for development
#if defined(_WIN32)
    // Windows' timers tick every 15.6 ms unless a program asks for finer: then a
    // sleep to a retrace could end a whole frame late. Ended with the process.
    timeBeginPeriod(1);
#endif
    fit::tune_process();  // Windows: above-normal priority; no throttling when the window is hidden or covered
    qilin::host::raise_through_desktop();  // (Linux: where the player has no right to one)
    // The main loop presents frames: ahead of shader compiles and cache saves.
    fit::set_this_thread_priority(fit::Priority::high);
    bool headless = false, offscreen = false;
    // FIT_SCALE: 1 to 8, or 0 for the settings' own (auto included); anything else is said and left
    // out, where 0 or 99 were taken as 1x or 8x and a mistyped one dropped, all without a word.
    const auto scale_override = []() -> std::optional<int> {
        const char* text = std::getenv("FIT_SCALE");
        if (!text || !*text) return std::nullopt;
        const auto n = rt::env_integer<int>("FIT_SCALE");
        if (!n || *n < 0 || *n > 8) {
            rt::log("FIT_SCALE=%s isn't an internal resolution (1 to 8, or 0 for the settings'): left out", text);
            return std::nullopt;
        }
        if (*n == 0) return std::nullopt;
        return n;
    }();
    const char* folder = nullptr;
    // --bench-record <file.dff> [times]: time the recorder on a captured frame (gpu.hpp).
    const char* bench_dff = nullptr;
    unsigned bench_times = 200;
    if (argc >= 3 && std::strcmp(argv[1], "--bench-record") == 0) {
        bench_dff = argv[2];
        if (argc >= 4) {
            const auto times = rt::parse_integer<int>(argv[3]);
            if (!times) {
                std::fprintf(stderr, "%s\n", rt::build());
                std::fprintf(stderr, "--bench-record: invalid count: %s\n", argv[3]);
                return 2;
            }
            bench_times = static_cast<unsigned>(std::max(1, *times));
        }
        folder = argv[2];
        argc = 1;  // nothing else to read
    }
    // --render-dff <file.dff> <out.ppm> [loops]: draw a captured frame with our renderer (below).
    const char* render_dff = nullptr;
    const char* render_out = nullptr;
    unsigned render_loops = 1;
    if (argc >= 4 && std::strcmp(argv[1], "--render-dff") == 0) {
        render_dff = argv[2], render_out = argv[3];
        if (argc >= 5) {
            const auto loops = rt::parse_integer<int>(argv[4]);
            if (!loops) {
                std::fprintf(stderr, "%s\n", rt::build());
                std::fprintf(stderr, "--render-dff: invalid count: %s\n", argv[4]);
                return 2;
            }
            render_loops = static_cast<unsigned>(std::max(1, *loops));
        }
        folder = argv[2];
        argc = 1;
    }
    // --check-speaker <disc>: the Wii Remote speaker's decoder against the game's own encoder (below).
    bool check_speaker = false;
    const char* unknown = nullptr;  // an option this program hasn't (a mistyped --offscreen, --bench-record alone)
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--check-speaker") == 0) check_speaker = headless = true;
        else if (std::strcmp(argv[i], "--headless") == 0) headless = true;
        else if (std::strcmp(argv[i], "--offscreen") == 0) offscreen = true;
        else if (std::strncmp(argv[i], "--", 2) == 0 && !folder) unknown = argv[i], i = argc;  // (taken for the disc's folder, it said that "doesn't exist")
        else if (!folder) folder = argv[i];
        else folder = nullptr, i = argc;  // too many: usage
    }
    const char* exe = fit::game().exe;
    if (!folder || unknown) {
        std::fprintf(stderr, "%s\n", rt::build());
        if (unknown) std::fprintf(stderr, "%s: unknown option %s (or one missing what follows it)\n", exe, unknown), folder = nullptr;
        std::fprintf(stderr, "usage: %s [--headless | --offscreen] <folder with the extracted disc: sys/main.dol, sys/boot.bin, files/>\n"
                             "       %s --bench-record <file.dff> [times] | --render-dff <file.dff> <out.ppm> [loops]\n"
                             "       %s --check-speaker <folder>\n", exe, exe, exe);
        return 2;
    }
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)  // (an app runs once, in a container of its own)
    // One copy of the game to a data folder (paths.hpp), taken before the log is turned over: two
    // would overwrite each other's saves, settings and log. A copy started again by the game's
    // reset (restart.cpp) waits for the old one to let go. (Side-by-side runs: FIT_SAVE_DIR.)
    if (!bench_dff && !render_dff && !check_speaker && !qilin::host::lock_user_folder(3000)) {
        const std::string text = std::string(qilin::host::app_title()) + " is already running with the data folder " + qilin::utf8_path(qilin::host::user_folder()) +
                                 ". Close it first: two copies would overwrite each other's saves and settings.";
        std::fprintf(stderr, "%s\n%s: %s\n", rt::build(), exe, text.c_str());
        if (!headless && !offscreen) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, qilin::host::app_title(), text.c_str(), nullptr);
        return 3;
    }
    fit::g_before_restart = [] { qilin::host::unlock_user_folder(); };
#endif
    [[maybe_unused]] void (*shown_fatal)(const char*) = nullptr;  // how a fatal error is shown, where that is set here (below)
    // The log, beside the settings: <exe>.log for this run, <exe>.old.log
    // the run before. On Windows the console closes with the game, so after
    // a crash the file is what's left to read (or send).
    rt::install_crash_handler();
    rt::set_last_work([](std::chrono::milliseconds limit) { fit::settle_saves(limit); });
    rt::set_thread_role("the main thread (the window, drawing, presenting)");
    // The host layer's fatal errors (Vulkan, SDL, the sound device) go through rt::fatal: into the log too.
    qilin::host::set_fatal_handler([](const char* message) { rt::fatal(nullptr, "%s", message); });
#if defined(QILIN_IOS)
    // stderr is the log already (ios::start: in the data folder as on the
    // desktops, <exe>.log, and the start before's <exe>.old.log).
    static const std::string ios_log_path = qilin::utf8_path(qilin::host::ios::log_file());
    if (!ios_log_path.empty()) rt::set_log_path(ios_log_path.c_str());
#else
    if (!bench_dff && !render_dff) {  // (a benchmark or a replay leaves the game's log alone)
        const std::filesystem::path dir = qilin::host::user_folder(), log = dir / (std::string(exe) + ".log");
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        // The run before's log is kept even when that run is still ending: a reset (restart.cpp)
        // starts this copy before the old one has closed its log, and a rename then fails while it
        // is open (SHARING_VIOLATION), so the "w" below emptied the old run's log, the reset's
        // reason with it. rename_file waits up to a second for it to be let go.
        qilin::rt::rename_file(log, dir / (std::string(exe) + ".old.log"), ec);
        static const std::string log_path = qilin::utf8_path(log);
        if (std::FILE* f = rt::open_file(log, "w")) {
            rt::set_log_file(f);  // open until the process ends
            rt::set_log_path(log_path.c_str());
            qilin::g_log_line = [](const char* text) { rt::log("%s", text); };  // (the host's lines too)
        } else {
            std::fprintf(stderr, "%s: the log %s can't be written: only here\n", exe, log_path.c_str());
        }
    }
#endif
#if defined(_WIN32)
    // A fatal error (a disc folder that isn't one, a file that can't be read) in a box too, when
    // the game has a window and nobody reads its output: started from Explorer, a shortcut or the
    // Play .bat files, its console closes with it and takes the message along. Not when stderr
    // goes to a file or a pipe: the launcher shows run-errors.log itself, and the tests read it.
    if (!headless && !offscreen && !bench_dff && !render_dff && !check_speaker) {
        const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        if (err == nullptr || err == INVALID_HANDLE_VALUE || GetFileType(err) == FILE_TYPE_CHAR) {
            static const std::string where = "\n\nThe log has more: " + qilin::utf8_path(qilin::host::user_folder() / (std::string(exe) + ".log"));
            rt::set_crash_box(fit::game().title);
            shown_fatal = [](const char* message) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, fit::game().title, (message + where).c_str(), nullptr);
            };
            rt::on_fatal(shown_fatal);
        }
    }
#endif
    rt::log("%s", rt::build());  // (the build, first in the log)
    rt::init({std::span(qilin::gen::kFunctions, qilin::gen::kFunctionCount),
              std::span(qilin::gen::kReplaced, qilin::gen::kReplacedCount)});
    rt::provide(fit::os_replacements());
    rt::provide(fit::dvd_replacements());
    rt::provide(fit::vi_replacements());
    rt::provide(fit::thread_replacements());
    rt::provide(fit::sc_replacements());
    rt::provide(fit::wpad_replacements());
    rt::provide(fit::nand_replacements());
    rt::provide(fit::nwc24_replacements());
    rt::provide(fit::exec_replacements());
    rt::provide(fit::sdk_fit_replacements());
    rt::provide(fit::mtxtag::replacements());  // the tagged matrix loader: pictures between frames (interp.hpp)
    rt::provide(fit::game().main_program().hooks);  // the game's own (game.hpp)
    fit::enhance::install_draw_distance(fit::game().main_program().camera_set_perspective,
                                       std::span(qilin::gen::kReplaced, qilin::gen::kReplacedCount));
    fit::init_hardware();
    if (bench_dff) {  // then out at once: the GPU thread is waiting, and exit's destructors would wait for it
        const int code = fit::bench_recording(bench_dff, bench_times);
        rt::flush_log();
        std::fflush(nullptr);
        std::_Exit(code);
    }
    if (render_dff) {
        // A frame captured with FIT_DFF, replayed through the recorder and drawn by the
        // renderer with no game running: our picture of the very commands Dolphin's FIFO player
        // draws from the same file (tools/check/picture_check.py compares the two), starting as
        // the player starts and looping as it loops (replay_dff).
        qilin::host::Display::Options o;
        o.title = fit::game().title;
        o.headless = true;
        o.picture.scaling = qilin::host::Scaling::integer;  // a pixel for a pixel
        o.picture.smooth = false;
        qilin::host::Display display(o);
        unsigned scale = 1;
        if (scale_override) scale = static_cast<unsigned>(*scale_override);
        fit::Renderer renderer(display.gpu(), scale, 1);
        renderer.set_true_color(std::getenv("FIT_TRUE_COLOR") != nullptr);  // (the console's 18 bits unless asked)
        // Shown at its own size, a pixel for a pixel (4:3 for a 640x480 picture, in the middle of
        // the 1280x720 read back), and written so: Dolphin dumps the same pixels at its raw
        // resolution, and the two compare without either being resampled.
        // FIT_ASPECT=w:h[,edges|middle|stretched]: the frame as a picture that much wider than
        // the console's 16:9 shows it (enhance.hpp), stretched to that shape (for judging a wider
        // picture from a captured frame, without the game).
        float wide_shape = 0;
        if (const char* a = std::getenv("FIT_ASPECT")) {
            const auto aspect = rt::parse_diagnostic_aspect(a);
            if (!aspect) rt::fatal(nullptr, "FIT_ASPECT: expected w:h[,edges|middle|stretched], got %s", a);
            const fit::Hud place = aspect->hud == "middle" ? fit::Hud::middle
                                       : aspect->hud == "stretched" ? fit::Hud::stretched : fit::Hud::edges;
            wide_shape = float(aspect->width) / float(aspect->height);
            fit::enhance::set_aspect(wide_shape, 16.0f / 9.0f, place);
        }
        uint32_t shown_w = 0, shown_h = 0;
        fit::replay_dff(render_dff, render_loops, [&](fit::gx::Frame& f) {
            f.captured = true;  // (FIT_PROBE follows a pixel through a replayed frame too)
            renderer.render(f);
            for (const auto& c : f.copies)
                if (const qilin::host::Image* x = c.to_xfb ? renderer.xfb(c.dest) : nullptr) {
                    shown_w = x->width / scale, shown_h = x->height / scale;
                    if (wide_shape > 0) shown_w = uint32_t(std::lround(float(shown_h) * 16.0f / 9.0f * f.widening));
                    display.present_image(x->image, x->view, x->width, x->height, float(shown_w) / float(shown_h), shown_h);
                }
        });
        if (!shown_w) rt::fatal(nullptr, "--render-dff: %s has no copy to the screen", render_dff);
        if (shown_w > 1280 || shown_h > 720) rt::fatal(nullptr, "--render-dff: a %ux%u picture doesn't fit the 1280x720 read back", shown_w, shown_h);
        const std::vector<uint8_t> px = display.read_back();
        if (!rt::write_ppm(qilin::native_path(render_out), px, 1280, 720, shown_w, shown_h))
            rt::fatal(nullptr, "--render-dff: %s can't be written", render_out);
        rt::flush_log();
        std::fflush(nullptr);
        std::_Exit(0);
    }
    // A restore that can't be carried out now is said, and the game starts with the save as it is: it
    // stopped every start before (a read-only save, a sync program holding it), with nothing to do
    // but find and delete the request by hand. One that can be tried again is, at the next start.
    // (The half-written saves of a run ended mid-write: they stayed in the data folder for good.)
    if (const size_t stale = rt::remove_write_leftovers(qilin::host::user_folder()))
        rt::log("removed %zu unfinished file write(s) an earlier run left", stale);
    std::string restore_error;
    std::filesystem::path restored_file;
    if (!fit::apply_save_restore(qilin::host::user_folder(), restore_error, &restored_file)) {
        rt::log("save recovery: %s; the game starts with the current save", restore_error.c_str());
        restore_error = "The save you chose couldn't be restored (" + restore_error +
                        "). The game goes on with the current save; the log has more.";
    } else {
        restore_error.clear();
        // The Miis restored: shared by both games from now (nand_init's mii::prepare), not put back.
        std::error_code same_error;
        if (!restored_file.empty() &&
            std::filesystem::equivalent(restored_file, fit::mii::database_file(qilin::host::user_folder() / "nand"), same_error))
            fit::mii::restored_from_history();
    }
    if (fit::game().family == fit::Family::wii_fit_plus) {
        std::filesystem::path aside;
        std::string why;
        bool put_back = false;
        if (!fit::apply_wii_fit_import(qilin::host::user_folder(), aside, why, &put_back)) {
            rt::log("saves: the save isn't exchanged as asked in the menu: %s; the game starts with its own", why.c_str());
            if (restore_error.empty()) restore_error = "The save couldn't be exchanged (" + why + "). The game goes on with the current save.";
        } else if (put_back) {
            rt::log("saves: the save put aside is back in its place; the one so far is kept in %s", aside.empty() ? "no folder: there was none" : qilin::utf8_path(aside).c_str());
        } else if (!aside.empty()) {
            rt::log("saves: the save so far is kept in %s; the game begins a new one with Wii Fit's", qilin::utf8_path(aside).c_str());
        }
    }
    // The disc's folder as given, its DATA partition's inside it, or the disc around its sys folder;
    // else what is wrong with it and what to do, before any file of it is opened (disc_folder.hpp).
    const fit::DiscFolder disc = fit::find_disc_folder(qilin::native_path(folder));
    if (!disc.problem.empty()) rt::fatal(nullptr, "%s", disc.problem.c_str());
    if (!disc.note.empty()) rt::log("%s", disc.note.c_str());
    fit::load_game(disc.folder);
    fit::nand_init();  // the flash and the shared Miis: the games open NAND files without NANDInit
    if (check_speaker) {
        const int code = check_speaker_decoder();
        rt::flush_log();
        std::_Exit(code);
    }

    const std::filesystem::path data = qilin::host::user_folder();
    std::vector<std::string> settings_problems;
    fit::Settings settings = fit::load_settings(data, &settings_problems);
    {
        // The computer, and what the settings change from the defaults: a report can be judged without asking.
        const SDL_PowerState power = SDL_GetPowerInfo(nullptr, nullptr);
        rt::log("computer: %s, %d threads, %d MB of memory%s", rt::platform(), SDL_GetNumLogicalCPUCores(), SDL_GetSystemRAM(),
                power == SDL_POWERSTATE_ON_BATTERY ? ", on battery" : "");
        std::string changed;
        for (const std::string& line : fit::changed_settings(settings)) changed += (changed.empty() ? "" : ", ") + line;
        rt::log("settings changed from the defaults: %s", changed.empty() ? "none" : changed.c_str());
    }
    // No settings yet: the game in the computer's own language, if this disc has it.
    if (settings.first_start && !headless && !offscreen) {
        const int own = qilin::host::players_language({"ja", "en", "de", "fr", "es", "it", "nl"}, [](unsigned code) {
            const auto has = fit::game().languages;
            return std::find(has.begin(), has.end(), code) != has.end();
        });
        if (own >= 0 && unsigned(own) != settings.language) {
            settings.language = unsigned(own);
            fit::save_settings(data, settings);
            rt::log("settings: the first start, in this computer's language (%d)", own);
        }
    }
    fit::set_console(settings.language, settings.widescreen, settings.sound);
    // The console's own shape, as it tells the game (sc.cpp); a frame with a scene is shown wider
    // where the settings ask (enhance.hpp): each frame buffer keeps the shape of the frame copied to it.
    const float console_shape = fit::console_aspect(settings);
    fit::enhance::set_aspect(fit::aspect_ratio(settings, console_shape), console_shape, settings.hud);
    fit::enhance::set_draw_distance(settings.draw_distance);
    fit::enhance::set_hud_insets(settings);
    // The picture shown: its frame's widening for the pointer (hud.hpp).
    const auto now_shown = [&](float aspect) { fit::hud::set_shown(console_shape > 0 ? aspect / console_shape : 1.0f); };
    std::unordered_map<uint32_t, float> xfb_widening;
    const auto aspect_for = [&](uint32_t xfb) {
        const auto it = xfb_widening.find(xfb & 0x1FFFFFFFu);
        return console_shape * (it == xfb_widening.end() ? 1.0f : it->second);
    };
    std::unique_ptr<qilin::host::Display> display;
    std::unique_ptr<fit::Renderer> renderer;
    std::unique_ptr<fit::Menu> menu;
    // Texture packs (texture.hpp): textures/load and textures/dump in the data folder, as the settings
    // say; told again only when they change or `again` (the menu's Reload): telling reads the load folder again.
    auto apply_texture_packs = [&, told = -1](bool again = false) mutable {
        const int now = (settings.texture_load ? 1 : 0) | (settings.texture_dump ? 2 : 0);
        if (!renderer || (now == told && !again)) return;
        told = now;
        fit::gx::set_texture_packs(settings.texture_load ? data / "textures" / "load" : std::filesystem::path{},
                                        settings.texture_dump ? data / "textures" / "dump" : std::filesystem::path{});
    };
    unsigned renderer_scale = 1;
    // A start that never shows the game's first picture leaves <exe>.starting in the data folder (it
    // goes at the first picture). The start after one leaves other programs' Vulkan overlays out of the
    // game, as QILIN_VULKAN_LAYERS=off always does (=on: never): an implicit layer that misbehaves (an
    // overlay, a recorder, a shader cache) can keep a window black with nothing said. (Ridge Racer 7's.)
    const std::filesystem::path starting_file = data / (std::string(exe) + ".starting");
    bool starting = false;
    if (!headless) {
        const char* asked = std::getenv("QILIN_VULKAN_LAYERS");
        const std::string_view layers = asked ? asked : "";
        std::error_code ec;
        if (layers == "off") {
            qilin::host::Gpu::leave_out_overlays();
            rt::log("other programs' Vulkan overlays are left out of the game (QILIN_VULKAN_LAYERS=off)");
        } else if (layers != "on" && !offscreen && std::filesystem::exists(starting_file, ec)) {
            qilin::host::Gpu::leave_out_overlays();
            rt::log("the last start didn't get as far as the game's first picture: other programs' Vulkan overlays are left out of this one "
                    "(QILIN_VULKAN_LAYERS=on keeps them)");
        }
        if (!offscreen)
            if (std::FILE* f = rt::open_file(starting_file, "w")) {
                std::fputs((std::string(fit::game().title) + " started and hasn't shown its first picture yet (or it never did: then the next start leaves other "
                           "programs' Vulkan overlays out of the game). The game deletes this file at its first picture.\n").c_str(), f);
                std::fclose(f);
                starting = true;
            }
    }
    // What was compiled since the last save, kept for next time (before_exit, from any thread).
    static std::atomic<fit::Renderer*> pipelines_of{nullptr};
    // The window, the device and what draws with it: at the start, and again after the device was lost
    // (draw_again, below), when `again`.
    const auto start_drawing = [&](bool again) {
        qilin::host::Gpu::prefer(settings.gpu);
        qilin::host::Display::Options o;
        o.title = fit::game().title;
        o.headless = offscreen;
        if (!offscreen) o.controller_history = data / "controller-paths";
        o.fullscreen = settings.fullscreen;
        o.monitor = settings.monitor;
        if (settings.window_width && settings.window_height) o.width = settings.window_width, o.height = settings.window_height;
        o.x = settings.window_x == fit::kWindowCentered ? o.kCentered : settings.window_x;
        o.y = settings.window_y == fit::kWindowCentered ? o.kCentered : settings.window_y;
        o.maximized = settings.window_maximized;
        o.picture = fit::picture_of(settings);
        display = std::make_unique<qilin::host::Display>(o);
        if (!display->mode_note().empty()) rt::log("%s", display->mode_note().c_str());
        rt::log("graphics driver: %s", display->gpu().driver.c_str());
        if (!again) for (const std::string& layer : display->gpu().layers) rt::log("Vulkan layer: %s", layer.c_str());
        for (const std::string& name : display->refused_pads())
            rt::log("%s is connected, but this account may not read it, so it isn't used; the steam-devices package has the udev rules "
                    "that allow it", name.c_str());
        if (auto* w = static_cast<SDL_Window*>(display->sdl_window()))
            if (const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(w)))
                rt::log("display: %dx%d at %.2f Hz%s", m->w, m->h, double(m->refresh_rate), settings.variable_refresh ? " (variable refresh)" : "");
        unsigned scale = settings.scale;
        if (scale == 0) {  // auto: the smallest whole multiple whose 480 picture lines fill the screen's height
            int h = 0;
            if (auto* w = static_cast<SDL_Window*>(display->sdl_window())) {
                if (const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(w)))
                    h = int(float(m->h) * (m->pixel_density > 0 ? m->pixel_density : 1.0f));
            }
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
            // An iPad's or a phone's GPU and battery: 3x at most (an iPad Pro's 2048 lines would ask for 5x); the menu goes higher.
            scale = h > 0 ? unsigned(std::clamp((h + 479) / 480, 1, 3)) : 2u;
#else
            scale = h > 0 ? unsigned(std::clamp((h + 479) / 480, 1, 8)) : 3u;
#endif
            rt::log("internal resolution auto: %ux for a screen %d pixels high", scale, h);
        }
        if (scale_override) {
            scale = static_cast<unsigned>(*scale_override);
            rt::log("internal resolution %ux from FIT_SCALE (the settings' choice is used without it)", scale);
        }
        renderer = std::make_unique<fit::Renderer>(display->gpu(), scale, settings.anisotropy, settings.msaa);
        if (!again && renderer->scale() < scale)
            settings_problems.push_back("The graphics card hasn't the memory for " + std::to_string(scale) + "x internal resolution: " +
                                        std::to_string(renderer->scale()) + "x is used. Close other programs, or choose less in the settings.");
        scale = renderer->scale();  // (less where the graphics card hadn't the memory for it)
        renderer->set_fsr3(settings.fsr3, settings.fsr3_frame_generation, float(settings.sharpness) / 100.0f);
        pipelines_of = renderer.get();
        display->set_pipeline_cache(renderer->pipeline_cache());  // (the window's own pipelines are saved with the game's)
        // The game leaving (its menu, a reset) ends the program without SDL running again: a pad
        // rumbling then was never told to stop, and some (XInput, HIDAPI) kept buzzing. Stopped
        // first, through SDL's own lock (this runs on a game thread).
        fit::g_before_exit = [] {
            int n = 0;
            if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
                for (int i = 0; i < n; ++i)
                    if (SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i])) SDL_RumbleGamepad(pad, 0, 0, 0);
                SDL_free(ids);
            }
            if (fit::Renderer* r = pipelines_of) r->save_now();
        };
        fit::gx::set_rendering(true);
        rt::log("drawing with %s, the EFB at %ux%s%s", display->device_name().c_str(), scale,
                display->gpu().dynamic_blend ? "; blend state set per draw (no pipeline to build for a new one)" : "",
                display->gpu().present_wait ? "; waits for each frame to reach the screen" : "");
        renderer_scale = scale;
        if (!offscreen) {
            menu = std::make_unique<fit::Menu>(*display, settings, data);
            menu->set_running_scale(scale);
#if !defined(_WIN32) && !defined(QILIN_ANDROID)
            // A crash is said in a box on Windows only, and by the app on Android: here, at the next start.
            if (const std::string crash = again ? std::string() : rt::crash_in_log(qilin::host::user_folder() / (std::string(exe) + ".old.log")); !crash.empty())
                settings_problems.push_back("The game crashed last time (" + crash + "). Its log is " + exe + ".old.log in the data folder.");
#endif
            if (!again && !restore_error.empty()) settings_problems.insert(settings_problems.begin(), restore_error);
            if (!again && !settings_problems.empty()) {  // (said on screen: the log is where few players look)
                std::string text;
                for (const std::string& line : settings_problems) text += (text.empty() ? "" : "\n") + line;
                menu->notify(text);
            }
        }
        if (!again) apply_texture_packs();
    };
    if (!headless) start_drawing(false);
    std::unique_ptr<qilin::host::AudioOut> audio;
    // (FIT_AUDIO=1: sound without a window too, to test its queue; SDL_AUDIO_DRIVER=dummy plays to nowhere.)
    if ((!headless && !offscreen) || std::getenv("FIT_AUDIO")) {
        // (With no window nothing reads SDL's events, so SDL mustn't turn Ctrl+C or a kill into one.)
        if (headless) SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        audio = std::make_unique<qilin::host::AudioOut>(settings.sound_device, settings.sound_latency_ms);
        rt::log("sound: %.0f ms queued ahead of a %.1f ms device period%s", audio->target_ms(), audio->device_period_ms(),
                audio->latency_raised() ? " (the latency asked for is less than this device can be kept fed with: raised)" : "");
        fit::set_audio_sink([](const int16_t* lr, size_t frames, unsigned rate, void* out) {
            static_cast<qilin::host::AudioOut*>(out)->push(lr, frames, rate);
        }, audio.get());
    }
    // FIT_PICTURE_HASHES (offscreen): each frame's picture and each retrace's sound, hashed (HashLog).
    static std::unique_ptr<HashLog> hashes;
    if (const char* where = offscreen ? std::getenv("FIT_PICTURE_HASHES") : nullptr) hashes = std::make_unique<HashLog>(where);
    if (!audio && hashes)
        fit::set_audio_sink([](const int16_t* lr, size_t frames, unsigned, void*) { hashes->sound({lr, frames * 2}); }, nullptr);

    // The players' controls (controls.hpp), with each key's name looked up once (again when the menu changes them).
    // FIT_REPLAY (os.hpp): only the scripted input, sampled at each retrace on the guest's thread
    // (the same point of the game every run), at the game time then, as without it (see the top).
    fit::Controls controls;
    controls.look_up(settings, display.get());
    // FIT_REPLAY_RETRACES=n: the run ends at retrace n: the game stops there, every frame it
    // drew before is shown (and hashed), and the program exits (the same end every time).
    static std::atomic<bool> replay_ended{false};
    static const uint32_t replay_end = [] {
        return rt::env_integer<uint32_t>("FIT_REPLAY_RETRACES").value_or(0);
    }();
    if (fit::replay() || hashes)
        fit::g_on_retrace = [&controls, &settings](uint32_t retrace) {
            if (fit::replay()) controls.update(settings, nullptr, fit::frame_count() / 60.0);
            if (hashes) hashes->retrace(retrace);
            if (replay_end && retrace >= replay_end) {
                rt::log("FIT_REPLAY_RETRACES: retrace %u, the end", retrace);
                replay_ended.store(true, std::memory_order_release);
                for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));  // (the main thread exits)
            }
        };
    if (fit::replay()) rt::log("FIT_REPLAY: guest time, as fast as it runs; the scripted input sampled at each retrace");
    // The system's other ways of asking the program to end (quit_request.hpp: Ctrl+C, the console or the
    // session closing, signing out of Windows): from now, the main loop takes them as the window's close.
    qilin::host::take_quit_requests(!headless && !offscreen);
    if (!headless && !offscreen) qilin::host::watch_session_end();  // (after SDL has set the program's DPI awareness)
    fit::run_on_host_thread([](void*) { fit::start_game(); }, nullptr);

    const auto dump_root = offscreen ? rt::environment_path("FIT_DUMP") : std::filesystem::path{};
    std::filesystem::path dump;
    std::ofstream dump_index;
    if (!dump_root.empty()) {
        std::error_code error;
        dump = rt::open_frame_dump(dump_root, error);
        if (error) rt::fatal(nullptr, "cannot prepare capture folder %s: %s", qilin::utf8_path(dump_root).c_str(),
                             error.message().c_str());
        const auto index = dump / "frames.csv";
        dump_index.open(index, std::ios::app);
        if (!dump_index) rt::fatal(nullptr, "cannot open capture frame index %s", qilin::utf8_path(index).c_str());
        rt::log("writing frame dumps to %s", qilin::utf8_path(dump).c_str());
    }
    const uint64_t every = std::max<uint64_t>(1, rt::env_integer<uint64_t>("FIT_DUMP_EVERY").value_or(60));
    uint64_t sequence = 0, shown = 0;
    // The wait for a frame to draw ends at VI's next retrace too, which is then shown at once: a
    // retrace while the main thread waited showed its picture only when a frame came or the
    // wait's 4 ms ran out, so pictures reached the screen 0-5 ms after their retrace (as measured
    // in Punch-Out!! QilinRecomp, whose fights' 1% low went from 47 to 54-57 fps with this).
    static const uint64_t* vi_seen = nullptr;
    vi_seen = &sequence;
    const auto vi_ahead = +[] { return fit::xfb_sequence() != *vi_seen; };
    // Pictures between frames (interp.hpp): when the newest frame came, what VI shows, and the
    // clock for presents that nothing else paces. FIT_PRESENT_HZ stands in for a display's
    // refresh where there is none (--offscreen), for tests; FIT_DUMP_BURST: see the dump.
    const double present_hz_override = [] {
        const auto hz = rt::env_finite_real("FIT_PRESENT_HZ");
        return hz ? std::clamp(*hz, 1.0, 1000.0) : 0.0;
    }();
    const uint32_t dump_burst = [] {
        return static_cast<uint32_t>(std::clamp(rt::env_integer<int>("FIT_DUMP_BURST").value_or(1), 1, 16));
    }();
    const auto clock_ns = [] {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    };
    uint64_t next_present_ns = 0;
    fit::interp::BetweenClock beat;  // the moment of the game each picture between shows
    fit::interp::SeenAt seen_at;
    uint32_t vi_xfb = 0, vi_h = 0;
    bool was_between = false, was_unlimited = false;
    double shown_phase = 1.0;
    std::unique_ptr<fit::gx::Frame> waiting_frame;  // taken while waiting to present, drawn next pass
    std::vector<uint8_t> rgba;
    // F9's pictures (menu.hpp): the picture last shown, as the display was given it: the XFB's
    // image read back, or the frame drawn on the processor (rgba, until the next).
    const qilin::host::Image* shown_image = nullptr;
    uint32_t shown_w = 0, shown_h = 0;
    const auto give_pictures = [&] {
        if (!menu) return;
        menu->set_frame_source([&](std::vector<uint8_t>& out, uint32_t& width, uint32_t& height) {
            if (shown_image) {
                out = qilin::host::read_image(display->gpu(), *shown_image);
                width = shown_image->width, height = shown_image->height;
            } else {
                out = rgba, width = shown_w, height = shown_h;
            }
            return !out.empty() && out.size() == size_t{width} * height * 4;
        });
    };
    give_pictures();
    if (display) start_watchdog();
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    fit::Background background;  // the app in the background: its sound paused, and the game parked once its save is done
    bool closing_away = false;    // closed there (Android: swiped away): it ends once that is so
#endif
    [[maybe_unused]] bool end_now = false;  // (it is)
    std::deque<std::unique_ptr<fit::gx::Frame>> away_frames;  // the frames of a save finished in the background, to be drawn first
    const auto take_away = [&] {
        auto f = std::move(away_frames.front());
        away_frames.pop_front();
        return f;
    };
    // Put away, the app may be ended without another word (iPadOS, Android): the menu's changes and the log's last lines
    // are written before the system hears that it is ready for it, and iPadOS is asked for the time a save under way needs.
    const auto put_away_step = [&] {
#if defined(QILIN_IOS)
        qilin::host::ios::background_time(true);
#endif
        if (menu) menu->save_if_open();
        (void)rt::wait_for_files(std::chrono::seconds(1));
        rt::flush_log();
    };
    if (display) display->set_background_step(put_away_step);
    std::optional<std::chrono::steady_clock::time_point> power_deadline;  // (the power button pressed: see below)
    // The program ended over a game in the middle of a save (several calls; the game may be parked between them, by the
    // menu or pause_unfocused): the menu closes and the game runs on until it is done, `most` at the longest. Ended
    // there, the save was left half made. False: nothing to wait for.
    std::optional<std::chrono::steady_clock::time_point> save_deadline;
    const auto finish_save_first = [&](std::chrono::milliseconds most) {
        if (save_deadline || (display && display->in_background()) || !fit::save_under_way(std::chrono::milliseconds(500))) return false;
        rt::log("closing while the game is saving: it finishes first");
        if (menu && menu->is_active()) menu->close_now();
        save_deadline = std::chrono::steady_clock::now() + most;
        return true;
    };
    // A frame recorded before the device was lost, with the textures of then: it goes back undrawn.
    const auto of_lost_device = [](std::unique_ptr<fit::gx::Frame>& f) {
        if (f->textures_age == fit::gx::textures_age()) return false;
        fit::gx::recycle_frame(std::move(f));
        return true;
    };
    // While the window is moved or resized (Display::set_live_resize: Windows holds poll meanwhile),
    // the frames the game sends are drawn in order and what VI shows is presented, as a pass would:
    // the game, its pictures and its sound went on standing still for as long as the window was held.
    // Run from inside SDL's event pump, which no exception may cross: a lost device waits for the poll's end.
    const char* lost_while_held = nullptr;  // the device lost during it
    const std::function<void()> live_step = [&] {
        if (!display || !renderer || lost_while_held) return;
        g_main_passes.fetch_add(1, std::memory_order_relaxed);
        try {
            for (int live_k = 0; live_k < 2; ++live_k) {
                std::unique_ptr<fit::gx::Frame> live = waiting_frame ? std::move(waiting_frame) : fit::gx::next_frame(0);
                if (!live) break;
                if (of_lost_device(live)) continue;
                for (const auto& live_copy : live->copies)
                    if (live_copy.to_xfb)
                        xfb_widening[live_copy.dest & 0x1FFFFFFFu] = live->widening;
                if (was_between) {
                    beat.frame(live->ended_ns, fit::interp::kGameTickNs);
                    renderer->render_held(std::move(live));
                } else {
                    renderer->render(*live);
                    renderer->finished(std::move(live));
                }
            }
            uint32_t live_xfb = 0, live_w = 0, live_h = 0;
            if (fit::take_xfb(&sequence, 0, live_xfb, live_w, live_h)) vi_xfb = live_xfb, vi_h = live_h;
            if (const qilin::host::Image* live_image = vi_xfb ? renderer->xfb(vi_xfb) : nullptr) {
                renderer->set_shown(live_image);
                if (display->present_image(live_image->image, live_image->view, live_image->width, live_image->height, aspect_for(vi_xfb),
                                           vi_h ? vi_h : live_image->height / renderer_scale)) {
                    shown_image = live_image;
                    now_shown(aspect_for(vi_xfb));
                }
            }
        } catch (const qilin::host::DeviceLost& lost) {
            lost_while_held = lost.call;
        }
    };
    if (display && renderer) display->set_live_resize(live_step);
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
    qilin::host::SleepWatch sleep_watch;
    if (!headless && !offscreen) qilin::host::watch_screen_dark();
#endif
    [[maybe_unused]] bool picture_shown = false;  // one has been on the screen since the start
    [[maybe_unused]] bool focus_paused = false;  // pause_unfocused: the game parked while the window hasn't the focus
    int joined_pads = 0;        // the controllers that have played (Display::joined_pads), as of the last pass
    // The window as it's left (its size, place and whether maximized), for the next start (and one made
    // again after a lost device): looked at once a second, written with the settings (the menu's, or at the end below).
    const auto follow_window = [&] {
        int x = settings.window_x, y = settings.window_y;
        uint32_t w = settings.window_width, h = settings.window_height;
        bool maximized = settings.window_maximized;
        if (!display || !display->window_geometry(x, y, w, h, maximized)) return false;
        if (x == settings.window_x && y == settings.window_y && w == settings.window_width && h == settings.window_height &&
            maximized == settings.window_maximized)
            return false;
        settings.window_x = x, settings.window_y = y, settings.window_maximized = maximized;
        settings.window_width = std::clamp(w, 320u, 9999u), settings.window_height = std::clamp(h, 320u, 9999u);
        return true;
    };
    // The device lost while the game runs (the driver stopped or reset the GPU: a driver's fault or
    // update, a graphics card overheating, the PC woken from sleep). Any call that draws throws
    // host::DeviceLost on this thread, which ends the loop's pass; here a save under way is let finish,
    // the game is parked at its next retrace, everything that drew is made again on a new device, and
    // the game goes on. Its textures are decoded again and the kept vertices sent again, both from
    // memory, and so are the pictures the game copied from the EFB once, to show for long (the Miis' faces):
    // the renderer keeps those in the computer's memory (gx::keep_copy). What was only on the graphics card is
    // gone: such a picture made in the last second or so, or a very large one, is missing until the game copies
    // it again. While no card is there, the window waits for one. Lost again and again (kLosses in two
    // minutes): the player is told, and the program ends. (Billy Hatcher QilinRecomp's.)
    constexpr size_t kLosses = 3;
    std::vector<std::chrono::steady_clock::time_point> losses;
    uint32_t drawing_again_at = 0;  // the retrace it went on at
    const auto drop_frames = [] {
        while (auto f = fit::gx::next_frame(0)) fit::gx::recycle_frame(std::move(f));
    };
    const auto draw_again = [&](const char* call) {
        const auto now = std::chrono::steady_clock::now();
        std::erase_if(losses, [now](auto t) { return now - t > std::chrono::minutes(2); });
        losses.push_back(now);
        rt::log("%s: VK_ERROR_DEVICE_LOST: the graphics driver stopped or reset the GPU (%zu in the last two minutes)", call, losses.size());
        main_doing("starting to draw again after the graphics device was lost");
        qilin::host::throw_lost(false);  // (no second one is caught while what is left of the first is cleared)
        fit::gx::set_rendering(false);   // the game's frames are dropped, so nothing of it waits here
        fit::gx::recycle_frame(std::move(waiting_frame));
        while (!away_frames.empty()) fit::gx::recycle_frame(take_away());
        controls.release_all(display.get());
        // (A player who had paused finds the menu open over the game, not the game gone on without them.)
        const bool was_paused = menu && (menu->is_active());
        if (menu && menu->is_active()) menu->close_now();
        const auto pass_until = [&](std::chrono::seconds most, const auto& done) {
            const auto end = std::chrono::steady_clock::now() + most;
            while (!done() && std::chrono::steady_clock::now() < end) {
                drop_frames();
                g_main_passes.fetch_add(1, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        };
        pass_until(std::chrono::seconds(5), [] { return !fit::save_under_way(std::chrono::milliseconds(500)); });
        fit::request_background_pause(true);
        if (audio) audio->set_paused(true);
        pass_until(std::chrono::seconds(2), [] { return fit::game_parked(); });
        if (!fit::wait_for_saves(std::chrono::seconds(1))) rt::log("the game's save is still being written");
        drop_frames();
        [[maybe_unused]] const bool windowed = display && display->sdl_window();
        pipelines_of = nullptr;
        shown_image = nullptr;
        menu.reset();
        if (display) display->set_pipeline_cache(VK_NULL_HANDLE);
        renderer.reset();
        // The driver may be away for a while (being updated): the window waits for it, and can be closed.
        if (display && losses.size() < kLosses) {
            main_doing("waiting for a graphics card after the device was lost");
            unsigned told = 0;
            const auto waited = display->wait_for_card([&](unsigned none_yet) {
                drop_frames();
                g_main_passes.fetch_add(1, std::memory_order_relaxed);
                if (none_yet && !std::exchange(told, none_yet)) rt::log("no graphics card can be drawn with just now: the game waits until one can");
                return !qilin::host::quit_requested();
            });
            if (waited == qilin::host::Display::CardWait::Closed) {
                rt::log("closed, or asked to end, while waiting for the graphics driver");
                follow_window();
                (void)rt::wait_for_files(std::chrono::seconds(1));  // (an earlier save still queued isn't written over this one)
                if (!fit::save_settings(data, settings)) rt::log("the settings can't be saved");
                fit::before_exit();
                rt::flush_log();
                std::fflush(nullptr);
                std::_Exit(0);
            }
            if (waited == qilin::host::Display::CardWait::None) rt::log("no graphics card in 90 seconds");
        }
        follow_window();  // (the window is made again as large, where it was)
        if (display) display->leave_pads();  // (the players keep their controllers and places)
        display.reset();
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)  // (these show every fatal error already)
        // No device, or one lost as it is made: the end, by rt::fatal; the player sees why.
        if (windowed)
            rt::on_fatal([](const char* message) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, fit::game().title,
                                         (std::string("The graphics driver stopped, and the game can't go on drawing. Your saves are safe: start the "
                                                      "game again. If it keeps happening, update the graphics driver, or lower the internal "
                                                      "resolution in the settings.\n\n") + message).c_str(), nullptr);
            });
#endif
        if (losses.size() >= kLosses) {
            fit::before_exit();
            rt::fatal(nullptr, "the graphics device was lost %zu times in two minutes: the game ends here (saves are kept)", losses.size());
        }
        start_drawing(true);
        fit::gx::textures_lost();  // (after it, so that no frame bringing the textures anew is dropped before frames are taken again)
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
        rt::on_fatal(shown_fatal);
#endif
        give_pictures();
        display->set_live_resize(live_step);
        display->set_background_step(put_away_step);
        lost_while_held = nullptr;
        controls.look_up(settings, display.get());
        xfb_widening.clear();
        vi_xfb = 0;
        was_between = was_unlimited = false;
        beat.forget(), seen_at.forget(), next_present_ns = 0;
        drawing_again_at = fit::frame_count();
        if (audio && !focus_paused) audio->set_paused(false);
        fit::request_background_pause(false);
        if (menu && was_paused) menu->request_toggle();
        if (menu) menu->notify("The graphics driver stopped and was started again. The game goes on where it was.", 10000);
        rt::log("drawing again after the lost device, %.1f s later", std::chrono::duration<double>(std::chrono::steady_clock::now() - now).count());
        qilin::host::throw_lost(true);
    };
    // FIT_TEST_DEVICE_LOST=<seconds of game time>[,<seconds>...] (tests): there, the driver's answer to a frame is
    // taken for a lost device.
    std::deque<double> lose_at;
    if (const char* at = std::getenv("FIT_TEST_DEVICE_LOST"))
        for (char* end = nullptr; *at; at = *end == ',' ? end + 1 : end) {
            const double seconds = std::strtod(at, &end);
            if (end == at) break;
            lose_at.push_back(seconds);
        }
    if (display) qilin::host::throw_lost(true);
    for (;;) try {
        g_main_passes.fetch_add(1, std::memory_order_relaxed);
        main_doing("the window's events, input and settings");
        if (!lose_at.empty() && renderer && fit::frame_count() / 60.0 >= lose_at.front()) lose_at.pop_front(), renderer->lose_device();
        if (fit::g_mute_request.exchange(false, std::memory_order_relaxed)) {  // the player's own key or button for it
            settings.muted = !settings.muted;
            if (menu) menu->notify(settings.muted ? "Sound off." : "Sound on.", 2000);
            if (settings.save_allowed)
                qilin::rt::file_worker().post([settings_folder = data, settings_copy = settings] {
                    if (!fit::save_settings(settings_folder, settings_copy)) qilin::rt::log("the settings can't be saved");
                });
        }
        if (audio) audio->set_shape({settings.mono, settings.night_mode, settings.balance});
        if (audio) audio->set_volume(settings.volume, settings.muted || (settings.mute_unfocused && display && display->sdl_window() && !display->focused()));
        const auto keep_window = [&] {
            // (By the file worker, after any save the menu asked for first, which it would otherwise overwrite.)
            if (follow_window())
                qilin::rt::file_worker().post([settings_folder = data, settings_copy = settings] {
                    if (!fit::save_settings(settings_folder, settings_copy))
                        qilin::rt::log("settings: the window's size and place not kept for the next start");
                });
        };
        {
            static auto next_look = std::chrono::steady_clock::time_point{};
            if (const auto t = std::chrono::steady_clock::now(); display && t >= next_look) {
                next_look = t + std::chrono::seconds(1);
                follow_window();
            }
        }
        // The host asks another way (quit_request.hpp): it gives a program few seconds, so no power callback then.
        const bool asked = qilin::host::quit_requested();
        // Closing the window is the console's POWER button: the game's power callback (OSSetPowerCallback)
        // runs first, so it can finish a save and power off itself (OSShutdownSystem); after 3 s, or a second
        // close, or with no callback, the program closes as before.
        bool closing = display && !display->poll();
        if (lost_while_held) throw qilin::host::DeviceLost{lost_while_held};
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
        // The system is short of memory (Android asks at each way into the background too), and ends the apps that
        // hold the most: what is only kept for later goes back to it.
        if (display && display->take_low_memory()) {
            if (renderer) renderer->give_back_memory();
#if defined(QILIN_ANDROID)
            (void)mallopt(M_PURGE, 0);  // (what the game's own allocations left free)
#endif
        }
#endif
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
        // Swiped away while it is in the background (Android gives it some five seconds then): a save under way is let
        // finish, and the program ends (end_now, below).
        if (closing && display->in_background()) closing_away = true, closing = false;
        if (end_now) closing = true;
#endif
        const bool power_timed_out = power_deadline && std::chrono::steady_clock::now() >= *power_deadline;
        if (!asked && closing && !power_deadline && !end_now && !(menu && menu->is_open()) && fit::press_power_button()) {
            rt::log("window closed: the game's power-off handler runs first (3 s at most)");
            power_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        } else if ((asked || closing || power_timed_out) && !end_now && finish_save_first(asked ? std::chrono::milliseconds(2500) : std::chrono::milliseconds(5000))) {
            // (the game runs on; the passes below draw it)
        } else if (save_deadline ? end_now || std::chrono::steady_clock::now() >= *save_deadline || !fit::save_under_way(std::chrono::milliseconds(500))
                                 : asked || closing || power_timed_out) {
            keep_window();
            // (The menu's changes were lost when the window closed over it. Before it is hidden, which ends full screen.)
            if (menu) menu->save_if_open();
            put_window_away(display.get());
            rt::log(save_deadline ? "the game's save is done, or its time is up: closing" : asked ? "asked to end (Ctrl+C, the console or the session closing)" : power_timed_out ? "window closed (the game didn't power off in 3 s)" : "window closed");
            if (audio) audio->set_paused(true);  // (fades out rather than stopping in the middle of a waveform)
            if (menu) menu->finish_pending_capture();
            fit::before_exit();
            rt::flush_log();
            std::fflush(nullptr);
            std::_Exit(0);  // guest threads are parked on host threads: no static destructors
        }
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
        // The app in the background (the display saw it at its poll): its sound pauses, the controls let go and
        // nothing is drawn (the system allows no GPU work there). A save under way is let finish first, three
        // seconds at the most (background.hpp); then the game parks at its next retrace with its time stopped
        // (os.hpp). In front again, it goes on where it was (the display makes its images again at the next
        // present). The settings menu, if open, keeps its own pause.
        if (display) {
            const fit::Background::Act act = background.look(
                {display->in_background(), fit::save_under_way(std::chrono::milliseconds(500)), fit::game_parked(), SDL_GetTicks()});
            if (act.enter) {  // (the menu's changes are saved already: set_background_step)
                controls.release_all(display.get());
                if (audio) audio->set_paused(true);
            }
            if (act.go_on) rt::log("the app is in the background while the game is saving: it finishes first");
            if (act.park) fit::request_background_pause(true);
            if (act.finish) {
                if (!fit::wait_for_saves(std::chrono::seconds(1))) rt::log("in the background: the game's save is still being written");
                if (renderer) renderer->save_now();  // (the pipelines made since the cache was last written)
                rt::flush_log();
            }
#if defined(QILIN_IOS)
            // (Also with the app gone and back within one poll, which nothing here saw.)
            if (act.over || !display->in_background()) qilin::host::ios::background_time(false);
#endif
            if (act.back) {
                fit::request_background_pause(false);
                if (audio && !focus_paused) audio->set_paused(false);
            }
            if (power_deadline && display->in_background()) closing_away = true;  // (that end would wait for a game that is parked)
            if (closing_away && !background.going_on()) end_now = true;  // (at the next pass, above)
            if (display->in_background()) {
                // The save's frames are taken, as the game waits once two are queued, and drawn on the
                // way back: textures and copies later frames use come with them.
                if (!away_frames.empty() || background.going_on())
                    while (auto f = fit::gx::next_frame(0)) away_frames.push_back(std::move(f));
                SDL_Delay(background.going_on() ? 5 : 50);  // the system suspends the app meanwhile: this only runs on the way in and out
                continue;
            }
        }
#endif
        // A controller that was playing unplugged (its battery, a cable): the settings menu opens over
        // the paused game, as a console stops for a Wii Remote that goes, rather than the exercise going
        // on without the player ([controls] pause_on_disconnect).
        if (display && menu) {
            const int joined = display->joined_pads();
            if (joined < joined_pads && settings.pause_on_disconnect && !menu->is_active() && !fit::replay()) {
                rt::log("a controller that was playing was disconnected: the settings menu opens (pause_on_disconnect)");
                menu->request_toggle();
                menu->notify("A controller was disconnected: the game is paused. Connect it again, then close this menu (Esc).");
            }
            joined_pads = joined;
        }
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
        // The computer slept (a laptop's lid), or its screens went dark, which on many laptops comes well before
        // the sleep: the player isn't thrown back into the exercise ([controls] pause_asleep). (A phone or tablet
        // that slept had the app in the background, where the game is paused already.)
        {
            const bool slept = sleep_watch.woke(qilin::host::slept_ms()), dark = qilin::host::take_screen_dark();
            if ((slept || dark) && display && menu && settings.pause_asleep && !menu->is_active() && !fit::replay()) {
                rt::log("%s: the settings menu opens (pause_asleep)", slept ? "the computer slept" : "the screens went dark");
                menu->request_toggle();
                menu->notify(slept ? "The computer slept: the game is paused. Close this menu (Esc) to go on."
                                   : "The screen was off: the game is paused. Close this menu (Esc) to go on.");
            }
        }
#endif
        // Full screen as last left (F11, Alt+Enter), kept for the next start.
        if (display && display->take_fullscreen_changed() && display->fullscreen() != settings.fullscreen) {
            settings.fullscreen = display->fullscreen();
            // (By the file worker: its sync held up this thread, which presents.)
            qilin::rt::file_worker().post([settings_folder = data, settings_copy = settings] {
                if (!fit::save_settings(settings_folder, settings_copy)) qilin::rt::log("the settings can't be saved");
            });
        }
        if (menu) {
#if defined(QILIN_ANDROID)
            if (fit::android_touch::take_menu_request()) menu->request_toggle();  // (the app's Settings button)
#endif
            menu->tick();
            // A save that couldn't be written (nand.cpp): on screen, with what to do about it.
            if (const std::string warning = fit::take_save_warning(); !warning.empty()) menu->notify(warning, 30000);
            // (Said again after a later notice took its place: nothing else tells why the game stands still.)
            if (static bool away = false; fit::disc_folder_away() != away || (away && !menu->notice_up())) {
                away = fit::disc_folder_away();
                if (away) menu->notify("The game's files can't be reached (a drive or network that went away?). The game waits for them.", 24u * 3600 * 1000);
                else menu->notify("The game's files are back.", 3000);
            }
#if defined(QILIN_ANDROID)
            // The open menu has every touch: the overlay hides, and holds nothing for the game.
            fit::android_touch::update_ui(menu->is_active(), menu->is_active());
#endif
            if (menu->quit_requested() && !save_deadline && !finish_save_first(std::chrono::milliseconds(5000))) {
                keep_window();
                put_window_away(display.get());
                rt::log("quit from the settings menu");
                if (audio) audio->set_paused(true);  // (faded out)
                if (menu) menu->finish_pending_capture();
                fit::before_exit();
                rt::flush_log();
                std::fflush(nullptr);
                std::_Exit(0);
            }
            if (menu->take_controls_changed()) controls.look_up(settings, display.get());
            if (menu->take_reload_textures()) apply_texture_packs(true);  // (read now; drawn from once the menu closes)
            qilin::host::rest_screen(menu->is_open() || focus_paused);  // (the game and its sound wait: the screen may go off)
            // (New shaders are written out as the menu opens: the game waits then, and nothing in play has to.)
            if (static bool open = false; std::exchange(open, menu->is_open()) != menu->is_open() && menu->is_open()) renderer->save_soon();
            if (menu->is_open()) {  // the game is parked: the last picture, with the menu over it
                controls.release_all(display.get());
                display->present_again();
                if (menu->resting()) display->rest(120);
                else if (!settings.vsync) SDL_Delay(8);  // without vsync the menu needn't spin
                continue;
            }
        }
#if !defined(QILIN_IOS)  // (iPadOS: out of the front is the background, above)
        // [display] pause_unfocused: another window (Android: another app) has the focus, the game parks (its time stopped,
        // its sound paused) as for the menu, the last picture kept on screen; back when it has the
        // focus again (the controls held then are let go first), or when the program ends (closed from the taskbar):
        // parked, the game could neither finish its save nor power off.
        if (display && display->sdl_window()) {
            // (Not before the first picture: it would stand on a black screen, with nothing to say why.)
            const bool away = settings.pause_unfocused && !display->focused() && !power_deadline && !save_deadline && !fit::replay() &&
                              (focus_paused || picture_shown);
            if (away != focus_paused) {
                focus_paused = away;
                fit::request_focus_pause(away);
                if (audio) audio->set_paused(away);
#if defined(QILIN_ANDROID)
                if (menu) menu->pause_note(away ? "Paused: another app is in front. Touch the picture to go on." : "");
#else
                if (menu) menu->pause_note(away ? "Paused: another window is in front." : "");
#endif
                rt::log(away ? "the window lost the focus: the game is paused (pause_unfocused)" : "the window has the focus: the game goes on");
            }
            if (focus_paused) {
                controls.release_all(display.get());
                if (!menu || !menu->is_open()) {
                    display->present_again();
                    display->rest(250);  // (a still picture: at once when something comes)
                    continue;
                }
            }
        }
#endif
        if (renderer) renderer->set_anisotropy(settings.anisotropy);  // the menu's, once it's closed (unchanged: nothing to do)
        fit::enhance::set_draw_distance(settings.draw_distance);
        if (renderer) renderer->set_lod_bias(float(settings.lod_bias) / 4.0f);
        if (renderer) renderer->set_true_color(settings.true_color);
        if (renderer) renderer->set_msaa(settings.msaa);  // (applied at the next frame's start, when changed)
        if (renderer) renderer->set_fsr3(settings.fsr3, settings.fsr3_frame_generation, float(settings.sharpness) / 100.0f);
        apply_texture_packs();
        if (display) {  // the picture's shape and the HUD's place, as they are now (auto: the window's own)
            int ww = 0, wh = 0;
            if (auto* w = static_cast<SDL_Window*>(display->sdl_window())) SDL_GetWindowSizeInPixels(w, &ww, &wh);
            fit::enhance::set_aspect(fit::aspect_ratio(settings, wh > 0 ? float(ww) / float(wh) : console_shape, console_shape), console_shape, settings.hud);
            fit::enhance::set_hud_insets(settings);
        }
        fit::g_speakers_on = settings.speaker;  // (read by the guest's sound thread: a bool, set from here alone)
        // The players' Wii Remotes (without a display, --headless: the scripted presses and pointer alone).
        if (!fit::replay()) controls.update(settings, display.get(), fit::frame_count() / 60.0);  // (game time: see the top)
        if (!renderer) {  // headless: nothing shows the frames, so they're only waited for, not converted
            if (replay_ended.load(std::memory_order_acquire)) {  // FIT_REPLAY_RETRACES: nothing left to show, so out (it went on for ever)
                fit::before_exit();
                rt::flush_log();
                std::fflush(nullptr);
                std::_Exit(0);
            }
            if (audio) report_timing(nullptr, nullptr, audio.get());  // (FIT_AUDIO: the sound queue's numbers)
            uint32_t xfb, w, h;
            fit::take_xfb(&sequence, 10, xfb, w, h);
            continue;
        }
        // FIT_SPECIALIZE_FROM=<seconds of game time>: the ubershader until
        // then (for comparing the two on the same scene).
        static const double specialize_from = [] {
            return rt::env_finite_real("FIT_SPECIALIZE_FROM").value_or(-1.0);
        }();
        if (specialize_from >= 0) renderer->set_specialization(fit::frame_count() / 60.0 >= specialize_from);
        // The frame rate (interp.hpp): the game's own, or pictures between its frames at the
        // display's rate (or as fast as they draw, without vsync). The display's refresh as last
        // looked at (below), or FIT_PRESENT_HZ's stand-in.
        const double display_hz = present_hz_override > 0 ? present_hz_override : fit::g_display_hz.load(std::memory_order_relaxed);
        // A number of the player's own (custom) is the rate pictures are made at instead; with vsync no more
        // than the display's, whose refresh the presents then wait for, so the phases step by that.
        const bool vsync_now = display->sdl_window() && display->picture().vsync;
        const double own_hz = double(settings.frame_rate_hz);
        // (Less what the graphics card can't do: one in so many of them, gpu_load.hpp.)
        const unsigned share = g_gpu_load.share();
        const double present_hz = (settings.frame_rate != fit::FrameRate::custom ? display_hz
                                  : vsync_now && display_hz > 0 && own_hz > display_hz + 0.5 ? display_hz : own_hz) / share;
        const bool spared = g_gpu_load.off() || fit::phone::fewer_pictures(fit::phone::hot(), fit::phone::saving(), present_hz, 60.0);
        // (Below the display's: the present waits for the clock as well as for the display.)
        const bool by_clock = (settings.frame_rate == fit::FrameRate::custom || (settings.frame_rate == fit::FrameRate::display && share > 1)) && !(display_hz > 0 && present_hz > display_hz - 0.5);
        if (fit::interp::supported()) fit::interp::set_frame_rate(settings.frame_rate, present_hz);
        // (At the display's rate on a display no faster than the game there is nothing to put
        // between: the frames as they come, with no tick of latency added.)
        const bool between = !fit::replay() && !spared && fit::interp::between_frames() && (fit::interp::unlimited() || present_hz > 60.5);
        if (between != was_between) {
            renderer->discard_held();
            beat.forget(), seen_at.forget(), next_present_ns = 0;
            rt::log(between ? "frame rate: pictures between the game's frames (%s)" : "frame rate: the game's own%s",
                    !between ? "" : fit::interp::unlimited() ? "unlimited, no vsync"
                              : fit::interp::custom()  ? "a number of the player's own"
                                                       : "the display's refresh rate");
            was_between = between;
        }
        if (display->sdl_window() && fit::interp::unlimited() && display->picture().vsync) {  // unlimited presents without waiting for the retrace
            qilin::host::Picture p = display->picture();
            p.vsync = false;
            display->set_picture(p);
            was_unlimited = true;
        } else if (!fit::interp::unlimited() && was_unlimited) {  // and back to the settings' own
            display->set_picture(fit::picture_of(settings));
            was_unlimited = false;
        }
        bool frame_came = false;
        const uint64_t looked_ns = clock_ns();
        // Draw what the guest recorded, then show what VI shows.
        main_doing("drawing a frame of the game (the graphics card, or a pipeline new to this run)");
        for (int i = 0; i < 2; ++i)  // what's queued (two at most), then on to showing
            if (auto f = waiting_frame ? std::move(waiting_frame) : !away_frames.empty() ? take_away() : fit::gx::next_frame(between ? 0 : i == 0 ? 4 : 0, vi_ahead)) {
                if (of_lost_device(f)) continue;
                for (const auto& c : f->copies)
                    if (c.to_xfb) xfb_widening[c.dest & 0x1FFFFFFFu] = f->widening;
                if (between) {  // drawn as ever, and kept: the pictures until the next one are blended towards it
                    if (f->captured) rt::log("FIT_DFF: no picture of the captured frame while pictures between frames are on (frame_rate)");
                    beat.frame(f->ended_ns, fit::interp::kGameTickNs);
                    renderer->render_held(std::move(f));
                    frame_came = true;
                    continue;
                }
                renderer->render(*f);
                if (hashes && display) {  // FIT_PICTURE_HASHES: each frame's own picture (its last copy to an XFB)
                    const fit::gx::Copy* last = nullptr;
                    for (const auto& c : f->copies)
                        if (c.to_xfb) last = &c;
                    if (const qilin::host::Image* x = last ? renderer->xfb(last->dest) : nullptr) {
                        renderer->set_shown(x);
                        display->present_image(x->image, x->view, x->width, x->height, aspect_for(last->dest), x->height / renderer_scale);
                        hashes->picture(f->retrace, f->serial, display->read_back());
                    }
                }
                if (f->captured && display) {  // FIT_DFF: our picture of the captured frame, beside it
                    for (const auto& c : f->copies)
                        if (const qilin::host::Image* x = c.to_xfb ? renderer->xfb(c.dest) : nullptr) {
                            renderer->set_shown(x);
                            display->present_image(x->image, x->view, x->width, x->height, aspect_for(c.dest), x->height / renderer_scale);
                            const std::vector<uint8_t> px = display->read_back();
                            std::string name = qilin::utf8_path(rt::environment_path("FIT_DFF"));
                            name = name.substr(0, name.rfind('@')) + ".ppm";
                            if (rt::write_ppm(qilin::native_path(name), px, 1280, 720, 1280, 720))
                                rt::log("FIT_DFF: our picture of the frame: %s", name.c_str());
                            else
                                rt::log("FIT_DFF: can't write %s", name.c_str());
                        }
                }
                renderer->finished(std::move(f));  // (kept for FSR 3's motion, else back to the recorder)
            }
            else break;
        if (replay_ended.load(std::memory_order_acquire)) {  // the frames drawn before the end, then out
            if ((waiting_frame = fit::gx::next_frame(500))) continue;
            rt::log("FIT_REPLAY_RETRACES: every frame shown");
            if (menu) menu->finish_pending_capture();
            fit::before_exit();
            rt::flush_log();
            std::fflush(nullptr);
            std::_Exit(0);
        }
        // Every second: the retrace rate follows the display (it may have moved, or changed mode).
        if (display) {
            static auto next_match = std::chrono::steady_clock::time_point{};
            static bool eased = false;  // (a hot phone, or its battery mode)
            if (const auto t = std::chrono::steady_clock::now(); t >= next_match) {
                next_match = t + std::chrono::seconds(1);
                (void)fit::phone::look();
                if (const bool now_spared = fit::phone::hot() || fit::phone::saving(); now_spared != eased) {
                    eased = now_spared;
                    rt::log("the device %s", eased ? "is hot or saves its battery: fewer pictures between the game's frames, for now" : "has cooled down");
                }
#if defined(QILIN_ANDROID)
                wish_refresh(settings.frame_rate != fit::FrameRate::original,
                             settings.frame_rate == fit::FrameRate::custom ? double(settings.frame_rate_hz) : 0.0, 60);
#endif
                match_retrace_to_display(*display);
            }
        }
        // Every second: where a frame's time goes, for the F3 readout; every
        // 5 s, the log has it with how evenly frames reached the screen.
        if (display) report_timing(display.get(), menu.get(), audio.get(), renderer.get(), &settings);
        uint32_t xfb, w, h;
        const bool vi_new = fit::take_xfb(&sequence, 0, xfb, w, h);
        if (vi_new) vi_xfb = xfb, vi_h = h;
        // Pictures between frames (Mario Kart's pacing): one a pass, each at the phase of the
        // moment it will be seen, from the frame before (just above 0) to the newest (1, a tick
        // after it came). Not while VI shows nothing or before a frame is held: then, and at the
        // game's own rate, the path below, which shows each frame as VI shows it and nothing else.
        const fit::gx::Frame* newest = between ? renderer->held() : nullptr;
        bool presented = false;
        main_doing("showing the picture (presenting to the display)");
        if (newest && vi_xfb) {
            const bool vsynced = display->sdl_window() && display->picture().vsync;
            uint64_t now = clock_ns(), seen = now;
            if (fit::interp::unlimited()) {
                // as fast as they draw
            } else if (vsynced && !by_clock) {
                // The present itself waits for the display; the picture is seen at the next vblank.
                uint64_t vblank = 0, period = 0;
                // The first vblank from now: DWM's may be one still ahead (priority.cpp), which is that one
                // itself, not a refresh after it (that put every picture's phase a whole refresh late).
                if (window_vblank(vblank, period))
                    seen = seen_at(now >= vblank ? vblank + ((now - vblank) / period + 1) * period : vblank - (vblank - now) / period * period, period);
            } else {
                // No vsync, no window, or fewer than the display's: a clock at that rate (60 if it isn't known).
                const uint64_t period = static_cast<uint64_t>(1e9 / (present_hz > 0 ? present_hz : 60.0));
                if (next_present_ns == 0 || now > next_present_ns + 4 * period) next_present_ns = now;  // the start, or after a stall
                // Until the present: a frame that comes meanwhile is drawn at once (the pass
                // again, the present still at its time). That wait may end half a millisecond late.
                if (now + 1'500'000 < next_present_ns && (waiting_frame = fit::gx::next_frame(unsigned((next_present_ns - now - 500'000) / 1'000'000)))) continue;
                now = clock_ns();
                if (now < next_present_ns) qilin::rt::sleep_until(std::chrono::steady_clock::time_point(std::chrono::nanoseconds(next_present_ns)));
                seen = next_present_ns;
                next_present_ns += period;
                // (With vsync, a clocked present is seen at the vblank after it.)
                uint64_t vblank = 0, refresh = 0;
                if (vsynced && fit::display_vblank(vblank, refresh) && refresh) {
                    seen = seen >= vblank ? vblank + ((seen - vblank) / refresh + 1) * refresh : vblank - (vblank - seen) / refresh * refresh;
                    if (fit::interp::whole_refreshes(fit::g_display_hz.load(std::memory_order_relaxed), present_hz))
                        next_present_ns = fit::interp::off_the_vblank(next_present_ns, vblank, refresh);
                }
            }
            const double phase = std::max(beat.phase(std::min(looked_ns, seen), seen, fit::interp::kGameTickNs, fit::interp::steps()), 1.0 / 64.0);
            const qilin::host::Image* x = phase < 1.0 ? renderer->render_between(float(phase)) : nullptr;
            float picture_aspect = console_shape * newest->widening;
            if (!x) {  // the newest frame itself (its phase has come, or it can't be blended): its own picture
                uint32_t at = vi_xfb;
                for (const auto& c : newest->copies)
                    if (c.to_xfb) at = c.dest;
                x = renderer->xfb(at);
                if (!x) x = renderer->xfb(vi_xfb), picture_aspect = aspect_for(vi_xfb);
                shown_phase = 1.0;
            } else {
                shown_phase = phase;
            }
            if (!x) continue;  // (no picture of it yet)
            renderer->set_shown(x);  // (kept for the menu: renderer.hpp)
            presented = display->present_image(x->image, x->view, x->width, x->height, picture_aspect, vi_h ? vi_h : x->height / renderer_scale);
            if (presented) now_shown(picture_aspect);
            if (presented && std::exchange(starting, false)) {
                std::error_code ec;
                std::filesystem::remove(starting_file, ec);
            }
            shown_image = x;
            if (menu && presented) menu->frame_shown();  // (F9: a capture takes it)
            if (presented && frame_came) steer_to_vblank();
        } else {
            if (!vi_new) {
                if (between) std::this_thread::sleep_for(std::chrono::milliseconds(1));  // (frames aren't waited for above)
                continue;
            }
            shown_phase = 1.0;
            if (const qilin::host::Image* x = xfb ? renderer->xfb(xfb) : nullptr) {
                renderer->set_shown(x);  // (kept for the menu: renderer.hpp)
                presented = display->present_image(x->image, x->view, x->width, x->height, aspect_for(xfb), h);
                if (presented) now_shown(aspect_for(xfb));
                if (presented && std::exchange(starting, false)) {
                    std::error_code ec;
                    std::filesystem::remove(starting_file, ec);
                }
                shown_image = x;
                if (menu && presented) menu->frame_shown();  // (F9: a capture takes it)
                if (presented) steer_to_vblank();
            } else {
                // (Just after a lost device: this frame buffer's picture isn't drawn again yet, and memory has none of it.)
                if (!losses.empty() && fit::frame_count() - drawing_again_at < 60) continue;
                uint64_t s2 = sequence - 1;
                if (fit::take_frame(&s2, 0, rgba, w, h)) {
                    if (renderer) renderer->set_shown(nullptr);
                    presented = display->present(w, h, rgba.data(), console_shape, h);
                    if (presented) now_shown(console_shape);
                    shown_image = nullptr, shown_w = w, shown_h = h;
                    if (menu && presented) menu->frame_shown();  // (F9: a capture takes it)
                }
            }
        }
        main_doing("between two pictures");
        if (presented) picture_shown = true;
        if (presented && !dump.empty() && ++shown % every == 0) {
            const auto write = [&](const char* name, const std::vector<uint8_t>& px, double phase) {
                const auto path = dump / name;
                if (!rt::write_ppm(path, px, 1280, 720, 1280, 720))
                    rt::fatal(nullptr, "cannot write capture frame %s", qilin::utf8_path(path).c_str());
                dump_index << name << ',' << sequence << '\n';
                dump_index.flush();
                if (!dump_index) rt::fatal(nullptr, "capture frame index write failed");
                rt::log("dumped %s at %.1f s of game time (phase %.3f)", name, fit::frame_count() / 60.0, phase);
            };
            char name[80];
            std::snprintf(name, sizeof name, "frame%05llu.ppm", static_cast<unsigned long long>(shown / every));
            write(name, display->read_back(), shown_phase);
            // FIT_DUMP_BURST=n, with pictures between frames: the same two frames at phases 1/n
            // to n/n as well (whatever the clock says), for comparing a picture between with its
            // neighbours: frame00012_1of4.ppm ... The last is the newest frame itself. (Mario Kart's.)
            if (const fit::gx::Frame* kept = between && dump_burst > 1 && vi_xfb ? renderer->held() : nullptr) {
                for (uint32_t k = 1; k <= dump_burst; ++k) {
                    const double phase = double(k) / double(dump_burst);
                    const qilin::host::Image* x = k < dump_burst ? renderer->render_between(float(phase)) : nullptr;
                    const bool blended = x != nullptr;
                    if (!x) {
                        uint32_t at = vi_xfb;
                        for (const auto& c : kept->copies)
                            if (c.to_xfb) at = c.dest;
                        x = renderer->xfb(at);
                    }
                    if (!x) break;
                    renderer->set_shown(x);
                    if (!display->present_image(x->image, x->view, x->width, x->height, console_shape * kept->widening,
                                                vi_h ? vi_h : x->height / renderer_scale)) continue;
                    std::snprintf(name, sizeof name, "frame%05llu_%uof%u%s.ppm", static_cast<unsigned long long>(shown / every), k,
                                  dump_burst, blended || k == dump_burst ? "" : "_unblended");
                    write(name, display->read_back(), phase);
                }
            }
        }
    } catch (const qilin::host::DeviceLost& lost) {
        draw_again(lost.call);
    }
}

#if defined(QILIN_IOS)
namespace {
namespace fs = std::filesystem;

// The game's data on iPadOS. There's no command line: it's the one extracted
// disc in the app's Documents, where the Mac app's "Play on iPad" copies the
// folder the player chose (as Documents/<its name>/...) and the Files app
// shows it (On My iPad, the game's name). A folder is one if `qilin identify` would
// take it: sys/main.dol in it. Also taken: the folder of a disc's partitions
// (DATA/sys/main.dol inside: Dolphin's "Extract Entire Disc" makes one), and
// the disc's own sys and files copied straight into Documents. Names
// starting with a dot (the Mac's "._" files) are skipped. None, more than
// one, or one without the rest of the disc: a message saying what to do,
// and "Check again". Empty in the self test.
fs::path disc_folder_in(const fs::path& dir) {
    std::error_code ec;
    if (fs::is_regular_file(dir / "sys" / "main.dol", ec)) return dir;
    if (fs::is_regular_file(dir / "DATA" / "sys" / "main.dol", ec)) return dir / "DATA";
    return {};
}

std::string disc_in_documents() {
    const fs::path documents = qilin::host::ios::documents();
    for (;;) {
        std::vector<fs::path> found;
        std::error_code ec;
        if (const fs::path here = disc_folder_in(documents); !here.empty()) found.push_back(here);
        for (fs::directory_iterator it(documents, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = qilin::utf8_path(it->path().filename());
            if (name.empty() || name[0] == '.' || name == "sys" || name == "files" || name == "root" || name == "DATA") continue;
            std::error_code type_ec;
            if (!it->is_directory(type_ec)) continue;
            if (const fs::path disc = disc_folder_in(it->path()); !disc.empty()) found.push_back(disc);
        }
        std::sort(found.begin(), found.end());
        const auto shown = [&](const fs::path& p) {
            const fs::path rel = p.lexically_relative(documents);
            return rel.empty() || rel == "." ? std::string("the app's own folder") : qilin::utf8_path(rel);
        };
        std::string title, text;
        const fit::Game& g = fit::game();
        const std::string app = std::string("On My iPad, ") + g.title;
        if (found.size() == 1) {
            const fs::path& disc = found[0];
            std::error_code e1, e2, e3;
            if (fs::is_regular_file(disc / "sys" / "boot.bin", e1) && fs::is_regular_file(disc / "sys" / "fst.bin", e2) &&
                fs::is_directory(qilin::disc_assets(disc), e3))
                return qilin::utf8_path(disc);
            title = "The disc isn't all there";
            text = shown(disc) + " has the game's main.dol but not the rest of the disc (sys/boot.bin, sys/fst.bin and files). Copy "
                   "the whole folder you extracted the disc into (the Files app: " + app + "; a copy may still be on its "
                   "way), then press Check again.";
        } else if (found.empty()) {
            title = "No game data";
            text = std::string("No extracted disc here yet. ") + g.title + " is built from your own disc (" + g.region + ", " + g.id +
                   ", revision " + std::to_string(g.revision) + "): the folder you extracted it into with Dolphin, the one holding sys "
                   "and files, goes in this app's folder. The Mac app's \"Play on iPad\" copies it there; or use the Files app (" + app +
                   "). Then press Check again.";
        } else {
            title = "More than one disc";
            text = "There's more than one extracted disc in this app's folder:";
            for (const fs::path& f : found) text += " " + shown(f) + ",";
            text.back() = '.';
            text += " Leave only one there (the Files app: " + app + "), then press Check again.";
        }
        if (qilin::host::ios::self_test()) {
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: no game data: %s\n", text.c_str());
            return {};
        }
        if (!qilin::host::ios::ask(title.c_str(), text.c_str(), "Check again", "Quit")) {
            std::fflush(nullptr);
            std::_Exit(0);
        }
    }
}

std::string g_program, g_disc;
char* g_args[3];

}  // namespace

int main(int argc, char** argv) {
    qilin::host::set_app(fit::game().exe, fit::game().title);
    static const std::string log_name = std::string(fit::game().exe) + ".log", old_log_name = std::string(fit::game().exe) + ".old.log";
    qilin::host::ios::start(log_name.c_str(), old_log_name.c_str());
    qilin::rt::on_fatal(qilin::host::ios::show_fatal);
    g_disc = disc_in_documents();
    if (qilin::host::ios::self_test()) {
        // What the game needs of the system before its window: the guest's
        // 4 GB of address space (rt::init's), MEM1 and MEM2 backed in it.
        qilin::rt::GuestMemory memory;
        if (memory.reserve() && memory.commit(0x80000000u, 24u << 20) && memory.commit(0x90000000u, 64u << 20))
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: guest memory: 4 GB reserved, MEM1 and MEM2 backed\n");
        else
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: guest memory: can't reserve 4 GB of address space\n");
        qilin::host::ios::self_test_display();
    }
    g_program = argc > 0 && argv[0] ? argv[0] : fit::game().exe;
    g_args[0] = g_program.data(), g_args[1] = g_disc.data(), g_args[2] = nullptr;
    // On a stack as large as Windows gives the desktop game (iOS gives the
    // main thread 1 MB): the renderer, the menu and MoltenVK's shader
    // translation run there.
    return qilin::host::ios::run_on_big_stack([](void*) {
        try {
            return run(2, g_args);
        } catch (const std::exception& e) {  // nothing may be thrown past the stack's switch
            qilin::rt::fatal(nullptr, "%s", e.what());
        } catch (...) {
            qilin::rt::fatal(nullptr, "an exception nobody caught");
        }
    }, nullptr, 16u << 20);
}
#endif

#if defined(QILIN_ANDROID)
// Android: GameActivity (tools/player-kit/android) passes the extracted disc's
// folder, which its launcher copied into the app's files. The game in
// landscape; the main loop's own pause in the background (SDL's would block
// this thread inside its event poll); a touch is the mouse too (the pointer,
// and the settings menu's clicks); a fatal error in a dialog before the app
// closes. Android starts this on a thread with a small stack: the game runs on
// one of 16 MB, as Windows gives the desktop game, with SDL's video started
// there (its window and Vulkan surface stay on that thread).
int main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    qilin::rt::on_fatal([](const char* message) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, fit::game().title, message, nullptr); });
    struct Start {
        int argc;
        char** argv;
        int result;
    } start{argc, argv, 1};
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) qilin::rt::fatal(nullptr, "can't set up the game's thread");
    const int sized = pthread_attr_setstacksize(&attr, 16u << 20);
    pthread_t thread;
    const int created = sized == 0 ? pthread_create(&thread, &attr, [](void* arg) -> void* {
        auto& s = *static_cast<Start*>(arg);
        try {
            if (!SDL_Init(SDL_INIT_VIDEO)) qilin::rt::fatal(nullptr, "SDL can't start: %s", SDL_GetError());
            s.result = run(s.argc, s.argv);
        } catch (const std::exception& e) {
            qilin::rt::fatal(nullptr, "%s", e.what());
        } catch (...) {
            qilin::rt::fatal(nullptr, "an exception nobody caught");
        }
        return nullptr;
    }, &start) : sized;
    pthread_attr_destroy(&attr);
    if (created != 0) qilin::rt::fatal(nullptr, "can't start the game's thread (error %d)", created);
    if (pthread_join(thread, nullptr) != 0) qilin::rt::fatal(nullptr, "can't wait for the game's thread");
    return start.result;
}
#endif
