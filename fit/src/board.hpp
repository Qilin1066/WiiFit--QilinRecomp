// The Wii Balance Board as the console sees it: a Wii Remote-like device
// whose extension (ID 00 00 A4 20 04 02) reports four load sensors, a
// temperature and the battery, with its calibration in the extension's
// memory (A40000-A400FF). The board is WPAD's device type 3 on channel 3
// (a console keeps it in the fourth slot). wpad.cpp serves WPADRead,
// WPADGetBLReg and WPADGetBLCalibration from this; the real board's
// reports (host/wii_remote) are parsed here too, so both kinds go to the
// game the same way.
//
// The games read it with what WPAD hands them (docs/balance-board.md):
// - WPADBLStatus: WPADStatus (0x2A bytes), then press[4] (u16, raw, in the
//   report's order: top right, bottom right, top left, bottom left), temp
//   (s8) at 0x32 and battery (u8) at 0x33 (Wii Fit 80273D98 reads them from
//   +0x2A, +0x32, +0x33; RP 801A1280 sets the data format, 12, for it).
// - The calibration, A40024-A4003B: for each of 0, 17 and 34 kg, the four
//   sensors' readings (u16 BE, the same order); A4003C-A4003F: a CRC-32 of
//   those 24 bytes, then the registers A40020, A40021 and memory A40060,
//   A40061 (Wii Fit 802742C8 checks it, and stops short of the board's
//   set-up until it matches). A40060 is the temperature the calibration was
//   made at (Wii Fit 80274D5C corrects the weight by the difference).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <string_view>
#include <cstdint>
#include <span>

namespace fit::board {

constexpr uint8_t kDevice = 3;        // WPAD_DEV_BALANCE_CHECKER
constexpr uint32_t kFormat = 12;      // WPAD_FMT_BALANCE_CHECKER
constexpr uint32_t kChannel = 3;      // the board's WPAD channel
constexpr size_t kStatusSize = 0x34;  // WPADBLStatus
constexpr uint8_t kExtensionId[6] = {0x00, 0x00, 0xA4, 0x20, 0x04, 0x02};

// Sensors in the report's (and calibration's) order.
enum Sensor : size_t { kTopRight = 0, kBottomRight = 1, kTopLeft = 2, kBottomLeft = 3 };

// The extension's memory, A40000-A400FF.
using Memory = std::array<uint8_t, 256>;

// The calibration: readings at 0, 17 and 34 kg, per sensor.
struct Calibration {
    std::array<std::array<uint16_t, 4>, 3> at{};  // [0 kg, 17 kg, 34 kg][sensor]
};

// CRC-32 (IEEE, reflected, as zlib's) of the bytes.
uint32_t crc32(std::span<const uint8_t> bytes);
// The checksum the games expect at A4003C, from the rest of the memory.
uint32_t calibration_checksum(const Memory& m);
bool checksum_ok(const Memory& m);

// A simulated board's memory: a plausible calibration (about 100 counts a kilogram on each
// sensor, as real boards have), the registers, the reference temperature, the checksum and the
// extension's ID.
Memory simulated_memory();
Calibration calibration(const Memory& m);

// A reading for a load on one sensor (kg), by the calibration, as the games convert back:
// linear between 0 and 17 kg, and from 17 kg on along the 17-34 kg line.
uint16_t reading(const Calibration& c, size_t sensor, double kg);
// The load the games read from a reading (their conversion, for the tests).
double load(const Calibration& c, size_t sensor, uint16_t reading);

// What stands on the board: `weight` kg with its centre at (x, y), each -1 to 1 (x to the
// right, y to the front, away from the player, as Wii Fit's centre of balance), split over
// the corners as a rigid plate does.
std::array<double, 4> loads(double weight, double x, double y);

// A stick's place (inside its round gate) as a lean (inside the board's square): along each
// direction, as far as the gate reaches is all the way, so a full diagonal is a corner.
void square_lean(float& x, float& y);

// The weight on the simulated board: `weight` kg (20 to 150) less `off` stepped off (0 to 1), and
// pushing down (`push`, 0 to 1) adds up to half as much again.
double simulated_weight(unsigned weight, double off, double push);

// Feet stepped off the board onto the floor (`left_off`, `right_off`, 0 to 1 each, as far as each is
// off): the share of the weight still on the board (both on: 1; one off: a half, the floor taking the
// rest; both: none) and where its centre moves to the right (the foot left on the board stands
// kFootX of the way out to its side).
constexpr double kFootX = 0.45;
double feet_share(double left_off, double right_off, double& x);

// The hips circled (Hula Hoop): the centre of balance on a circle of kHipRadius, `turns` turns from the
// front (clockwise seen from above for more: front, right, back, left).
constexpr double kHipRadius = 0.6;
void hip_circle(double turns, double& x, double& y);

// Ways to stand on the simulated board for players without one (docs/balance-board.md, "Exercise
// mappings"): each turns the left stick (and the touch Lean pad) into what one kind of exercise reads.
// The lean keys, the mouse, the motion controller and the other board controls work in every one.
enum class Preset : uint8_t {
    standard,  // any exercise: the stick is the centre of balance, as far as it's pushed
    steer,     // Ski Slalom, Snowboard Slalom, Lotus Focus's sway: left and right as given, forward and back gentler
    sideways,  // Soccer Heading, Penguin Slide, Snowball Fight: left and right only
    tilt,      // Table Tilt, Balance Bubble, Tilt City: both ways, finer near the middle and smoothed
    still,     // yoga and strength poses, the Body Test's balance check: fine, smoothed and held still, one foot at the edge
    forward,   // Ski Jump, Segway Circuit, Skateboard Arena: forward and back as given, left and right gentler
    hula,      // Hula Hoop, Super Hula Hoop, Perfect 10: the stick's circle is the hips' circle
    walk,      // Tightrope Walk, Obstacle Course, Cycling: the stick forward marches, left and right lean
    steps,     // Step Basics, Rhythm Kung-Fu, Free Step: the stick towards a foot takes the other off, back steps off
    run,       // Jogging, Island Run: the stick forward runs in place (the remote in a pocket)
    count
};
struct PresetInfo {
    const char* name;       // in the settings file: "tilt"
    const char* label;      // in the menu: "Table Tilt, Balance Bubble"
    const char* help;       // what it does, for the menu's tooltip
    float gain_x, gain_y;   // the lean all the way (1: the board's edge)
    float curve;            // the stick's response: 1 linear, more is finer near the middle
    double smooth_seconds;  // time constant of the smoothing (0: none)
    float steady;           // hold-still assist: a change smaller than this from the smoothed lean is left out
    bool stick_marches;     // walk: the stick's forward part marches in place instead of leaning
    bool stick_steps;       // steps: the stick takes feet off instead of leaning
    bool stick_runs;        // run: the stick's forward part runs in place
};

// The smoothing and hold-still assist of a preset, from one update to the next.
struct LeanFilter {
    float x = 0, y = 0;
    bool primed = false;
    void reset() { *this = {}; }
    // `dt` seconds since the last step; the lean is changed to what the board stands at.
    void step(const PresetInfo& p, float& lx, float& ly, double dt);
};

// The mappings, by Preset; preset_named finds one by the file's name (false if none is called that).
inline constexpr PresetInfo kPresets[] = {
    {"standard", "Any exercise",
     "The left stick is your centre of balance, as far as it's pushed.", 1, 1, 1, 0, 0, false, false, false},
    {"steer", "Ski Slalom, Snowboard Slalom",
     "Left and right as far as pushed, finer near the middle; forward and back at half (Ski Slalom's tuck).", 1, 0.5f, 1.4f, 0.05,
     0, false, false, false},
    {"sideways", "Soccer Heading, Penguin Slide, Snowball Fight",
     "Left and right only: a stick pushed a little forward or back doesn't move the board.", 1, 0, 1.2f, 0.04, 0, false, false,
     false},
    {"tilt", "Table Tilt, Balance Bubble, Tilt City",
     "Both ways, finer near the middle and smoothed, for slow careful tilts.", 0.8f, 0.8f, 1.6f, 0.12, 0, false, false, false},
    {"still", "Yoga, Strength Training, balance checks",
     "Small leans held still, finer near the middle; all the way stands on one foot. Smoothed, and a thumb's small wobble left out.",
     0.55f, 0.55f, 1.8f, 0.3,
     0.04f, false, false, false},
    {"forward", "Ski Jump, Segway Circuit, Skateboard Arena",
     "Forward and back as far as pushed; left and right at half.", 0.5f, 1, 1.2f, 0.05, 0, false, false, false},
    {"hula", "Hula Hoop, Super Hula Hoop, Perfect 10",
     "Circle the stick at its edge: your hips circle as wide as the hula keys circle them.", float(kHipRadius), float(kHipRadius), 1, 0,
     0, false, false, false},
    {"walk", "Tightrope Walk, Obstacle Course, Cycling",
     "The stick forward marches in place (further: faster); left and right lean to balance.", 0.6f, 0, 1.4f, 0.08, 0, true, false,
     false},
    {"steps", "Step Basics, Rhythm Kung-Fu, Free Step",
     "The stick towards a foot keeps that foot on and takes the other off; back steps off; in the middle both feet are on.", 1, 0,
     1, 0, 0, false, true, false},
    {"run", "Jogging, Island Run",
     "The stick forward runs in place with the remote in your pocket, faster the further it's pushed.", 0, 0, 1, 0, 0, false, false,
     true},
};
static_assert(std::size(kPresets) == size_t(Preset::count));

inline const PresetInfo& preset_info(Preset p) { return kPresets[size_t(p) < size_t(Preset::count) ? size_t(p) : 0]; }

inline bool preset_named(const char* name, Preset& out) {
    for (size_t i = 0; i < size_t(Preset::count); ++i)
        if (std::string_view(name) == kPresets[i].name) {
            out = Preset(i);
            return true;
        }
    return false;
}

// The mapping for the exercise whose stage the game loads (the disc's Stage/<name>/ folder, the same
// in both games): -1 for a stage that is no exercise (a menu: the player's own mapping again), -2 for
// one this doesn't know (nothing changes).
inline int stage_preset(std::string_view stage) {
    struct Stage {
        const char* name;
        int preset;
    };
    static constexpr Stage kStages[] = {
        {"RPHealthSki", int(Preset::steer)},          {"RPHealthHeading", int(Preset::sideways)},
        {"RPHealthPenguin", int(Preset::sideways)},   {"RPHealthShooting", int(Preset::sideways)},  // Snowball Fight
        {"RPHealthKoro", int(Preset::tilt)},          {"RPHealthIraIra", int(Preset::tilt)},        // Table Tilt, Balance Bubble
        {"RPHealthColor", int(Preset::tilt)},         {"RPHealthJuggling", int(Preset::sideways)},  // Tilt City; Big Top Juggling
        {"RPHealthGolf", int(Preset::still)},                                                       // Driving Range
        {"RPHealthZazen", int(Preset::still)},        {"RPHealthTraining", int(Preset::still)},     // Lotus Focus; yoga, strength
        {"RPHealthBalance", int(Preset::still)},                                                    // the Body Test's balance
        {"RPHealthSkiJump", int(Preset::forward)},    {"RPHealthSkateBoard", int(Preset::forward)},
        {"RPHealthHulaHoop", int(Preset::hula)},      {"RPHealthCalculation", int(Preset::hula)},   // Perfect 10
        {"RPHealthRope", int(Preset::walk)},          {"RPHealthDungeonJogging", int(Preset::walk)},  // Obstacle Course
        {"RPHealthParade", int(Preset::walk)},        {"RPHealthBicycle", int(Preset::walk)},
        {"RPHealthStep", int(Preset::steps)},         {"RPHealthRhythmKungfu", int(Preset::steps)},
        {"RPHealthBoxercise", int(Preset::steps)},    {"RPHealthJogging", int(Preset::run)},
        {"RPHealthPata", int(Preset::standard)},  // Bird's-Eye Bull's-Eye: lean both ways to steer and dive
        {"RPHealthMenu", -1},                         {"RPHealthMainScene", -1},
        {"RPHealthTitle", -1},                        {"RPHealthPlayerSelect", -1},
        {"RPHealthMyMenu", -1},
    };
    for (const Stage& s : kStages)
        if (stage == s.name) return s.preset;
    return -2;
}

// The mapping for the scene the game is in (its row in the game's scene table: its folder, without the
// slash, and its title), as stage_preset; a few scenes share a folder with another exercise: Wii Fit
// Plus's Segway Circuit is in Island Cycling's (RPHealthBicycle), and rides forward and back.
inline int scene_preset(std::string_view folder, std::string_view title) {
    if (folder == "RPHealthBicycle" && title == "Segway") return int(Preset::forward);
    if (folder == "RPHealthCommon") return -1;  // the main menu, settings and the Body Test's screens
    return stage_preset(folder);
}

// The scenes played with the Nunchuk in the other hand (Rhythm Boxing, Rhythm Kung-Fu): with nunchuk =
// game, it's plugged in for them, as a player would before starting, and out again after. The game asks
// for it first in scenes of its own, the controller check ("Connect the Nunchuk", before Rhythm Kung-Fu
// starts) and the connection check after it: plugged in there too, and out again if what follows doesn't
// want it.
inline bool scene_wants_nunchuk(std::string_view folder, std::string_view title = {}) {
    return folder == "RPHealthBoxercise" || folder == "RPHealthRhythmKungfu" ||
           (folder == "RPHealthMainScene" && title == "Controller Check") || (folder == "RPHealthCommon" && title == "Connect Check");
}

// The scenes played with the remote held sideways in both hands, as handlebars (Wii Fit Plus's Segway
// Circuit: "Tilt the Wii Remote to turn"): it's turned sideways for them, and back after, so the stick's
// left and right also turn it (controls.cpp: held sideways with no Nunchuk, the stick turns the remote).
inline bool scene_holds_sideways(std::string_view folder, std::string_view title) {
    return folder == "RPHealthBicycle" && title == "Segway";
}

// What a preset makes of a stick's lean (after square_lean, -1 to 1 each way), without its smoothing
// or what it marches, steps or runs: the curve, then each axis's gain.
inline void shape_lean(Preset p, float& x, float& y) {
    const PresetInfo& info = preset_info(p);
    const auto curve = [&](float v) { return std::copysign(std::pow(std::fabs(v), info.curve), v); };
    x = std::clamp(curve(x) * info.gain_x, -1.0f, 1.0f);
    y = std::clamp(curve(y) * info.gain_y, -1.0f, 1.0f);
}

// The stick's part a preset turns into feet (steps): how far the left and the right foot are off the
// board (0 to 1 each), and what's left of the lean. Stick left takes the right foot off (the weight on
// the left foot), right the left, back both.
inline void stick_feet(float& x, float& y, float& left_off, float& right_off) {
    // (Past a third of the way out, all the way off by seven tenths: a step is a clear push of the stick.)
    const auto off = [](float v) { return std::clamp((v - 0.3f) / 0.4f, 0.0f, 1.0f); };
    const float back = off(-y), right = off(x), left = off(-x);
    left_off = std::max(back, right);
    right_off = std::max(back, left);
    x = 0, y = 0;
}

inline void LeanFilter::step(const PresetInfo& p, float& lx, float& ly, double dt) {
    if (!primed || !(dt >= 0)) {
        x = lx, y = ly, primed = true;
        return;
    }
    if (p.smooth_seconds > 0) {
        const float k = static_cast<float>(1 - std::exp(-std::min(dt, 0.25) / p.smooth_seconds));
        const float dx = lx - x, dy = ly - y;
        // Hold still: a change under `steady` (a thumb's wobble on a stick held still) is left out; a
        // stick let go goes back to the middle all the same (never left a little off it).
        const bool wobble = p.steady > 0 && std::sqrt(dx * dx + dy * dy) < p.steady && (lx != 0 || ly != 0);
        if (!wobble) x += dx * k, y += dy * k;
    } else {
        x = lx, y = ly;
    }
    lx = x, ly = y;
}

// A stick's two axes, each with its dead zone taken out on its own (pad.hpp's PadState), as one round
// dead zone: from the raw axes (-1 to 1), nothing within `zone` of the middle, and the rest scaled from
// there to the edge along the direction pushed. (Each axis's own dead zone snapped a lean a little off
// a diagonal onto the nearer axis: Table Tilt's corners took a stick pushed exactly into them.)
inline void radial_dead_zone(float& x, float& y, float zone) {
    zone = std::clamp(zone, 0.0f, 0.95f);
    const float r = std::sqrt(x * x + y * y);
    if (!(r > zone)) {
        x = y = 0;
        return;
    }
    const float out = std::min((r - zone) / (1 - zone), 1.0f) / r;
    x *= out, y *= out;
}

// The other way from loads(): the weight on the four corners (kg, in the sensors' order) and its
// centre, -1 to 1 each way (x right, y to the front); the middle when nothing stands on it.
inline double centre_of(const std::array<double, 4>& kg, double& x, double& y) {
    const double total = kg[kTopRight] + kg[kBottomRight] + kg[kTopLeft] + kg[kBottomLeft];
    if (!(total > 0.5)) {  // (under half a kilogram: a board with nobody on it, its zero's noise)
        x = y = 0;
        return std::max(total, 0.0);
    }
    x = std::clamp((kg[kTopRight] + kg[kBottomRight] - kg[kTopLeft] - kg[kBottomLeft]) / total, -1.0, 1.0);
    y = std::clamp((kg[kTopRight] + kg[kTopLeft] - kg[kBottomRight] - kg[kBottomLeft]) / total, -1.0, 1.0);
    return total;
}

// The game's own low mark for a board's battery (Wii Fit 80276294).
constexpr uint8_t kBatteryLow = 0x69;

// What one report carries: the readings, temperature and battery.
struct Reading {
    std::array<uint16_t, 4> press{};
    int8_t temperature = 0;
    uint8_t battery = 0;
};
constexpr uint8_t kReferenceTemperature = 0x19;  // the simulated board's A40060
constexpr uint8_t kBatteryFull = 0x83;           // above Wii Fit's 0x69 "battery low" (80276294)

// A real board's extension data in a report (11 bytes: four u16 BE readings, the temperature,
// a byte the board leaves zero, the battery), as the Wii Remote's extension bytes carry it.
bool parse_extension(std::span<const uint8_t> data, Reading& out);

// WPADBLStatus's board part into `status` (kStatusSize bytes, the WPADStatus part already there).
void pack_status(const Reading& r, uint8_t* status);

}  // namespace fit::board
