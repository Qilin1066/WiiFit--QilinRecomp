// The Android touch controls' bridge (fit/src/android_touch.cpp) and their
// mapping to the player's controls (touch.hpp), with no Android, window or disc.
#include <cstdio>

#include "android_touch.hpp"

namespace touch = fit::android_touch;
using namespace fit;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}
constexpr uint64_t bit(Control c) { return uint64_t{1} << c; }
// What the overlay sends: its buttons, stick and Lean pad.
void input(int buttons, int x, int y, int lean_x = 0, int lean_y = 0) { touch::set_input(buttons, x, y, lean_x, lean_y); }
}  // namespace

int main() {
    // Off until the launcher's choice and the app's resume arrive, and blocked until the main thread first ticks.
    input(kTouchA, 0, 0);
    check(touch::held(false).controls == 0, "nothing reaches the game before the overlay is configured and resumed");
    touch::configure(true, true);
    touch::set_resumed(true);
    touch::update_ui(false, false);
    input(kTouchA | kTouchB | kTouchOne | kTouchTwo | kTouchPlus | kTouchMinus | kTouchHome, 0, 0);
    check(touch::held(false).controls == (bit(kCtlA) | bit(kCtlB) | bit(kCtlOne) | bit(kCtlTwo) | bit(kCtlPlus) | bit(kCtlMinus) | bit(kCtlHome)),
          "the remote's buttons are its controls");
    input(kTouchSwingLeft | kTouchThrust | kTouchFlick | kTouchShake | kTouchTwistRight | kTouchTiltBack | kTouchSideways |
                         kTouchRecentre, 0, 0);
    check(touch::held(false).controls == (bit(kCtlSwingLeft) | bit(kCtlThrust) | bit(kCtlFlick) | bit(kCtlShake) | bit(kCtlTwistRight) |
                                          bit(kCtlTiltBack) | bit(kCtlSideways) | bit(kCtlRecentre)),
          "the motion shortcuts are the desktop's controls, drawn back while held and struck when let go");
    input(kTouchC | kTouchZ | kTouchNunchukThrust, 60, -80);
    TouchHeld h = touch::held(true);
    check(h.controls == (bit(kCtlC) | bit(kCtlZ) | bit(kCtlNunchukThrust)) && h.stick_x == 0.6f && h.stick_y == -0.8f,
          "with a Nunchuk the stick is its stick, with C, Z and its thrust");
    check(touch::ui_state() == 2, "the overlay is told the remote has a Nunchuk (C and Z shown)");
    input(0, 100, 0);
    h = touch::held(false);
    check(h.controls == bit(kCtlRight) && h.stick_x == 0 && h.stick_y == 0 && touch::ui_state() == 0,
          "without a Nunchuk the stick is the cross pad");
    input(0, -71, 71);
    check(touch::held(false).controls == (bit(kCtlLeft) | bit(kCtlUp)), "the cross pad's diagonals");
    input(0, 92, -30);
    check(touch::held(false).controls == bit(kCtlRight), "near an axis, one direction only");
    input(0, 20, 30);
    check(touch::held(false).controls == 0, "a stick near its middle presses no direction");
    input(0, 500, -500);
    h = touch::held(true);
    check(h.stick_x == 1.0f && h.stick_y == -1.0f, "the stick is clamped");

    // The Balance Board: the Lean pad is its centre of balance, whatever the stick is doing.
    input(kTouchStepOff | kTouchPushDown | kTouchBoardButton, 0, 0);
    check(touch::held(false).controls == (bit(kCtlStepOff) | bit(kCtlPushDown) | bit(kCtlBoardButton)),
          "Step off, Push down and the board's button are the desktop's board controls");
    // March, Jump and the next exercise mapping, past the first 32 buttons: sent apart, and let go with the rest.
    input(0, 0, 0);
    touch::set_more(int(kTouchMoreMarch | kTouchMoreJump | kTouchMorePreset));
    check(touch::held(false).controls == (bit(kCtlMarch) | bit(kCtlJump) | bit(kCtlBoardPreset)),
          "March, Jump and the board's next mapping are the desktop's controls");
    touch::set_resumed(false);
    touch::set_resumed(true);
    check(touch::held(false).controls == 0, "the controls past the first 32 are let go in the background too");
    input(kTouchNunchukPlug, 0, 0);
    check(touch::held(false).controls == bit(kCtlNunchukPlug), "the 32nd button (the Nunchuk's plug) is a control too");
    input(0, 100, 0, -50, 25);
    h = touch::held(false);
    check(h.controls == bit(kCtlRight) && h.lean_x == -0.5f && h.lean_y == 0.25f, "the Lean pad leans the board, the stick is the cross pad still");
    input(0, 0, 0, 100, 100);
    h = touch::held(true);
    check(h.lean_x > 0.70f && h.lean_x < 0.71f && h.lean_y > 0.70f && h.lean_y < 0.71f && h.stick_x == 0,
          "a diagonal lean stays within the board's circle");
    input(0, 0, 0, -127, 0);
    check(touch::held(false).lean_x == -1.0f, "the Lean pad is clamped");
    input(0, 0, 0);
    h = touch::held(false);
    check(h.lean_x == 0 && h.lean_y == 0, "a finger lifted from the Lean pad stands in the middle again");

    // Tap: a touch on the picture aims, and clicks (A) unless the overlay says "aim".
    check(touch::tap_clicks(), "a tap clicks by default (as on iPadOS)");
    touch::configure(true, false);
    check(!touch::tap_clicks() && touch::held(false).controls == 0, "Tap: aim leaves the click out, and changing it lets go of everything");
    touch::configure(false, false);
    check(touch::tap_clicks(), "with the touch controls off, a touch is the mouse it always was");

    // Settings: the menu has the input while it's open, and until the main thread has seen the request.
    touch::configure(true, true);
    input(kTouchA, 0, 0);
    touch::request_menu();
    touch::update_ui(false, false);
    check(touch::held(false).controls == 0, "a pending Settings request holds the game's input back");
    check(touch::take_menu_request() && !touch::take_menu_request(), "the Settings button toggles the menu once");
    touch::update_ui(true, true);
    check(touch::ui_state() == 1 && touch::held(false).controls == 0, "the open menu takes every touch, and lets the held ones go");
    touch::update_ui(false, false);
    input(kTouchB, 0, 0);
    check(touch::held(false).controls == bit(kCtlB), "closed again, the overlay plays");
    touch::set_resumed(false);
    check(touch::held(false).controls == 0, "in the background nothing is held");
    touch::set_resumed(true);
    check(touch::held(false).controls == 0, "back in front, nothing held before is held still");
    touch::configure(false, true);
    input(kTouchA, 100, 0);
    check(touch::held(false).controls == 0, "with the touch controls off, the overlay holds nothing (a controller plays)");
    touch::request_menu();
    check(touch::take_menu_request(), "Settings works with the touch controls off too");
    return failures ? 1 : 0;
}
