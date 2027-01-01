// MotionPlus extension changes and sustained virtual gyro through WPAD's public entry points.
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "board.hpp"
#include "boot.hpp"
#include "controls.hpp"
#include "hud.hpp"
#include "input.hpp"
#include "motion.hpp"
#include "os.hpp"

namespace rt = qilin::rt;

namespace qilin::gen {
extern const rt::FunctionEntry kFunctions[] = {{0, nullptr}};
extern const unsigned kFunctionCount = 0;
extern const rt::ReplacedEntry kReplaced[] = {{0, nullptr, false}};
extern const unsigned kReplacedCount = 0;
}

namespace {
constexpr uint32_t kCallback = 0x80010000, kStatus = 0x80020000;
std::vector<uint32_t> extensions;
int failures = 0;
void extension(rt::Cpu& c) { extensions.push_back(c.r[4]); }
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}
void call(rt::Cpu& c, const char* name, uint32_t arg = 0, uint32_t extra = 0) {
    c.r[3] = 0;
    c.r[4] = arg;
    c.r[5] = extra;
    for (const auto& p : fit::wpad_replacements()) {
        if (std::strcmp(p.name, name) == 0) {
            p.fn(c);
            return;
        }
    }
    rt::fatal(&c, "missing WPAD entry %s", name);
}
// An entry the game's SDK has (sdk_symbols.inc): neither Wii Fit links MotionPlus's (WPADiControlMpls).
bool has(const char* name) {
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, name) == 0) return true;
    return false;
}
void sample(rt::Cpu& c, int milliseconds = 8) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    fit::deliver_interrupts_idle(c);
}
}

int main() {
    const rt::FunctionEntry functions[] = {{kCallback, extension}};
    rt::init({functions, {}});
    rt::Cpu c = rt::new_cpu();
    c.r[1] = 0x817F0000;
    fit::g_remote_input[0].present = true;
    fit::g_remote_input[0].nunchuk = true;
    call(c, "WPADInit");
    call(c, "WPADSetExtensionCallback", kCallback);
    call(c, "WPADSetConnectCallback", kCallback);
    fit::deliver_interrupts_idle(c);
    // The remote connects a moment after WPADInit (wpad.cpp's kFirstConnect): wait for it, up to 5 s.
    for (int i = 0; i < 100; ++i) {
        call(c, "WPADProbe", kStatus);
        if (c.r[3] == 0) break;
        sample(c, 50);
    }
    check(c.r[3] == 0, "the remote connects");
    const bool mpls = has("WPADiControlMpls");
    if (!mpls) std::printf("(no WPADiControlMpls in this game: MotionPlus's checks left out)\n");
    if (mpls) {
        call(c, "WPADiControlMpls", 5);
        sample(c, 60);
        call(c, "WPADProbe", kStatus);
        check(rt::peek32(kStatus) == 6, "MotionPlus passes the Nunchuk through");

        extensions.clear();
        fit::g_remote_input[0].nunchuk = false;
        sample(c);
        call(c, "WPADProbe", kStatus);
        check(rt::peek32(kStatus) == 5 && extensions == std::vector<uint32_t>{255, 5},
              "unplugging the Nunchuk updates the probe and extension callbacks while MotionPlus is active");
        extensions.clear();
        fit::g_remote_input[0].nunchuk = true;
        sample(c);
        call(c, "WPADProbe", kStatus);
        check(rt::peek32(kStatus) == 6 && extensions == std::vector<uint32_t>{255, 6},
              "plugging the Nunchuk back in restores passthrough without reconnecting the remote");

        call(c, "WPADSetDataFormat", 16);
        fit::g_remote_input[0].turn = {0, 0, -fit::motion::kPi};
        for (int i = 0; i < 100; ++i) sample(c);
        call(c, "WPADRead", kStatus);
        check(rt::peek16(kStatus + 0x3A) > fit::motion::kGyroZero + 3000,
              "a held stick keeps producing gyro yaw after the remote turns beyond the screen");
        fit::g_remote_input[0].turn = {};
        for (int i = 0; i < 20; ++i) sample(c);
        call(c, "WPADRead", kStatus);
        check(rt::peek16(kStatus + 0x3A) == fit::motion::kGyroZero, "releasing the stick stops the gyro");
    }
    if (!mpls) call(c, "WPADSetDataFormat", 5);  // (the Nunchuk's with the pointer, FS_ACC_DPD: MotionPlus's 16 otherwise)
    fit::g_remote_input[0].native = true;
    fit::g_remote_input[0].motion_plus = true;
    fit::g_remote_input[0].dots[0] = {308, 598, 1};
    fit::g_remote_input[0].nunchuk_force = {0.5, 0, 1};
    call(c, "WPADControlDpd", 3);
    sample(c);
    call(c, "WPADRead", kStatus);
    check(rt::peek16(kStatus + 8) == 308 && rt::peek16(kStatus + 10) == 598 && rt::peek16(kStatus + 12) == 1,
          "a physical IR dot reaches the guest without virtual pointer movement");
    check(int16_t(rt::peek16(kStatus + 0x2A)) == -100, "the physical Nunchuk's acceleration reaches the guest");
    // A picture shown half as wide again: the game's own pointer is where the player points on it, half as far
    // out again from the middle, for a virtual remote (the mouse, a pad) and for a real one's own dots.
    {
        auto& in = fit::g_remote_input[0];
        const auto before = in;
        in.dots = {}, in.point_x = 0.3f, in.point_y = 0.2f, in.turn = {}, ++in.recentre_seq;
        const auto pointer = [&](double& x, double& y) {
            for (int i = 0; i < 40; ++i) sample(c);
            call(c, "WPADRead", kStatus);
            std::array<fit::motion::Dot, 4> dots{};
            for (uint32_t i = 0; i < 4; ++i)
                if (rt::peek16(kStatus + 8 + 8 * i + 4)) dots[i] = {rt::peek16(kStatus + 8 + 8 * i), rt::peek16(kStatus + 8 + 8 * i + 2), 1};
            x = y = 9;
            fit::motion::dots_pointer(dots, fit::kpad_sensor_height(0), x, y);
            std::printf("  the game's pointer: %.3f %.3f\n", x, y);
        };
        const auto is = [](double x, double y, double want) { return std::fabs(x - want) < 0.02 && std::fabs(y + 0.2) < 0.02; };
        double x = 0, y = 0;
        in.native = false, pointer(x, y);
        check(is(x, y, 0.3), "the game's pointer is where the player points");
        fit::hud::set_shown(1.5f), pointer(x, y);
        check(is(x, y, 0.45), "... on a wider picture too");
        in.native = true, in.dots = fit::motion::camera(fit::motion::aim(0.3, -0.2, 0, fit::kpad_sensor_height(0))), pointer(x, y);
        check(is(x, y, 0.45), "... and with a real remote");
        float ax = 9, ay = 9;
        const auto hand = [&] { return fit::hud::aim_of(0, ax, ay) && std::fabs(ax - x) < 0.01 && std::fabs(ay + y) < 0.01; };
        check(hand(), "the hand is looked for there");
        fit::hud::set_shown(1.0f), pointer(x, y);
        check(is(x, y, 0.3), "a real remote at the console's own shape: as its camera sees it");
        const auto hand_x = [&] { return fit::hud::aim_of(0, ax, ay) ? ax : 0.0f; };
        // A pad's stick turns the remote itself: the hand is looked for where that points.
        in.native = false, in.point_x = in.point_y = 0, ++in.recentre_seq, pointer(x, y);
        check(hand() && std::fabs(ax) < 0.02, "a pad's pointer in the middle");
        // (It turns by the clock: held until the hand has moved, not for a number of samples, which on a slow
        // computer are long enough to turn it off the screen.)
        in.turn = {0, 0, -0.1};
        for (int i = 0; i < 2000 && hand_x() < 0.15f; ++i) sample(c);
        in.turn = {}, pointer(x, y);
        check(hand() && ax > 0.1f, "... and turned by its stick");
        call(c, "WPADControlDpd", 0), sample(c);
        check(!fit::hud::aim_of(0, ax, ay), "a game that turned the camera off has no hand to look for");
        call(c, "WPADControlDpd", 3), sample(c);
        in = before;
    }
    // WPADGetInfo's battery: a real remote's as it reports it, a remote that tells none full.
    constexpr uint32_t kInfo = kStatus + 0x200;
    fit::g_remote_input[0].battery = 20;
    call(c, "WPADGetInfoAsync", kInfo);
    check(c.r[3] == 0 && (rt::peek16(kInfo + 20) >> 8) == 1 && rt::peek32(kInfo + 12) == 1 && rt::peek32(kInfo + 16) == 0,
          "a real remote at 20% reads one bar, low");
    fit::g_remote_input[0].battery = -1;
    call(c, "WPADGetInfoAsync", kInfo);
    check(c.r[3] == 0xFFFFFFFEu, "a second WPADGetInfoAsync before the first's answer is busy, as WPAD's");
    fit::deliver_interrupts_idle(c);
    call(c, "WPADGetInfoAsync", kInfo);
    check((rt::peek16(kInfo + 20) >> 8) == 4 && rt::peek32(kInfo + 12) == 0, "a remote that tells no battery reads full");
    if (mpls) {
        fit::g_remote_input[0].motion_plus = false;
        sample(c);
        call(c, "WPADiControlMpls", 4);
        check(c.r[3] == 0xFFFFFFFCu, "a physical remote without MotionPlus reports that hardware limitation");
        fit::Controls controls;
        controls.release_all(nullptr);
        sample(c);
        call(c, "WPADiControlMpls", 4);
        check(c.r[3] == 0xFFFFFFFCu, "releasing controls for F1 preserves the physical remote's capabilities");
    }
    // A format set on an empty channel is refused and not kept (WPAD's check comes first).
    c.r[3] = 2, c.r[4] = 5;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADSetDataFormat") == 0) p.fn(c);
    const uint32_t refused = c.r[3];
    c.r[3] = 2;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADGetDataFormat") == 0) p.fn(c);
    check(refused == 0xFFFFFFFFu && c.r[3] == 0, "WPADSetDataFormat on an empty channel changes nothing");
    // The board's calibration read: a range that wraps past 2^32 is refused, not read from far past
    // the board's 256 bytes of memory (the check is made before the board's presence).
    c.r[3] = fit::board::kChannel, c.r[4] = kStatus, c.r[5] = 0xFFFFFFF0u, c.r[6] = 0x20, c.r[7] = 0;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADGetBLCalibration") == 0) p.fn(c);
    check(c.r[3] == 0xFFFFFFFEu, "WPADGetBLCalibration refuses an address range that wraps");
    // A rumble on when the game disconnects the remote (as it leaves for the Wii Menu) stops.
    c.r[3] = 1;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADEnableMotor") == 0) p.fn(c);
    c.r[3] = 0, c.r[4] = 1;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADControlMotor") == 0) p.fn(c);
    const bool rumbling = fit::g_rumble[0].load();
    c.r[3] = 0;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADDisconnect") == 0) p.fn(c);
    check(rumbling && !fit::g_rumble[0].load(), "WPADDisconnect stops the remote's rumble");
    // A remote that comes on as the game sets its connect callback is taken at the game's next safe
    // point, not left for the poll clock's next tick.
    fit::g_remote_input[1].present = true;
    rt::g_poll_due.store(false);
    c.r[3] = 1, c.r[4] = kCallback;
    for (const auto& p : fit::wpad_replacements())
        if (std::strcmp(p.name, "WPADSetConnectCallback") == 0) p.fn(c);
    check(rt::g_poll_due.load(), "a remote's connect asks for the game's next safe point");
    return failures ? 1 : 0;
}
