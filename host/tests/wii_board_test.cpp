// The Wii Balance Board's packing between SDL's Wii driver and the host
// (qilin/host/wii_board.h): a report's extension bytes, as the board sends
// them in report 0x34, survive the joystick's properties.
#include "qilin/host/wii_board.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}
}  // namespace

int main() {
    // A report 0x34's 19 extension bytes (the board's first 11 used): sensors, temperature, 0, battery.
    const unsigned char ext[19] = {0x12, 0x34, 0x0F, 0xA0, 0x10, 0x01, 0x22, 0x22, 0x19, 0x00, 0x83};
    const unsigned char buttons[2] = {0x00, 0x08};  // A: the board's power button
    const uint64_t press = qilin_wii_board_pack_press(ext);
    const uint16_t tr = uint16_t(press >> 48), br = uint16_t(press >> 32), tl = uint16_t(press >> 16), bl = uint16_t(press);
    check(tr == 0x1234 && br == 0x0FA0 && tl == 0x1001 && bl == 0x2222, "the four sensors, in the report's order");
    // Through SDL's Sint64 property and back.
    const auto through = [](uint64_t v) { return static_cast<uint64_t>(static_cast<int64_t>(v)); };
    check(through(qilin_wii_board_pack_press(ext)) == press, "a reading past 0x7FFF... in the top survives the signed property");
    const uint64_t status = through(qilin_wii_board_pack_status(ext, buttons, 0xFFFFFFFFu));
    check((status & 0xFF) == 0x19 && ((status >> 8) & 0xFF) == 0x83 && ((status >> 24) & 0x08) && (status >> 32) == 0xFFFFFFFFu,
          "temperature, battery, the A button and the count");

    unsigned char memory[QILIN_WII_BOARD_MEMORY], back[QILIN_WII_BOARD_MEMORY];
    for (unsigned i = 0; i < QILIN_WII_BOARD_MEMORY; ++i) memory[i] = static_cast<unsigned char>(i * 37 + 11);
    char hex[QILIN_WII_BOARD_MEMORY * 2 + 1];
    qilin_wii_board_hex(memory, hex);
    check(std::strlen(hex) == QILIN_WII_BOARD_MEMORY * 2 && qilin_wii_board_unhex(hex, back) && std::memcmp(memory, back, sizeof memory) == 0,
          "the extension memory through hex");
    hex[5] = 'x';
    check(!qilin_wii_board_unhex(hex, back), "bad hex is refused");
    check(!qilin_wii_board_unhex("00", back), "short hex is refused");

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
