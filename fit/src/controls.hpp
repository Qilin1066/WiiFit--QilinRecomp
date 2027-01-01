// The players' controls, turned each poll into what their Wii Remotes do
// (input.hpp, for wpad.cpp): which controller is whose, the bindings
// (settings.hpp), the pointer, the twist, the strokes, a motion controller's
// sensors, and the scripted input of runs without a player (FIT_INPUT,
// FIT_POINTER and their second player's FIT_INPUT2, FIT_POINTER2).
//
// Players: with second_player off, every controller and the keyboard and
// mouse play the first Wii Remote. Otherwise the keyboard and mouse are
// always player one's, and the controllers go to players by the order each
// first had a button pressed (second_player's "second controller": the
// first is player one's too; "first controller": it is player two's), up
// to four, or as the settings choose them (controller1-4).
//
// Runtime code: no std::format (macOS 10.15).
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "board.hpp"
#include "motion.hpp"
#include "settings.hpp"

namespace qilin::host {
class Display;
}

namespace fit {

class Controls {
public:
    // Reads FIT_INPUT, FIT_INPUT2, FIT_POINTER, FIT_POINTER2.
    Controls();
    // The bindings' keys looked up (again after the menu changes them).
    void look_up(const Settings& s, const qilin::host::Display* display);
    // After a poll: every remote's input from its player's controls. `seconds`: game time,
    // for the scripts.
    void update(const Settings& s, qilin::host::Display* display, double seconds);
    // Every control let go (the menu open, the app in the background); after it, nothing
    // counts until everything has been let go.
    void release_all(qilin::host::Display* display);

private:
    struct Input {
        Binding::Kind kind;
        uint32_t pad;
        int key;
    };
    struct Press {
        double at, length;
        uint32_t button;    // a pad button
        uint64_t controls;  // or a Wii Remote control (bit(Control))
    };
    struct Point {
        double at;
        float x, y;
        bool glide = false;  // (FIT_STICK: moves evenly on to the next point, rather than jumping there)
    };
    // One player's state between polls.
    struct Player {
        float point_x = 0, point_y = 0;
        motion::LightPair lights;     // the sensor bar's, as a real remote's camera last saw them
        float wheel_twist = 0;
        bool sideways = false;
        uint32_t controller_instance = 0;
        uint64_t held_before = 0;     // the controls held at the last update
        uint32_t recentre_seq = 0;
        motion::GestureCommand wind[2];
        uint32_t strike_seq[2] = {0, 0};
        motion::GestureCommand strike[2];
        // A motion controller: its readings turned to 200 a second, the pointer's turning, and
        // its tilt (from gravity) for the twist.
        uint32_t motion_instance = 0;
        uint64_t real_ns = 0;
        double real_due = 0;
        motion::Vec3 real_force{0, 0, 1}, real_rate;
        float real_roll = 0;
        bool real = false;
        // The mouse (where it was last, and where it was when the board's mouse lean was pressed)
        // and a motion controller's gravity, in SDL's axes, for leaning the simulated board.
        float mouse_x = 0, mouse_y = 0, lean_x0 = 0, lean_y0 = 0;
        uint32_t board_motion_instance = 0;
        motion::Vec3 pad_gravity{0, 1, 0};
        float board_off = 0, board_push = 0;  // stepped off and pushing down (0 to 1), at the last update
        float foot_off[2] = {0, 0};           // the left and right feet off the board (0 to 1), likewise
        double hip_turns = 0;                 // the hips' circle (turns from the front)
        double board_seconds = -1;            // the game's time at the last update (the circle's step)
        bool nunchuk_in = false;              // plugged in by its control (nunchuk = game)
        bool hips_circling = false;           // the hips' circle held at the last update
        double march_phase = 0;               // marching in place: steps (two a cycle)
        double jump_at = -1;                  // the jump control's press (the game's time), -1 for none
        double flap_at = -1;                  // the flap control let go (the arms swung down), -1 for none
        board::LeanFilter lean_filter;        // the exercise mapping's smoothing of the stick's lean
    };
    // The board's exercise mapping: the settings' (as last seen), or the one its control moved on to since.
    unsigned preset_setting_ = ~0u;
    int preset_cycled_ = -1;
    unsigned stage_changes_ = 0;  // input.hpp's g_stage_changes when last looked at
    bool scene_nunchuk_ = false;  // the Nunchuk plugged in for the scene (taken out as it ends)
    bool scene_sideways_ = false;  // the remote turned sideways for the scene (turned back as it ends)
    // A real board's reports as last seen, and when they last moved on (a board whose link stalled).
    uint32_t board_reports_ = 0;
    double board_reports_at_ = -1;
    std::vector<Input> bindings_[kControlCount];
    std::vector<Press> presses_[2];
    std::vector<Point> points_[2];
    std::vector<Point> stick_;  // FIT_STICK: player one's left stick, scripted
    bool scripted_second_ = false;
    bool wait_release_ = false;
    std::optional<std::chrono::steady_clock::time_point> waiting_since_;  // ... since something has been held on
    bool focused_ = true;  // the window had the input focus at the last update
    int scene_ = -1;       // the game's scene at the last update (logged as it changes)
    std::array<Player, 4> players_;

    uint64_t controls_held(const std::vector<Input>* b, uint32_t pad_buttons, const qilin::host::Display* display, bool keys) const;
};

}  // namespace fit
