// The Wii Balance Board (fit/src/board.hpp): the simulated board's memory
// passes the check Wii Fit makes of it, its sensors read back as the weight
// and balance asked for through the game's own conversion, and a real board's
// report goes into WPADBLStatus where the game reads it.
#include "board.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace fit::board;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}

// Wii Fit's own CRC, as it is written: 802741FC fills a 256-entry table (each entry the byte
// shifted out eight times with 0xEDB88320), 802742C8 runs it over 28 bytes from ~0 and inverts.
uint32_t game_crc(const std::vector<uint8_t>& d) {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        table[i] = c;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (const uint8_t b : d) c = (c >> 8) ^ table[(c ^ b) & 0xFF];
    return c ^ 0xFFFFFFFFu;
}

}  // namespace

int main() {
    const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    check(crc32(digits) == 0xCBF43926u, "CRC-32 of \"123456789\" is the standard check value");

    Memory m = simulated_memory();
    check(checksum_ok(m), "the simulated board's checksum matches");
    {
        // The bytes in the game's order: the readings (A40024-A4003B), A40020, A40021, A40060, A40061.
        std::vector<uint8_t> d(m.begin() + 0x24, m.begin() + 0x3C);
        d.insert(d.end(), {m[0x20], m[0x21], m[0x60], m[0x61]});
        check(calibration_checksum(m) == game_crc(d), "the checksum is Wii Fit's (802742C8's table and bytes)");
    }
    for (const size_t at : {size_t{0x20}, size_t{0x21}, size_t{0x24}, size_t{0x3B}, size_t{0x60}, size_t{0x61}}) {
        Memory bad = m;
        bad[at] ^= 0x10;
        if (checksum_ok(bad)) {
            std::printf("  (byte %02zX)\n", at);
            check(false, "a changed byte the checksum covers fails it");
        }
    }
    {
        Memory other = m;
        other[0x40] ^= 0xFF;  // outside what it covers
        check(checksum_ok(other), "bytes outside the checksum don't matter");
    }
    check(std::memcmp(m.data() + 0xFA, kExtensionId, 6) == 0, "the extension's ID is the board's (00 00 A4 20 04 02)");
    check(m[0x60] == kReferenceTemperature && kBatteryFull > 0x69, "reference temperature, and a battery above Wii Fit's low mark");
    check(m[0x61] == 0x01, "A40061 says 17 and 34 kg (WBC, 80187E18, otherwise reads 12.5 and 25 kg)");

    const Calibration cal = calibration(m);
    bool ordered = true;
    for (size_t s = 0; s < 4; ++s) ordered = ordered && cal.at[0][s] < cal.at[1][s] && cal.at[1][s] < cal.at[2][s];
    check(ordered, "each sensor's readings rise from 0 to 17 to 34 kg");

    // Through the game's conversion (80273D98), each sensor reads back its load.
    double worst = 0;
    for (size_t s = 0; s < 4; ++s)
        for (double kg = 0; kg <= 80; kg += 0.25) worst = std::max(worst, std::fabs(load(cal, s, reading(cal, s, kg)) - kg));
    std::printf("  (worst round trip %.4f kg)\n", worst);
    check(worst < 0.02, "a load reads back within 20 g, past 34 kg too");

    // Weight and balance: the corners' loads sum to the weight and give back the centre.
    bool balance = true;
    for (const double w : {0.0, 25.0, 62.5, 136.0})
        for (const double x : {-1.0, -0.4, 0.0, 0.7})
            for (const double y : {-0.9, 0.0, 0.3, 1.0}) {
                const auto l = loads(w, x, y);
                const double total = l[0] + l[1] + l[2] + l[3];
                double sum = 0;
                for (size_t s = 0; s < 4; ++s) sum += load(cal, s, reading(cal, s, l[s]));
                const double cx = total > 0 ? ((l[kTopRight] + l[kBottomRight]) - (l[kTopLeft] + l[kBottomLeft])) / total : 0;
                const double cy = total > 0 ? ((l[kTopRight] + l[kTopLeft]) - (l[kBottomRight] + l[kBottomLeft])) / total : 0;
                if (std::fabs(total - w) > 1e-9 || std::fabs(sum - w) > 0.08 || (w > 0 && (std::fabs(cx - x) > 1e-9 || std::fabs(cy - y) > 1e-9))) {
                    std::printf("  (w %.1f x %.1f y %.1f: total %.3f read %.3f centre %.3f %.3f)\n", w, x, y, total, sum, cx, cy);
                    balance = false;
                }
            }
    check(balance, "the corners' loads make the weight and the centre of balance");

    // A real board's report: its extension bytes (four readings, big-endian, in the order top
    // right, bottom right, top left, bottom left; the temperature; a zero; the battery).
    const uint8_t ext[11] = {0x12, 0x34, 0x0F, 0xA0, 0x10, 0x01, 0x22, 0x22, 0x1A, 0x00, 0x82};
    Reading r;
    check(parse_extension(ext, r) && r.press[kTopRight] == 0x1234 && r.press[kBottomRight] == 0x0FA0 &&
              r.press[kTopLeft] == 0x1001 && r.press[kBottomLeft] == 0x2222 && r.temperature == 0x1A && r.battery == 0x82,
          "a real board's extension bytes parse");
    check(!parse_extension(std::span(ext, 10), r), "too short a report is refused");
    uint8_t status[kStatusSize] = {};
    parse_extension(ext, r);
    pack_status(r, status);
    // Wii Fit 80273D98: press[0..3] from +0x2A, temperature +0x32, battery +0x33.
    check(status[0x2A] == 0x12 && status[0x2B] == 0x34 && status[0x30] == 0x22 && status[0x31] == 0x22 && status[0x32] == 0x1A &&
              status[0x33] == 0x82,
          "WPADBLStatus carries them where the game reads them");

    {
        // The simulated board's lean from a stick: a full diagonal reaches the corner (all the weight on
        // one sensor), a straight push is as it was, and a part push keeps its share.
        float x = 0.70710678f, y = 0.70710678f;
        square_lean(x, y);
        check(std::fabs(x - 1) < 1e-4f && std::fabs(y - 1) < 1e-4f, "a stick's full diagonal leans into the corner");
        const auto corner = loads(60, x, y);
        check(std::fabs(corner[kTopRight] - 60) < 0.01 && corner[kBottomLeft] < 0.01, "and puts all the weight on that corner");
        x = 0.5f, y = 0;
        square_lean(x, y);
        check(x == 0.5f && y == 0, "a straight push is unchanged");
        x = -0.35355339f, y = 0.35355339f;
        square_lean(x, y);
        check(std::fabs(x + 0.5f) < 1e-4f && std::fabs(y - 0.5f) < 1e-4f, "half way on a diagonal is half way to the corner");
        x = 0, y = 0;
        square_lean(x, y);
        check(x == 0 && y == 0, "a stick at rest stays in the middle");
        // The weight: stepped off as far as the trigger goes, the menu's range kept.
        check(simulated_weight(60, 0, 0) == 60 && simulated_weight(60, 1, 0) == 0 && std::fabs(simulated_weight(60, 0.4, 0) - 36) < 1e-9,
              "stepping off takes that share of the weight");
        check(simulated_weight(60, 0, 1) == 90, "pushing down adds half as much again");
        check(simulated_weight(0, 0, 0) == 20 && simulated_weight(4294967291u, 0, 0) == 150,
              "a weight past the menu's 20 to 150 kg (a typed one) is kept in it");
    }

    {
        // Feet stepped down onto the floor: the board keeps the share on it, centred on the foot left there.
        double x = 1;
        check(feet_share(0, 0, x) == 1 && x == 0, "both feet on: all the weight, in the middle");
        check(feet_share(1, 0, x) == 0.5 && std::fabs(x - kFootX) < 1e-12, "the left foot down: half, on the right foot");
        check(feet_share(0, 1, x) == 0.5 && std::fabs(x + kFootX) < 1e-12, "the right foot down: half, on the left foot");
        check(feet_share(1, 1, x) == 0 && x == 0, "both feet down: nobody on the board");
        check(feet_share(-3, 7, x) == 0.5, "levels out of 0 to 1 are kept in it");
        // The hips' circle: front, right, back, left, clockwise seen from above.
        double hx = 0, hy = 0;
        hip_circle(0, hx, hy);
        check(std::fabs(hx) < 1e-9 && std::fabs(hy - kHipRadius) < 1e-9, "the circle starts at the front");
        hip_circle(0.25, hx, hy);
        check(std::fabs(hx - kHipRadius) < 1e-9 && std::fabs(hy) < 1e-9, "a quarter turn clockwise is to the right");
        hip_circle(-0.25, hx, hy);
        check(std::fabs(hx + kHipRadius) < 1e-9 && std::fabs(hy) < 1e-9, "anticlockwise goes left first");
        hip_circle(7.5, hx, hy);
        check(std::fabs(hx) < 1e-9 && std::fabs(hy + kHipRadius) < 1e-9, "whole turns come round again (half: at the back)");
    }

    {
        // The exercise mappings (Preset): by name, each axis's gain and the curve, feet from the stick, the smoothing.
        Preset p{};
        check(preset_named("hula", p) && p == Preset::hula && !preset_named("Hula", p) && !preset_named("", p),
              "mappings are found by the file's (lower-case) names");
        for (size_t i = 0; i < size_t(Preset::count); ++i) {
            Preset q{};
            check(preset_named(preset_info(Preset(i)).name, q) && q == Preset(i) && preset_info(Preset(i)).label[0] != 0,
                  "every mapping has a name that finds it, and a label");
        }
        float x = 0.5f, y = 0.5f;
        shape_lean(Preset::standard, x, y);
        check(x == 0.5f && y == 0.5f, "the standard mapping leaves the lean as it is");
        x = 0.5f, y = 0.5f;
        shape_lean(Preset::sideways, x, y);
        check(y == 0 && x > 0.4f && x < 0.5f, "sideways: no forward lean, and finer near the middle");
        x = 1, y = -1;
        shape_lean(Preset::still, x, y);
        check(std::fabs(x - 0.55f) < 1e-6f && std::fabs(y + 0.55f) < 1e-6f, "still: all the way is past one foot (kFootX)");
        check(x > float(kFootX), "still: the stick reaches a one-foot stance (Single-Leg Extension, Tree)");
        x = 1, y = 0;
        shape_lean(Preset::hula, x, y);
        check(std::fabs(x - float(kHipRadius)) < 1e-6f, "hula: the stick's edge is the hips' circle");
        float lo = 0, ro = 0;
        x = -1, y = 0;
        stick_feet(x, y, lo, ro);
        check(lo == 0 && ro == 1 && x == 0 && y == 0, "steps: the stick left keeps the left foot on, the right one off");
        x = 0.1f, y = -0.8f;
        stick_feet(x, y, lo, ro);
        check(lo == 1 && ro == 1, "steps: the stick back steps off with both feet");
        x = 0.2f, y = 0.2f;
        stick_feet(x, y, lo, ro);
        check(lo == 0 && ro == 0, "steps: near the middle both feet are on");
        // The smoothing: a step to the edge is followed, not jumped to; held, it gets there.
        LeanFilter f;
        float fx = 0, fy = 0;
        f.step(preset_info(Preset::tilt), fx, fy, 0);
        fx = 1, fy = 0;
        f.step(preset_info(Preset::tilt), fx, fy, 1.0 / 60);
        check(fx > 0.05f && fx < 0.3f, "tilt: a sudden lean is smoothed");
        for (int k = 0; k < 120; ++k) fx = 1, fy = 0, f.step(preset_info(Preset::tilt), fx, fy, 1.0 / 60);
        check(fx > 0.99f, "tilt: held, the lean gets all the way");
        // Hold still: a wobble smaller than its steadiness is left out; let go, back to the middle.
        LeanFilter g;
        float gx = 0.2f, gy = 0;
        g.step(preset_info(Preset::still), gx, gy, 0);
        gx = 0.22f, gy = 0.01f;
        g.step(preset_info(Preset::still), gx, gy, 1.0 / 60);
        check(gx == 0.2f && gy == 0, "still: a thumb's small wobble is left out");
        for (int k = 0; k < 600; ++k) gx = 0, gy = 0, g.step(preset_info(Preset::still), gx, gy, 1.0 / 60);
        check(std::fabs(gx) < 1e-3f && std::fabs(gy) < 1e-3f, "still: a stick let go goes back to the middle");
        // One round dead zone in place of each axis's own.
        float dx = 0.2f, dy = 0.9f;
        radial_dead_zone(dx, dy, 0.25f);
        check(dx > 0.1f && dy > 0.8f && dy < 0.9f, "a lean a little off the forward line keeps its sideways part");
        dx = 0.15f, dy = -0.15f;
        radial_dead_zone(dx, dy, 0.25f);
        check(dx == 0 && dy == 0, "within the dead zone: the middle");
        dx = 1, dy = 1;
        radial_dead_zone(dx, dy, 0.25f);
        check(std::fabs(std::sqrt(dx * dx + dy * dy) - 1) < 1e-5f, "past the edge: at most all the way");
        // The centre of balance from the four corners, the other way from loads().
        double cx = 0, cy = 0;
        const double w = centre_of(loads(60, 0.4, -0.3), cx, cy);
        check(std::fabs(w - 60) < 1e-9 && std::fabs(cx - 0.4) < 1e-9 && std::fabs(cy + 0.3) < 1e-9, "centre_of reads back what loads() put");
        check(centre_of({0.1, 0.1, 0.0, 0.1}, cx, cy) < 0.5 && cx == 0 && cy == 0, "nobody on it: the middle");
    }

    // Each exercise's mapping, by the stage folder the game loads (board_preset_auto).
    check(stage_preset("RPHealthSki") == int(Preset::steer) && stage_preset("RPHealthHulaHoop") == int(Preset::hula) &&
              stage_preset("RPHealthJogging") == int(Preset::run) && stage_preset("RPHealthTraining") == int(Preset::still),
          "an exercise's stage picks its mapping");
    check(stage_preset("RPHealthJuggling") == int(Preset::sideways) && stage_preset("RPHealthGolf") == int(Preset::still),
          "Wii Fit Plus's Big Top Juggling and Driving Range have mappings");
    check(stage_preset("RPHealthMenu") == -1 && stage_preset("RPHealthCommon") == -2 && stage_preset("rphealthski") == -2,
          "a menu's stage gives the player's own back; a shared or unknown one changes nothing");

    // By the scene the game is in (its row in the game's scene table): the folder, and the title where two share one.
    check(scene_preset("RPHealthBicycle", "Segway") == int(Preset::forward) &&
              scene_preset("RPHealthBicycle", "Bicycle") == int(Preset::walk) && scene_preset("RPHealthStep", "Step Class") == int(Preset::steps),
          "Segway Circuit rides forward though it shares Island Cycling's folder; Basic Step steps");
    check(scene_preset("RPHealthCommon", "Main Menu") == -1 && scene_preset("RPHealthHpeNothing", "Pata") == -2,
          "the main menu's scenes give the player's own back; an unknown scene changes nothing");
    check(scene_wants_nunchuk("RPHealthRhythmKungfu") && scene_wants_nunchuk("RPHealthBoxercise") && !scene_wants_nunchuk("RPHealthStep") &&
              !scene_wants_nunchuk("RPHealthMenu") && scene_wants_nunchuk("RPHealthMainScene", "Controller Check") &&
              scene_wants_nunchuk("RPHealthCommon", "Connect Check") && !scene_wants_nunchuk("RPHealthCommon", "Main Menu") &&
              !scene_wants_nunchuk("RPHealthMainScene", "Rest"),
          "Rhythm Kung-Fu, Rhythm Boxing and the controller check before them want the Nunchuk, the others don't");
    check(scene_preset("RPHealthPata", "Pata") == int(Preset::standard) && !scene_wants_nunchuk("RPHealthPata"),
          "Bird's-Eye Bull's-Eye leans both ways as given, with no Nunchuk (it's flown on the board alone)");
    check(scene_holds_sideways("RPHealthBicycle", "Segway") && !scene_holds_sideways("RPHealthBicycle", "Bicycle") &&
              !scene_holds_sideways("RPHealthMenu", "Training Menu"),
          "Segway Circuit holds the remote sideways as handlebars; Island Cycling and the menus don't");

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
