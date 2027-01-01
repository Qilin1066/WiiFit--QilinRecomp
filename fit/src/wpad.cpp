// The Wii Remote library's replacements (revolution/wpad): up to four Wii
// Remotes, one for each player (input.hpp, controls.cpp), reporting what a
// real one does 200 times a second: its buttons, its accelerometer's counts,
// what its camera sees of the sensor bar, a Nunchuk's stick, buttons and
// accelerometer, and in Wii Sports Resort a Wii MotionPlus's gyroscope, all
// from one moving pose (motion.hpp), so they agree as a real remote's do.
// KPAD (and Resort's KMPLS), lifted, work out the pointer, the twist and the
// motion from that raw data as on the console.
//
// WPAD itself (the Bluetooth link, the HID reports, the extension and
// MotionPlus handshakes, the speaker's stream) is replaced whole: each
// function the rest of the program calls is here, for each game's build. Wii
// Sports and Wii Play link the same 2007 build (Wii Play's sits 0x5C8 further
// on); Wii Sports Resort links 2009's, whose structures add MotionPlus.
//
// The Wii Balance Board (board.hpp) is channel 3's device while one is
// there: WPAD device type 3, its four load sensors in WPADRead's
// WPADBLStatus, and its extension memory (the calibration) through
// WPADGetBLReg and WPADGetBLCalibration, simulated or a real board's.
//
// Each sample is made just before the sampling callback that KPAD installs
// runs, so every one KPAD reads is new (a swing's peak isn't lost to a
// catch-up). The connect and extension callbacks run as the Bluetooth stack's
// interrupts would: a remote connects as soon as a callback is set on its
// channel and its player is there, with its Nunchuk (if any) after.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

#include "board.hpp"
#include "boot.hpp"
#include "game.hpp"
#include "hud.hpp"
#include "input.hpp"
#include "motion.hpp"
#include "os.hpp"
#include "sc.hpp"
#include "sdk.hpp"
#include "speaker.hpp"

namespace fit {
namespace rt = qilin::rt;
using rt::Cpu;
namespace m = motion;

namespace {

// WPAD's numbers (wpad.h).
constexpr uint32_t kErrNone = 0, kErrNoController = 0xFFFFFFFFu, kErrBusy = 0xFFFFFFFEu, kErrInvalid = 0xFFFFFFFCu;
enum : uint8_t {
    kDevCore = 0, kDevNunchuk = 1, kDevMotionPlus = 5, kDevMotionPlusNunchuk = 6, kDevMotionPlusClassic = 7,
    kDevNotFound = 253, kDevInitializing = 255,
};
constexpr uint32_t kStateSetup = 3;
constexpr uint16_t kButtonZ = 0x2000, kButtonC = 0x4000;
// MotionPlus's modes (WPADiControlMpls) and its status byte.
constexpr uint8_t kMplsOff = 0, kMplsAlone = 4, kMplsNunchuk = 5, kMplsClassic = 7, kMplsCheck = 0x80;
constexpr uint64_t kMplsCompletionQueued = UINT64_MAX;
constexpr uint64_t kSampleTicks = kTimerHz / 200;  // the remote reports at 200 Hz
constexpr uint64_t kQueuedSamples = 8;  // At most 40 ms of reports await guest interrupt delivery.
constexpr RealSample kStillRemote{{0, 0, 1}, {}};
// KPAD's aiming height: the pointer's middle sits this far up the camera's picture (bar below the screen) or down (above).
// The games set their own (KPADSetSensorHeight: RP's engine asks 0.35 with the bar below, -0.15 above), and the pose that
// puts the pointer where the player points has to use the same: it is read from KPAD's channel (the level KPADSetSensorHeight
// keeps, negated, after the zero it keeps for x), else the console's usual 0.2.
double sensor_height(uint32_t ch) {
    // (KPAD's channels and the level's place in each: where the build's description says, game.hpp's KpadLayout.)
    if (const KpadLayout& k = game().main_program().kpad; rt::guest_base() && k.base) {
        const float h = std::bit_cast<float>(rt::peek32(k.base + ch * k.stride + k.height));
        if (std::isfinite(h) && std::fabs(h) < 0.7f) return h;
    }
    return console_settings().sensor_bar_top ? -0.2 : 0.2;
}

}  // namespace

double kpad_sensor_height(unsigned remote) { return sensor_height(remote & 3); }

namespace {

struct Channel {
    uint32_t connect_cb = 0, extension_cb = 0, sampling_cb = 0;
    bool connected = false;      // once its connect callback has run
    uint32_t format = 0;
    uint32_t dpd = 0;            // the camera's mode: 0 off, 1 basic, 3 standard, 5 extended
    bool speaker = false;
    uint8_t dev = kDevCore;
    bool nunchuk = false;        // a Nunchuk, as last reported
    bool motion_plus_available = true;  // virtual remotes have it; a physical one reports its hardware
    uint8_t mpls = kMplsOff;     // MotionPlus's mode (Wii Sports Resort)
    uint8_t mpls_to = kMplsOff;  // WPADiControlMpls under way: to what, when it's done, its callback
    uint64_t mpls_due = 0;
    uint32_t mpls_cb = 0;
    uint64_t next_sample = 0;
    uint64_t pending_samples = 0, sample_epoch = 0;
    m::Body remote, nunchuk_body;
    m::LightPair lights;   // a real remote's, for widen_dots
    m::LightPair aimed;    // ... and those the game is given, for its pointer (hud.hpp's set_aim)
    m::Quat rotation;
    uint32_t recentre_seq = 0;
    uint32_t seen_strike[2] = {0, 0};
    double held[2] = {0, 0};
    RealSample last_real = kStillRemote;
    uint32_t motion_instance = 0;
    m::Sample sample;
    uint16_t buttons = 0;  // with the sample
    bool connecting = false, disconnecting = false;  // transitions awaiting delivery
    bool info_pending = false;   // WPADGetInfoAsync asked, its callback not yet run
    bool is_board = false;       // the Balance Board (channel 3), as connected
    bool board_real = false;     // ... a real one
    board::Reading board_reading;
    double jog_phase = 0;        // running in place: the part of a step done
    bool jog_stride = false;     // ... on which foot
};
Channel g_ch[kRemotes];
bool g_motor_enabled = true;      // (WPADInit: the console's setting)
uint8_t g_speaker_volume = 0x58;  // (WPADInit: the console's setting)
bool g_sensor_bar_on = true;      // the console powers its sensor bar (WPADSetSensorBarPower)
uint64_t g_next_look = 0;  // when to look again for players coming or going
// The first connections: a console's remotes (and board) link a moment after WPAD starts, once the
// Bluetooth stack is up, and Wii Fit's RP engine sets its connect callback before the controller
// manager its handler uses (801B4218 reads it from r13-25224) exists.
constexpr uint64_t kFirstConnect = kTimerHz * 3 / 2;
uint64_t g_connect_from = UINT64_MAX;
bool may_connect() { return time_base() >= g_connect_from; }
bool g_resort = false;     // the 2009 SDK, and a MotionPlus on every remote (its status in WPADRead's)
board::Memory g_board_memory = board::simulated_memory();  // the connected board's extension memory

bool here(uint32_t ch) { return ch < kRemotes && g_ch[ch].connected; }

// Run a guest callback (chan, result) as the Bluetooth stack's interrupt would.
void later(uint32_t cb, uint32_t a0, uint32_t a1) {
    if (cb) post_interrupt([cb, a0, a1](Cpu& c) { guest_callback(c, cb, a0, a1); });
}

bool motion_plus_dev(uint8_t dev) { return dev == kDevMotionPlus || dev == kDevMotionPlusNunchuk || dev == kDevMotionPlusClassic; }

// The device type for what's plugged in, MotionPlus's mode first.
uint8_t device_for(const Channel& c) {
    if (c.is_board) return board::kDevice;
    switch (c.mpls) {
        case kMplsAlone: return kDevMotionPlus;
        // Passing an extension through with none plugged in: MotionPlus alone, as far as the game sees.
        case kMplsNunchuk: return c.nunchuk ? kDevMotionPlusNunchuk : kDevMotionPlus;
        case kMplsClassic: return kDevMotionPlus;
        default: return c.nunchuk ? kDevNunchuk : kDevCore;
    }
}

// An extension coming or going: "initializing", then what it is, as WPAD reports a new one.
void announce_extension(Cpu& c, uint32_t ch) {
    Channel& p = g_ch[ch];
    p.dev = device_for(p);
    if (const uint32_t cb = p.extension_cb) {
        guest_callback(c, cb, ch, kDevInitializing);
        // The guest may unregister or replace the callback while handling initialization.
        if (p.extension_cb == cb) guest_callback(c, cb, ch, p.dev);
    }
}

bool board_present() {
    std::lock_guard lock(g_input_lock);
    return g_board_input.present;
}
bool board_changed(uint32_t ch) {
    if (ch != board::kChannel) return false;
    std::lock_guard lock(g_input_lock);
    const Channel& p = g_ch[ch];
    // (And another real board in place of the first, two being paired: its own calibration, not the
    // first's applied to its readings, which gave wrong weights.)
    return p.is_board != g_board_input.present || (p.is_board && p.board_real != g_board_input.real) ||
           (p.is_board && p.board_real && g_board_input.real_memory && g_board_input.memory != g_board_memory);
}
bool present(uint32_t ch) {
    if (ch == 0) return true;
    std::lock_guard lock(g_input_lock);
    return g_remote_input[ch].present || (ch == board::kChannel && g_board_input.present);
}

// FIT_BOARD_LOG=1: the board's calls and, each second, what the game reads.
bool board_log() {
    static const bool on = [] { const char* e = std::getenv("FIT_BOARD_LOG"); return e && *e && *e != '0'; }();
    return on;
}

// A remote comes on: its connect callback, then its extension callback (a moment after WPADInit,
// kFirstConnect, once the game has set its callbacks, as a console's remotes take seconds to link).
void connect(uint32_t ch) {
    // (Once: the poll looks 20 times a second, and the game can keep interrupts off for longer.)
    if (g_ch[ch].connecting) return;
    g_ch[ch].connecting = true;
    if (board_log() && ch == board::kChannel) rt::log("board: channel 3 connects");
    post_interrupt([ch](Cpu& c) {
        Channel& p = g_ch[ch];
        p.connecting = false;
        if (!p.connect_cb || !present(ch)) return;
        if (!p.connected) {
            p.next_sample = 0;
            std::lock_guard lock(g_input_lock);
            p.is_board = ch == board::kChannel && g_board_input.present;
            p.board_real = p.is_board && g_board_input.real;
            if (p.is_board) g_board_memory = g_board_input.real && g_board_input.real_memory ? g_board_input.memory : board::simulated_memory();
            p.nunchuk = g_remote_input[ch].nunchuk;
            p.motion_plus_available = !g_remote_input[ch].native || g_remote_input[ch].motion_plus;
        }
        // A real board's calibration as read, against the check Wii Fit makes of it (board.hpp): one
        // that fails it (a read gone wrong) leaves the game waiting at the board's set-up, with
        // nothing on screen to say why. Said once a connection, in the log.
        if (p.is_board && p.board_real && !p.connected) {
            const board::Calibration cal = board::calibration(g_board_memory);
            if (board::checksum_ok(g_board_memory))
                rt::log("board: a real Balance Board connects; its calibration passes Wii Fit's check (at 0 kg its sensors read %u %u %u %u)",
                        unsigned(cal.at[0][0]), unsigned(cal.at[0][1]), unsigned(cal.at[0][2]), unsigned(cal.at[0][3]));
            else
                rt::log("board: a real Balance Board connects, but its calibration fails the checksum Wii Fit checks it by, so the game "
                        "won't finish setting it up: its memory was likely read wrong. Turn the board off, and connect it again");
        }
        p.connected = true;
        p.dev = device_for(p);
        if (p.connect_cb) guest_callback(c, p.connect_cb, ch, kErrNone);
        if (p.extension_cb) guest_callback(c, p.extension_cb, ch, p.dev);
    });
    // Taken at the game's next chance (a loop going round, interrupts let in), as a raised line is: posted
    // from the game's own WPADSetConnectCallback it was left for the poll clock's next tick, a varying
    // while, in which the game could go on into code that set the callback's handler up but not yet what
    // the handler reads (Wii Sports crashed at start so, now and then: its 85b34c8).
    rt::g_poll_due.store(true, std::memory_order_relaxed);
}
void disconnect(uint32_t ch) {
    if (g_ch[ch].disconnecting) return;
    g_ch[ch].disconnecting = true;
    if (board_log() && ch == board::kChannel) rt::log("board: channel 3 disconnects");
    post_interrupt([ch](Cpu& c) {
        Channel& p = g_ch[ch];
        p.disconnecting = false;
        if (!p.connected || (present(ch) && !board_changed(ch))) return;
        const uint32_t mpls_cb = p.mpls_cb;
        p.connected = false;
        ++p.sample_epoch;
        p.pending_samples = 0;
        g_speakers[ch].reset();
        g_speakers[ch].set_muted(false);
        p.is_board = p.board_real = false;
        p.board_reading = {};
        p.dpd = 0, p.speaker = false, p.mpls = kMplsOff, p.mpls_cb = 0, p.mpls_due = 0;
        p.info_pending = false;
        // (And the core data format, as WPAD starts a new device in: a remote taking channel 3 after the
        // board kept the board's format, its reports without accelerometer or camera until the game set one.)
        p.format = 0;
        // A new controller on this channel starts without the previous one's input or motion.
        p.buttons = 0;
        p.sample = {};
        p.remote = {};
        p.nunchuk_body = {};
        p.lights = p.aimed = {};
        hud::set_aim(ch, 0, 0, false);
        p.held[0] = p.held[1] = 0;
        p.last_real = kStillRemote;
        p.motion_instance = 0;
        p.rotation = {};
        p.jog_phase = 0, p.jog_stride = false;
        {
            std::lock_guard lock(g_input_lock);
            g_real_samples[ch].clear();
        }
        g_rumble[ch].store(false, std::memory_order_relaxed);
        if (p.connect_cb) guest_callback(c, p.connect_cb, ch, kErrNoController);
        if (mpls_cb) guest_callback(c, mpls_cb, ch, kErrNoController);
    });
}

// The board's report: a real board's own, or what the simulated one's sensors read for the
// weight and balance the player gives it.
void make_board_sample(uint32_t ch) {
    Channel& p = g_ch[ch];
    BoardInput in;
    {
        std::lock_guard lock(g_input_lock);
        in = g_board_input;
    }
    p.buttons = in.button ? 0x0800 : 0;  // the power button reads as A
    if (in.real) {
        p.board_reading = in.reading;
        return;
    }
    const board::Calibration cal = board::calibration(g_board_memory);
    const auto kg = board::loads(in.weight, in.x, in.y);
    for (size_t s = 0; s < 4; ++s) p.board_reading.press[s] = board::reading(cal, s, kg[s]);
    p.board_reading.temperature = static_cast<int8_t>(g_board_memory[0x60]);
    p.board_reading.battery = board::kBatteryFull;
}

// One report's data, from the player's input and the motion under way.
void make_sample(Cpu& c, uint32_t ch) {
    Channel& p = g_ch[ch];
    if (p.is_board) {
        make_board_sample(ch);
        return;
    }
    RemoteInput in;
    {
        std::lock_guard lock(g_input_lock);
        in = g_remote_input[ch];
        if (in.motion_instance != p.motion_instance) {
            p.last_real = kStillRemote;
            p.motion_instance = in.motion_instance;
        }
        auto& q = g_real_samples[ch];
        if (!q.empty()) {
            p.last_real = q.front();
            q.pop_front();
        }
    }
    p.nunchuk = in.nunchuk;
    const bool motion_plus_available = !in.native || in.motion_plus;
    if (motion_plus_available != p.motion_plus_available) {
        p.motion_plus_available = motion_plus_available;
        if (!motion_plus_available) {
            p.mpls = kMplsOff;
            p.mpls_due = 0;
            later(p.mpls_cb, ch, kErrInvalid);
            p.mpls_cb = 0;
        }
    }
    // (The extension is announced once the report below is complete.)
    // The strokes: drawn back while held, struck when let go.
    m::Body* bodies[2] = {&p.remote, &p.nunchuk_body};
    for (size_t k = 0; k < 2; ++k) {
        if (in.strike_seq[k] != p.seen_strike[k]) {
            p.seen_strike[k] = in.strike_seq[k];
            bodies[k]->strike(in.strike[k]);
            p.held[k] = 0;
        } else if (in.wind[k].kind != m::Gesture::none) {
            p.held[k] += 1 / m::kSampleHz;
            bodies[k]->wind(in.wind[k], p.held[k]);
        } else if (p.held[k] > 0) {
            p.held[k] = 0;
            bodies[k]->unwind();
        }
    }
    if (in.real || in.recentre_seq != p.recentre_seq) p.rotation = {};
    p.recentre_seq = in.recentre_seq;
    p.rotation = (p.rotation * m::Quat::exp(in.turn * (1 / m::kSampleHz))).normalized();
    // The pointer is where the player points on the picture as it is shown (the mouse, a touch, a
    // motion controller's turns); the remote is aimed at that place in the game's own picture,
    // which a widened frame shows w times narrower about the middle (hud.hpp's picture_to_guest).
    // Aimed at the picture's place itself, a widened scene had the game's pointer (and what it
    // picks or hits) w times nearer the middle than the mouse.
    {
        float gx = in.point_x, gy = in.point_y;
        hud::picture_to_guest(in.point_x, in.point_y, gx, gy);
        in.point_x = gx, in.point_y = gy;
    }
    m::Pose target = m::hold(in.point_x, -in.point_y, in.twist, in.tilt, sensor_height(ch), in.sideways);
    target.q = (target.q * p.rotation).normalized();
    m::Body::Real real;
    if (in.real) real = {true, p.last_real.force_g, p.last_real.rate};
    const m::Pose& pose = p.remote.step(target, real);
    m::Sample& s = p.sample;
    // Running in place, the remote in a pocket (Jogging counts the steps from it): each footfall a jolt up
    // and the fall after it, about 1.2 g each way at the hip, and a sway from side to side once a stride.
    m::Vec3 force = p.remote.force_g();
    if (in.jog > 0) {
        p.jog_phase += in.jog / m::kSampleHz;
        p.jog_phase -= std::floor(p.jog_phase);
        const double a = 2 * m::kPi * p.jog_phase;
        const m::Vec3 up = pose.q.conj().rotate({0, 0, 1}), side = pose.q.conj().rotate({1, 0, 0});
        force = force + up * (1.2 * std::sin(a)) + side * (0.3 * std::sin(a / 2 + m::kPi * (p.jog_stride ? 1 : 0)));
        if (p.jog_phase < in.jog / m::kSampleHz) p.jog_stride = !p.jog_stride;  // (a new step: the other foot)
    } else {
        p.jog_phase = 0;
    }
    m::accelerometer_body(force, m::kAccOneG, s.acc);
    // (A virtual remote's lights are the console's sensor bar: none while the game has it powered off.)
    // A real remote's camera sees the sensor bar by the physical screen: in a widened frame its
    // dots are moved as if the game's own picture filled the screen (motion.hpp's widen_dots).
    s.dots = in.native && !in.native_idle ? m::widen_dots(in.dots, hud::shown_widening(), &p.lights)
             : in.pointer_on && g_sensor_bar_on ? m::camera(pose)
             : std::array<m::Dot, 4>{};
    if (!in.native || in.native_idle) p.lights = {};  // (picked up again, it starts from what it sees then)
    // Where the game's pointer is, for the hand it draws there: from the dots it is given, so a mouse, a
    // pad's stick (which turns the remote here) and a real remote alike. Its camera off, there is none.
    {
        double x = 0, y = 0;
        const bool on = p.dpd != 0 && m::dots_pointer(s.dots, sensor_height(ch), x, y, p.remote.force_g(), &p.aimed);
        hud::set_aim(ch, static_cast<float>(x), static_cast<float>(-y), on);  // (KPAD's y is down)
    }
    m::gyroscope(p.remote.rate(), s.gyro, s.gyro_slow);
    // The Nunchuk: in the other hand, pointing ahead (level unless the player tilts or twists it).
    p.nunchuk_body.step(m::nunchuk_hold(in.nunchuk_twist, in.nunchuk_tilt), {});
    m::accelerometer_body(p.nunchuk_body.force_g(), m::kNunchukOneG, s.nunchuk_acc);
    if (in.native && !in.native_idle) m::accelerometer_body(in.nunchuk_force, m::kNunchukOneG, s.nunchuk_acc);
    s.stick[0] = static_cast<int8_t>(std::lround(std::clamp(in.stick_x, -1.0f, 1.0f) * 82));
    s.stick[1] = static_cast<int8_t>(std::lround(std::clamp(in.stick_y, -1.0f, 1.0f) * 82));
    p.buttons = static_cast<uint16_t>(in.buttons | (in.c ? kButtonC : 0) | (in.z ? kButtonZ : 0));
    // The extension callback can read this report before the sampling callback runs.
    if (device_for(p) != p.dev) announce_extension(c, ch);
}

void poll_remotes() {
    const uint64_t now = time_base();
    // Players coming or going (looked for 20 times a second).
    if (now >= g_next_look) {
        g_next_look = now + kTimerHz / 20;
        for (uint32_t ch = may_connect() ? 0 : kRemotes; ch < kRemotes; ++ch) {
            const bool there = present(ch);
            // A board taking the channel from a fourth remote, or giving it back: a new device.
            // (Likewise a real board in place of the simulated one, or the other way: its own calibration.)
            if (there && g_ch[ch].connected && board_changed(ch)) {
                disconnect(ch);
                continue;
            }
            if (there && !g_ch[ch].connected && g_ch[ch].connect_cb) connect(ch);
            if (!there && g_ch[ch].connected) disconnect(ch);
        }
    }
    for (uint32_t ch = 0; ch < kRemotes; ++ch) {
        Channel& p = g_ch[ch];
        if (!p.connected) continue;
        if (p.mpls_due && now >= p.mpls_due) {
            // Keep the request pending until delivery. A disconnect queued ahead of it can cancel it.
            p.mpls_due = kMplsCompletionQueued;
            post_interrupt([ch](Cpu& c) {
                Channel& remote = g_ch[ch];
                if (remote.mpls_due != kMplsCompletionQueued) return;
                const uint32_t cb = remote.mpls_cb;
                remote.mpls_cb = 0;
                remote.mpls_due = 0;
                remote.mpls = remote.mpls_to;
                announce_extension(c, ch);
                if (cb) guest_callback(c, cb, ch, kErrNone);
            });
        }
        if (p.next_sample == 0) p.next_sample = now;
        if (now < p.next_sample) continue;
        const uint64_t elapsed = (now - p.next_sample) / kSampleTicks + 1;
        p.next_sample += elapsed * kSampleTicks;
        const uint64_t count = std::min(elapsed, kQueuedSamples - p.pending_samples);
        p.pending_samples += count;
        for (uint64_t i = 0; i < count; ++i) {
            post_interrupt([ch, epoch = p.sample_epoch](Cpu& c) {
                Channel& remote = g_ch[ch];
                if (remote.sample_epoch != epoch) return;
                --remote.pending_samples;
                if (!remote.connected) return;
                make_sample(c, ch);
                if (remote.sampling_cb) guest_callback(c, remote.sampling_cb, ch, 0);
            });
        }
    }
}
uint64_t remotes_deadline() {
    uint64_t t = g_next_look;
    for (const Channel& p : g_ch) {
        if (!p.connected) continue;
        t = std::min(t, p.next_sample);
        if (p.mpls_due) t = std::min(t, p.mpls_due);
    }
    return t;
}

// ---- set-up
void WPADInit(Cpu&) {
    static bool done = false;
    if (done) return;
    done = true;
    const ConsoleSettings& sc = console_settings();
    g_motor_enabled = sc.rumble;
    g_speaker_volume = sc.speaker_volume;
    for (Speaker& s : g_speakers) s.set_volume(g_speaker_volume);
    g_connect_from = time_base() + kFirstConnect;
    add_timer_source(poll_remotes, remotes_deadline);
}
void WPADGetStatus(Cpu& c) { c.r[3] = kStateSetup; }
void returns_zero(Cpu& c) { c.r[3] = 0; }
void returns_one(Cpu& c) { c.r[3] = 1; }
void nothing(Cpu&) {}
uint32_t g_simple_sync_cb = 0, g_clear_cb = 0;
void WPADSetSimpleSyncCallback(Cpu& c) {
    const uint32_t was = g_simple_sync_cb;
    g_simple_sync_cb = c.r[3];
    c.r[3] = was;
}
void WPADSetClearDeviceCallback(Cpu& c) {
    const uint32_t was = g_clear_cb;
    g_clear_cb = c.r[3];
    c.r[3] = was;
}
void WPADGetWorkMemorySize(Cpu& c) { c.r[3] = 0x14A78; }  // WUD's, as the 2009 build returns it
void WPADGetRadioSensitivity(Cpu& c) { c.r[3] = here(c.r[3]) ? 100 : 0; }  // (chan): a strong signal
void WPADGetSensorBarPosition(Cpu& c) { c.r[3] = console_settings().sensor_bar_top; }
void WPADGetAddress(Cpu& c) {  // (chan, u8 addr[6]): one made up for each remote there
    // A channel with nothing on it has no link, and WPAD gives an all-zero address for it (an empty
    // channel had a made-up address, as if a remote were there).
    static constexpr uint8_t kAddress[6] = {0x00, 0x19, 0x1D, 0x52, 0x10, 0x00};
    const bool on = here(c.r[3]);
    if (!guest_range_ok(c.r[4], 6)) return;  // (written through into the host's memory)
    const uint32_t out = cached_view(c.r[4]);
    for (uint32_t i = 0; i < 6; ++i) rt::poke8(out + i, on ? static_cast<uint8_t>(kAddress[i] + (i == 5 ? c.r[3] : 0)) : uint8_t{0});
}

// ---- connection
void WPADSetConnectCallback(Cpu& c) {  // (chan, cb) -> the previous one
    const uint32_t ch = c.r[3] & 3, was = g_ch[ch].connect_cb;
    g_ch[ch].connect_cb = c.r[4];
    c.r[3] = was;
    // A remote not yet on comes on now. (Not one already on: Wii Fit sets its callbacks again and again,
    // and each connection starts the board's set-up over, 80274C5C, so it never finished.)
    if (g_ch[ch].connect_cb && present(ch) && may_connect() && !g_ch[ch].connected) connect(ch);
}
void WPADSetExtensionCallback(Cpu& c) {
    const uint32_t ch = c.r[3] & 3, was = g_ch[ch].extension_cb;
    g_ch[ch].extension_cb = c.r[4];
    c.r[3] = was;
}
void WPADSetSamplingCallback(Cpu& c) {
    const uint32_t ch = c.r[3] & 3, was = g_ch[ch].sampling_cb;
    g_ch[ch].sampling_cb = c.r[4];
    c.r[3] = was;
}
void WPADProbe(Cpu& c) {  // (chan, s32* type) -> error
    const bool on = here(c.r[3]);
    if (c.r[4]) rt::poke32(c.r[4], on ? uint32_t{g_ch[c.r[3]].dev} : uint32_t{kDevNotFound});
    c.r[3] = on ? kErrNone : kErrNoController;
}
void WPADDisconnect(Cpu& c) {  // (the player's controller stays: so does the remote)
    // A disconnected remote's motor stops (a game does this before leaving for the Wii Menu): a rumble
    // on at that moment kept the player's controller buzzing.
    if (here(c.r[3])) g_rumble[c.r[3] & 3].store(false, std::memory_order_relaxed);
    c.r[3] = here(c.r[3]) ? kErrNone : kErrNoController;
}
void WPADGetDataFormat(Cpu& c) { c.r[3] = g_ch[c.r[3] & 3].format; }
void WPADSetDataFormat(Cpu& c) {
    // With nothing on the channel WPAD refuses before it changes the format (it was kept, and a
    // remote connecting later started in it instead of the core format).
    if (!here(c.r[3])) {
        c.r[3] = kErrNoController;
        return;
    }
    g_ch[c.r[3]].format = c.r[4];
    c.r[3] = kErrNone;
}
void WPADGetInfoAsync(Cpu& c) {  // (chan, WPADInfo*, cb) -> error
    const uint32_t ch = c.r[3], info = cached_view(c.r[4]), cb = c.r[5];
    // (A null or wild WPADInfo was written through into the host's memory: refused as invalid.)
    if (!guest_range_ok(c.r[4], 22)) {
        c.r[3] = kErrInvalid;
        return;
    }
    // As WPAD: a refusal calls the callback too, with the error (no remote; or busy, an earlier
    // request's answer not yet in). Without it, a caller waiting on its callback waited for ever.
    if (!here(ch) || g_ch[ch].info_pending) {
        const uint32_t error = here(ch) ? kErrBusy : kErrNoController;
        later(cb, ch, error);
        c.r[3] = error;
        return;
    }
    rt::poke32(info + 0, g_ch[ch].dpd != 0);
    rt::poke32(info + 4, g_ch[ch].speaker);
    rt::poke32(info + 8, g_ch[ch].dev != kDevCore);  // something plugged in
    // The battery: a real remote's as it reports it (the HOME Menu's bars, the low-battery warning);
    // a virtual one's full. It was full for a real remote too, whose batteries then died unwarned.
    int percent = -1;
    {
        std::lock_guard lock(g_input_lock);
        if (!g_ch[ch & 3].is_board) percent = g_remote_input[ch & 3].battery;
    }
    uint8_t level = percent < 0 ? 4 : percent >= 75 ? 4 : percent >= 50 ? 3 : percent >= 25 ? 2 : percent >= 10 ? 1 : 0;
    // A real board's from its reports (it was always full: the HOME Menu's bars never warned of the
    // board's batteries); the game's own low mark is the second bar's bottom. The simulated one's is full.
    if (g_ch[ch & 3].is_board && g_ch[ch & 3].board_real) {
        const uint8_t b = g_ch[ch & 3].board_reading.battery;
        level = b >= 0x82 ? 4 : b >= 0x7D ? 3 : b >= 0x78 ? 2 : b >= board::kBatteryLow ? 1 : 0;
    }
    rt::poke32(info + 12, level <= 1);  // low
    rt::poke32(info + 16, level == 0);  // nearly empty
    rt::poke8(info + 20, level);        // 0 to 4
    rt::poke8(info + 21, static_cast<uint8_t>(1u << ch));  // its player's light
    // Pending until the answer's callback has run (WPAD clears it after the callback).
    g_ch[ch].info_pending = true;
    post_interrupt([ch, cb, epoch = g_ch[ch].sample_epoch](Cpu& cc) {
        if (cb) guest_callback(cc, cb, ch, kErrNone);
        if (g_ch[ch].sample_epoch == epoch) g_ch[ch].info_pending = false;
    });
    c.r[3] = kErrNone;
}
void WPADGetAccGravityUnit(Cpu& c) {  // (chan, type, WPADAccGravityUnit*): 1 g on each axis, the remote's or the Nunchuk's
    // Type 0 the remote, 1 the Nunchuk; WPAD leaves the struct alone for any other (it was given the remote's).
    if (!c.r[5] || c.r[4] > 1) return;
    const uint16_t g = c.r[4] == 1 ? m::kNunchukOneG : m::kAccOneG;
    rt::poke16(c.r[5], g), rt::poke16(c.r[5] + 2, g), rt::poke16(c.r[5] + 4, g);
}

// ---- reading: WPADStatus and the larger ones after it, as motion::pack_status lays them out.
void WPADRead(Cpu& c) {
    const uint32_t ch = c.r[3], s = c.r[4];
    if (here(ch) && g_ch[ch].is_board) {
        // WPADBLStatus: no motion, no camera; the sensors after WPADStatus.
        uint8_t out[board::kStatusSize] = {};
        out[0] = static_cast<uint8_t>(g_ch[ch].buttons >> 8), out[1] = static_cast<uint8_t>(g_ch[ch].buttons);
        out[0x28] = board::kDevice;
        board::pack_status(g_ch[ch].board_reading, out);
        const size_t n = g_ch[ch].format == board::kFormat ? board::kStatusSize : size_t{0x2A};
        if (!guest_range_ok(s, uint32_t(n))) return;  // (copied into the host's memory)
        std::memcpy(rt::guest_ptr(cached_view(s)), out, n);
        // FIT_BOARD_LOG=1: each second, what the game reads, and (Wii Fit: WPADRead(3, board + 0x1340) at
        // 80273D98) its board object's set-up state (+0x1784), ready flag (+0x17E4) and total weight (+0x1858).
        // The games' own objects only in the builds whose description has the board log's addresses
        // (game.hpp's BoardLogAddresses): their layouts are those builds'.
        const BoardLogAddresses& known = game().main_program().board_log;
        const bool fit_known = game().family == Family::wii_fit && known.calibration;
        const bool plus_known = game().family == Family::wii_fit_plus && known.wbc_zero && known.wbc_calibration;
        if (board_log() && plus_known) {
            // The game's own weighing (WPADRead(3, board + 19232) at 802B42D0 and 802B44E0, WBCRead at 802B415C): each
            // sensor's weight now (+19284, floats) and the mean of its last 60 (rings of 300 at +2400 + 4808 a
            // sensor, the next place at +4800), as 802B4844 sums them for the Body Test.
            const uint32_t o = s - 19232;
            const auto d = [](uint32_t a) { return std::bit_cast<double>(uint64_t{rt::peek32(a)} << 32 | rt::peek32(a + 4)); };
            const auto f = [](uint32_t a) { return double(std::bit_cast<float>(rt::peek32(a))); };
            // (KPAD reads the board too, into its own buffers: only the game's object, in MEM2, with its rings' places in range.)
            bool game_object = o >= 0x90000000u && o + 4 * 4808 < 0x94000000u;
            for (uint32_t k = 0; game_object && k < 4; ++k) game_object = rt::peek32(o + k * 4808 + 4800) < 300;
            static unsigned game_reads = 0;
            if (game_object && ++game_reads % 60 == 0) {
                double mean[4];
                for (uint32_t k = 0; k < 4; ++k) {
                    const uint32_t ring = o + k * 4808, next = rt::peek32(ring + 4800);
                    double sum = 0;
                    for (uint32_t i = 1; i <= 60; ++i) sum += d(ring + 2400 + ((next + 300 - i) % 300) * 8);
                    mean[k] = sum / 60;
                }
                rt::log("board: Wii Fit Plus's weights %.2f %.2f %.2f %.2f, the last 60's means %.2f %.2f %.2f %.2f",
                        f(o + 19284), f(o + 19288), f(o + 19292), f(o + 19296), mean[0], mean[1], mean[2], mean[3]);
            }
        }
        static unsigned reads = 0;
        if (board_log() && ++reads % 60 == 0) {
            const board::Reading& r = g_ch[ch].board_reading;
            if (fit_known) {
                const uint32_t o = s - 0x1340, cal = known.calibration;
                const auto f = [](uint32_t a) { return double(std::bit_cast<float>(rt::peek32(a))); };
                rt::log("board: format %u, sensors %u %u %u %u, temperature %d; Wii Fit's state %u, ready %u, weight %.2f kg "
                        "(%.2f %.2f %.2f %.2f, zero %.1f), calibration %u %u %u",
                        g_ch[ch].format, r.press[0], r.press[1], r.press[2], r.press[3], r.temperature, rt::peek32(o + 6020),
                        rt::peek32(o + 6116), f(o + 6232), f(o + 4980), f(o + 4984), f(o + 4988), f(o + 4992), f(o + 1224),
                        rt::peek16(cal), rt::peek16(cal + 2), rt::peek16(cal + 4));
            } else if (plus_known) {
                // Wii Fit Plus: WBC's zero points (WBCSetZEROPoint, 801883D0 in revision 0: doubles, 56 bytes a
                // sensor) and its calibration (three readings a sensor).
                const auto d = [](uint32_t a) { return std::bit_cast<double>(uint64_t{rt::peek32(a)} << 32 | rt::peek32(a + 4)); };
                const uint32_t z = known.wbc_zero, k = known.wbc_calibration;
                rt::log("board: format %u, sensors %u %u %u %u, temperature %d; WBC's zero %.1f %.1f %.1f %.1f, calibration "
                        "%u %u %u / %u %u %u / %u %u %u / %u %u %u",
                        g_ch[ch].format, r.press[0], r.press[1], r.press[2], r.press[3], r.temperature, d(z), d(z + 56),
                        d(z + 112), d(z + 168), rt::peek16(k), rt::peek16(k + 2), rt::peek16(k + 4), rt::peek16(k + 6),
                        rt::peek16(k + 8), rt::peek16(k + 10), rt::peek16(k + 12), rt::peek16(k + 14), rt::peek16(k + 16),
                        rt::peek16(k + 18), rt::peek16(k + 20), rt::peek16(k + 22));
            } else {
                rt::log("board: format %u, sensors %u %u %u %u, temperature %d", g_ch[ch].format, r.press[0], r.press[1],
                        r.press[2], r.press[3], r.temperature);
            }
        }
        return;
    }
    m::StatusInfo info;
    if (here(ch)) {
        const Channel& p = g_ch[ch];
        info = {p.format, p.dev, p.buttons, p.dpd != 0, p.nunchuk, p.mpls == kMplsNunchuk, g_resort};
    } else {
        info.dev = kDevNotFound, info.present = false;
    }
    uint8_t out[m::kStatusMax];
    const size_t n = m::pack_status(info, here(ch) ? g_ch[ch].sample : m::Sample{}, out);
    if (!guest_range_ok(s, uint32_t(n))) return;  // (copied into the host's memory)
    std::memcpy(rt::guest_ptr(cached_view(s)), out, n);
}

// ---- rumble
void WPADControlMotor(Cpu& c) {  // (chan, cmd): 0 stops, any other rumbles (as WPAD takes it; only 1 did)
    if (!here(c.r[3])) return;
    const bool on = g_motor_enabled && c.r[4] != 0;
    if (on) g_rumble_knock[c.r[3]].store(true, std::memory_order_release);
    g_rumble[c.r[3]].store(on, std::memory_order_relaxed);
}
void WPADEnableMotor(Cpu& c) {
    g_motor_enabled = c.r[3] != 0;
    if (!g_motor_enabled)
        for (auto& r : g_rumble) r.store(false, std::memory_order_relaxed);
}
void WPADIsMotorEnabled(Cpu& c) { c.r[3] = g_motor_enabled; }
void WPADSaveConfig(Cpu& c) {  // (cb) -> BOOL
    // WPAD writes its speaker volume and rumble setting into the console's settings, then flushes
    // them (the callback hears SC's result). They weren't kept, so SC still gave the old ones: the
    // HOME Button Menu's volume and rumble changes went back the next time a reader asked SC.
    save_wpad_settings(g_speaker_volume, g_motor_enabled);
    later(c.r[3], 0, 0);  // SC_STATUS_OK
    c.r[3] = 1;
}

// ---- the speaker: its sound is decoded and mixed into the PC's (speaker.hpp)
void WPADIsSpeakerEnabled(Cpu& c) { c.r[3] = g_ch[c.r[3] & 3].speaker; }
void WPADControlSpeaker(Cpu& c) {  // (chan, cmd, cb)
    const uint32_t ch = c.r[3];
    if (!here(ch)) {  // (the callback hears the refusal, as WPAD's does)
        later(c.r[5], ch, kErrNoController);
        c.r[3] = kErrNoController;
        return;
    }
    // WPAD's commands: 0 off, 1 on, 2 mute, 3 unmute, 4 play, 5 (a register write). On, the remote's
    // decoder starts afresh, as the game's encoder does with the first block it sends after.
    switch (c.r[4]) {
        case 0: g_ch[ch].speaker = false, g_speakers[ch].reset(); break;
        case 1: g_ch[ch].speaker = true, g_speakers[ch].reset(); break;
        case 2: g_speakers[ch].set_muted(true); break;
        case 3: g_speakers[ch].set_muted(false); break;
        default: break;
    }
    later(c.r[5], ch, kErrNone);
    c.r[3] = kErrNone;
}
void WPADGetSpeakerVolume(Cpu& c) { c.r[3] = g_speaker_volume; }
void WPADSetSpeakerVolume(Cpu& c) {
    // (u8 volume): kept to the speaker's 0-127, as WPAD keeps it; WPADGetSpeakerVolume gave back 128-255 as set.
    g_speaker_volume = static_cast<uint8_t>(std::min<uint32_t>(c.r[3] & 0xFF, 127));
    for (Speaker& s : g_speakers) s.set_volume(g_speaker_volume);
}
void WPADCanSendStreamData(Cpu& c) { c.r[3] = here(c.r[3]); }
void WPADSendStreamData(Cpu& c) {  // (chan, data, length): 20 bytes of 4-bit ADPCM, 40 samples at 6 kHz
    const uint32_t ch = c.r[3], n = c.r[5] & 0xFFFF;
    if (!here(ch)) {
        c.r[3] = kErrNoController;
        return;
    }
    if (n > 64) {  // (more than a report holds: refused, as WPAD does, rather than stopping the game)
        if (static bool said = false; !said) said = true, rt::log("WPADSendStreamData(%u, %08X, %u): more than a report holds: refused", ch, c.r[4], n);
        c.r[3] = kErrInvalid;
        return;
    }
    if (n && !guest_range_ok(c.r[4], n)) {  // (read from the host's memory)
        c.r[3] = kErrInvalid;
        return;
    }
    if (g_ch[ch].speaker && n) g_speakers[ch].send(rt::guest_ptr(cached_view(c.r[4])), n);
    c.r[3] = kErrNone;
}

// ---- the camera
// (The console's, kept to SC's 1-5 as WPADInit takes it from SCGetBtDpdSensibility.)
void WPADGetDpdSensitivity(Cpu& c) { c.r[3] = std::clamp<uint32_t>(console_settings().ir_sensitivity, 1, 5); }
// (on) -> whether it was on before (it said "on" whatever had been set).
void WPADSetSensorBarPower(Cpu& c) {
    const bool was = g_sensor_bar_on;
    g_sensor_bar_on = c.r[3] != 0;
    c.r[3] = was;
}
void WPADIsDpdEnabled(Cpu& c) { c.r[3] = g_ch[c.r[3] & 3].dpd != 0; }
void WPADControlDpd(Cpu& c) {  // (chan, cmd, cb)
    const uint32_t ch = c.r[3], cmd = c.r[4], cb = c.r[5];
    if (!here(ch)) {  // (the callback hears the refusal, as WPAD's does)
        later(cb, ch, kErrNoController);
        c.r[3] = kErrNoController;
        return;
    }
    // The camera's new mode takes effect once the remote has answered, just before the callback (WPAD's
    // own callback sets it, and WPADIsDpdEnabled reads it): it changed at the call, so reports already
    // on their way came with the new mode's data.
    post_interrupt([ch, cmd, cb, epoch = g_ch[ch].sample_epoch](Cpu& cc) {
        if (g_ch[ch].sample_epoch == epoch && g_ch[ch].connected) g_ch[ch].dpd = cmd;
        if (cb) guest_callback(cc, cb, ch, kErrNone);
    });
    c.r[3] = kErrNone;
}

// ---- Mii data kept in the remote: an empty memory (RFL finds no valid block and goes on without)
void WPADReadFaceData(Cpu& c) {  // (chan, dst, size, src, cb) -> error
    const uint32_t ch = c.r[3];
    if (!here(ch)) {
        c.r[3] = kErrNoController;
        return;
    }
    if ((c.r[5] & 0xFFFF) && !guest_range_ok(c.r[4], c.r[5] & 0xFFFF)) {  // (cleared through into the host's memory)
        c.r[3] = kErrInvalid;
        return;
    }
    if (c.r[5] & 0xFFFF) std::memset(rt::guest_ptr(cached_view(c.r[4])), 0, c.r[5] & 0xFFFF);
    later(c.r[7], ch, kErrNone);
    c.r[3] = kErrNone;
}

// ---- MotionPlus (Wii Sports Resort): on every remote, off until KPAD turns it on. A change of mode
// takes a few reports, then the extension callback says what the remote is now, then the
// caller's callback. From one on mode to another, it goes off first (as WPAD insists).
void WPADiGetMplsStatus(Cpu& c) {
    const uint32_t ch = c.r[3] & 3;
    c.r[3] = here(ch) && motion_plus_dev(g_ch[ch].dev) ? g_ch[ch].mpls : 0;
}
void WPADiControlMpls(Cpu& c) {  // (chan, mode, cb) -> error
    const uint32_t ch = c.r[3] & 3, mode = c.r[4] & 0xFF, cb = c.r[5];
    Channel& p = g_ch[ch];
    uint32_t result = kErrNone;
    const bool known = mode == kMplsOff || mode == kMplsAlone || mode == kMplsNunchuk || mode == kMplsClassic;
    if (!here(ch)) {
        result = kErrNoController;
    } else if (!p.motion_plus_available && mode != kMplsOff && mode != kMplsCheck) {
        result = kErrInvalid;
    } else if (p.mpls_due) {
        result = kErrBusy;
    } else if (mode == p.mpls || mode == kMplsCheck) {
        result = kErrNone;
    } else if (!known || (p.mpls != kMplsOff && mode != kMplsOff)) {
        result = kErrInvalid;
    } else {
        p.mpls_to = static_cast<uint8_t>(mode);
        p.mpls_cb = cb;
        p.mpls_due = time_base() + kTimerHz / 20;  // 50 ms
        c.r[3] = kErrNone;
        return;
    }
    later(cb, ch, result);
    c.r[3] = result;
}
void WPADiGetMplsCalibration(Cpu& c) {  // (chan, WPADMplsCalibration* fast, * slow): zero, scale for pitch, yaw, roll; degrees
    const auto put = [](uint32_t at, float scale, int degrees) {
        if (!at) return;
        for (uint32_t i = 0; i < 3; ++i) {
            rt::poke32(at + 8 * i, std::bit_cast<uint32_t>(static_cast<float>(m::kGyroZero)));
            rt::poke32(at + 8 * i + 4, std::bit_cast<uint32_t>(scale));
        }
        rt::poke32(at + 24, static_cast<uint32_t>(degrees));
    };
    put(c.r[4], m::kGyroFastScale, m::kGyroFastDegrees);
    put(c.r[5], m::kGyroSlowScale, m::kGyroSlowDegrees);
}

// ---- the Balance Board's extension memory and control (Wii Fit 801535D4-80153814, Wii Fit Plus
// 8016144C-801616F8): reads of A400xx served from the board's memory, their callback (chan, result)
// after, as the remote's answer would come.
bool board_here(uint32_t ch) { return here(ch) && g_ch[ch].is_board; }
void WPADGetBLReg(Cpu& c) {  // (chan, u8* out, addr, cb): one register, A40020-A40023 or A400F1-A400F5
    const uint32_t ch = c.r[3], out = c.r[4], addr = c.r[5], cb = c.r[6];
    if (!((addr >= 0x20 && addr < 0x24) || (addr >= 0xF1 && addr < 0xF6))) {
        c.r[3] = kErrBusy;  // (WPAD's -2 for an address it doesn't read)
        return;
    }
    if (!board_here(ch)) {
        c.r[3] = kErrNoController;
        return;
    }
    rt::poke8(out, g_board_memory[addr]);
    if (board_log()) rt::log("board: WPADGetBLReg %02X -> %02X", addr, g_board_memory[addr]);
    later(cb, ch, kErrNone);
    c.r[3] = kErrNone;
}
void WPADGetBLCalibration(Cpu& c) {  // (chan, u8* out, addr, len, cb): within A40024-A4003F or A40050-A4006F
    const uint32_t ch = c.r[3], out = c.r[4], addr = c.r[5], len = c.r[6] & 0xFFFF, cb = c.r[7];
    const uint32_t last = addr + len - 1;  // (an address near 2^32 wraps it: last < addr is refused too)
    if (!len || last < addr || !((addr >= 0x24 && last < 0x40) || (addr >= 0x50 && last < 0x70))) {
        c.r[3] = kErrBusy;
        return;
    }
    if (!board_here(ch)) {
        c.r[3] = kErrNoController;
        return;
    }
    for (uint32_t i = 0; i < len; ++i) rt::poke8(out + i, g_board_memory[addr + i]);
    if (board_log()) rt::log("board: WPADGetBLCalibration %02X, %u bytes", addr, len);
    later(cb, ch, kErrNone);
    c.r[3] = kErrNone;
}
void WPADControlBLC(Cpu& c) {  // (chan, cmd, cb): the board's sensors on (0xAA) or off (0x55), or 0
    const uint32_t ch = c.r[3], cmd = c.r[4] & 0xFF;
    // As WPAD: no board, or a command it doesn't know (WPAD_ERR_BUSY), and the callback hears it too.
    if (!board_here(ch) || (cmd != 0 && cmd != 0x55 && cmd != 0xAA)) {
        const uint32_t error = board_here(ch) ? kErrBusy : kErrNoController;
        later(c.r[5], ch, error);
        c.r[3] = error;
        return;
    }
    if (board_log()) rt::log("board: WPADControlBLC %02X", cmd);
    later(c.r[5], ch, kErrNone);
    c.r[3] = kErrNone;
}
void WPADIsRegisteredBLC(Cpu& c) { c.r[3] = board_present() ? 1 : 0; }

// ---- the tables: by SDK name (sdk.hpp: each game's addresses from sdk_symbols.inc).
constexpr Hle kReplacements[] = {
    {"WPADInit", WPADInit},
    {"WPADStartSimpleSync", returns_zero},
    {"WPADStartFastSimpleSync", returns_zero},
    {"WPADStopSimpleSync", returns_zero},
    {"WPADStartClearDevice", returns_zero},
    {"WPADSetSimpleSyncCallback", WPADSetSimpleSyncCallback},
    {"WPADSetClearDeviceCallback", WPADSetClearDeviceCallback},
    {"WPADRegisterAllocator", nothing},
    {"WPADGetWorkMemorySize", WPADGetWorkMemorySize},
    {"WPADGetStatus", WPADGetStatus},
    {"WPADGetAddress", WPADGetAddress},
    {"WPADGetSensorBarPosition", WPADGetSensorBarPosition},
    {"WPADGetAccGravityUnit", WPADGetAccGravityUnit},
    {"WPADDisconnect", WPADDisconnect},
    {"WPADProbe", WPADProbe},
    {"WPADSetSamplingCallback", WPADSetSamplingCallback},
    {"WPADSetConnectCallback", WPADSetConnectCallback},
    {"WPADSetExtensionCallback", WPADSetExtensionCallback},
    {"WPADGetDataFormat", WPADGetDataFormat},
    {"WPADSetDataFormat", WPADSetDataFormat},
    {"WPADGetInfoAsync", WPADGetInfoAsync},
    {"WPADControlMotor", WPADControlMotor},
    {"WPADEnableMotor", WPADEnableMotor},
    {"WPADIsMotorEnabled", WPADIsMotorEnabled},
    {"WPADSaveConfig", WPADSaveConfig},
    {"WPADRead", WPADRead},
    {"WPADIsSpeakerEnabled", WPADIsSpeakerEnabled},
    {"WPADControlSpeaker", WPADControlSpeaker},
    {"WPADGetSpeakerVolume", WPADGetSpeakerVolume},
    {"WPADSetSpeakerVolume", WPADSetSpeakerVolume},
    {"WPADCanSendStreamData", WPADCanSendStreamData},
    {"WPADSendStreamData", WPADSendStreamData},
    {"WPADGetDpdSensitivity", WPADGetDpdSensitivity},
    {"WPADSetSensorBarPower", WPADSetSensorBarPower},
    {"WPADIsDpdEnabled", WPADIsDpdEnabled},
    {"WPADControlDpd", WPADControlDpd},
    {"WPADReadFaceData", WPADReadFaceData},
    {"WPADGetRadioSensitivity", WPADGetRadioSensitivity},
    {"WPADSetAutoSleepTime", nothing},
    {"WPADiGetMplsStatus", WPADiGetMplsStatus},
    {"WPADiControlMpls", WPADiControlMpls},
    {"WPADiGetMplsCalibration", WPADiGetMplsCalibration},
    {"WPADSetCallbackByKPAD", nothing},
    {"WPADControlBLC", WPADControlBLC},
    {"WPADGetBLReg", WPADGetBLReg},
    {"WPADGetBLCalibration", WPADGetBLCalibration},
    {"WPADIsRegisteredBLC", WPADIsRegisteredBLC},
    {"WPADRegisterBLCWorkarea", nothing},
    {"WPAD_WUDSettingBranch", returns_one},  // Wii Sports Resort's: a one-instruction branch into WUD
};

std::span<const rt::Provided> provided() {
    static const auto list = resolve(kReplacements);
    return list;
}

}  // namespace

std::span<const rt::Provided> wpad_replacements() {
    g_resort = game().sdk == Sdk::rvl_2009;
    return provided();
}

}  // namespace fit
