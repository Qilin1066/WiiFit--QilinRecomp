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

#include <array>
#include <cstddef>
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
