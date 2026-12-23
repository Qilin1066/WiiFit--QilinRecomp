// The Android touch controls (tools/player-kit/android, TouchLayout.java) as
// the player's controls: each of the overlay's buttons is one of settings.hpp's
// Controls, held as its key would be, its stick is the Nunchuk's, or the
// cross pad's without one, and its Lean pad is the simulated Balance Board's
// centre of balance, as the left stick leans it on the desktop (Step off,
// Push down and the board's button are its controls too). Checked without
// Android or game data (fit/tests/touch_test.cpp); android_touch.cpp keeps
// what the overlay holds, and controls.cpp adds it to player one's.
//
// Runtime code: no std::format (macOS 10.15).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>

#include "settings.hpp"

namespace fit {

// The overlay's controls, as TouchLayout.java numbers them (the same bits there).
enum : uint32_t {
    kTouchA = 1u << 0, kTouchB = 1u << 1, kTouchOne = 1u << 2, kTouchTwo = 1u << 3,
    kTouchPlus = 1u << 4, kTouchMinus = 1u << 5, kTouchHome = 1u << 6, kTouchC = 1u << 7, kTouchZ = 1u << 8,
    kTouchSwingLeft = 1u << 9, kTouchSwingRight = 1u << 10, kTouchSwingUp = 1u << 11, kTouchSwingDown = 1u << 12,
    kTouchThrust = 1u << 13, kTouchNunchukThrust = 1u << 14, kTouchFlick = 1u << 15, kTouchShake = 1u << 16,
    kTouchTwistLeft = 1u << 17, kTouchTwistRight = 1u << 18, kTouchTiltForward = 1u << 19, kTouchTiltBack = 1u << 20,
    kTouchSideways = 1u << 21, kTouchRecentre = 1u << 22,
    kTouchStepOff = 1u << 23, kTouchPushDown = 1u << 24, kTouchBoardButton = 1u << 25,
    kTouchLeftFootOff = 1u << 26, kTouchRightFootOff = 1u << 27, kTouchHipsClockwise = 1u << 28, kTouchHipsAnticlockwise = 1u << 29,
    kTouchJog = 1u << 30, kTouchNunchukPlug = 1u << 31,
};
// The overlay's controls past the first word's 32 (TouchLayout.java's MORE_ bits, sent on their own).
enum : uint32_t { kTouchMoreMarch = 1u << 0, kTouchMoreJump = 1u << 1, kTouchMorePreset = 1u << 2 };

// What the overlay holds: its buttons, its stick and its Lean pad, each from
// -100 to 100 (y up; the Lean pad's up is leaning forward).
struct TouchState {
    uint32_t buttons = 0;
    int stick_x = 0, stick_y = 0;
    int lean_x = 0, lean_y = 0;
    uint32_t more = 0;  // kTouchMore bits
};

// The same as the player's controls: bit(Control) for each held (more than
// 32 controls), the Nunchuk's stick, -1 to 1 (y up; 0 without a Nunchuk), and
// the board's centre of balance, -1 to 1 (x right, y to the front).
struct TouchHeld {
    uint64_t controls = 0;
    float stick_x = 0, stick_y = 0;
    float lean_x = 0, lean_y = 0;
};

inline TouchHeld touch_held(const TouchState& t, bool nunchuk) {
    static constexpr struct {
        uint32_t touch;
        Control control;
    } kMap[] = {
        {kTouchA, kCtlA}, {kTouchB, kCtlB}, {kTouchOne, kCtlOne}, {kTouchTwo, kCtlTwo}, {kTouchPlus, kCtlPlus},
        {kTouchMinus, kCtlMinus}, {kTouchHome, kCtlHome}, {kTouchC, kCtlC}, {kTouchZ, kCtlZ},
        {kTouchSwingLeft, kCtlSwingLeft}, {kTouchSwingRight, kCtlSwingRight}, {kTouchSwingUp, kCtlSwingUp},
        {kTouchSwingDown, kCtlSwingDown}, {kTouchThrust, kCtlThrust}, {kTouchNunchukThrust, kCtlNunchukThrust},
        {kTouchFlick, kCtlFlick}, {kTouchShake, kCtlShake}, {kTouchTwistLeft, kCtlTwistLeft},
        {kTouchTwistRight, kCtlTwistRight}, {kTouchTiltForward, kCtlTiltForward}, {kTouchTiltBack, kCtlTiltBack},
        {kTouchSideways, kCtlSideways}, {kTouchRecentre, kCtlRecentre}, {kTouchStepOff, kCtlStepOff},
        {kTouchPushDown, kCtlPushDown}, {kTouchBoardButton, kCtlBoardButton},
        {kTouchLeftFootOff, kCtlLeftFootOff}, {kTouchRightFootOff, kCtlRightFootOff}, {kTouchHipsClockwise, kCtlHipsClockwise},
        {kTouchHipsAnticlockwise, kCtlHipsAnticlockwise}, {kTouchJog, kCtlJog}, {kTouchNunchukPlug, kCtlNunchukPlug},
    };
    TouchHeld out;
    for (const auto& m : kMap)
        if (t.buttons & m.touch) out.controls |= uint64_t{1} << m.control;
    // (Marching and jumping on the board, and its next exercise mapping: Rhythm Parade, Obstacle Course
    // and Ski Jump had no touch control at all.)
    static constexpr struct {
        uint32_t touch;
        Control control;
    } kMore[] = {{kTouchMoreMarch, kCtlMarch}, {kTouchMoreJump, kCtlJump}, {kTouchMorePreset, kCtlBoardPreset}};
    for (const auto& m : kMore)
        if (t.more & m.touch) out.controls |= uint64_t{1} << m.control;
    const auto limit = [](int v) { return v < -100 ? -100 : v > 100 ? 100 : v; };
    // The Lean pad: within a circle, as the stick's.
    const float lx = float(limit(t.lean_x)), ly = float(limit(t.lean_y)), lean = std::sqrt(lx * lx + ly * ly);
    const float divisor = lean > 100.0f ? lean : 100.0f;
    out.lean_x = lx / divisor, out.lean_y = ly / divisor;
    const int x = limit(t.stick_x), y = limit(t.stick_y);
    if (nunchuk) {
        out.stick_x = float(x) / 100.0f, out.stick_y = float(y) / 100.0f;
        return out;
    }
    // No Nunchuk: the cross pad, eight ways, once the stick is 40% out; an
    // axis counts within 67.5 degrees of it (sin 22.5 degrees: 0.38).
    const float length = std::sqrt(float(x * x + y * y));
    if (length >= 40.0f) {
        if (float(std::abs(x)) >= 0.38f * length) out.controls |= uint64_t{1} << (x < 0 ? kCtlLeft : kCtlRight);
        if (float(std::abs(y)) >= 0.38f * length) out.controls |= uint64_t{1} << (y < 0 ? kCtlDown : kCtlUp);
    }
    return out;
}

}  // namespace fit
