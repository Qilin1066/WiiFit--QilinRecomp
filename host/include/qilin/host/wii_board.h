/* The Wii Balance Board through SDL's Wii driver (cmake/wii-balance-board.cmake):
 * the names and packing shared by the driver's patch (C) and the host
 * (display.cpp), and their tests (host/tests/wii_board_test.cpp).
 *
 * The board's extension bytes in a report: the four sensors (u16 big-endian:
 * top right, bottom right, top left, bottom left), the temperature, a byte
 * left zero, the battery. Each report sets the joystick's properties
 * QILIN_WII_BOARD_PROP_PRESS (the four readings, the first in the top 16
 * bits) and QILIN_WII_BOARD_PROP_STATUS (temperature, battery, the remote's
 * two core button bytes, then a report count from bit 32); the extension
 * memory A40000-A4006F (as read: A40020-A4003F and A40060-A4006F, the rest
 * zero) is QILIN_WII_BOARD_PROP_MEMORY, in hex, once read. */
#ifndef QILIN_HOST_WII_BOARD_H
#define QILIN_HOST_WII_BOARD_H

#define QILIN_WII_BOARD_EXTENSION 0x0402
#define QILIN_WII_BOARD_NAME "Nintendo Wii Balance Board"
#define QILIN_WII_BOARD_MEMORY 0x70
#define QILIN_WII_BOARD_REPORT_BYTES 11
#define QILIN_WII_BOARD_PROP_PRESS "qilin.wii.board.press"
#define QILIN_WII_BOARD_PROP_STATUS "qilin.wii.board.status"
#define QILIN_WII_BOARD_PROP_MEMORY "qilin.wii.board.memory"

static inline unsigned long long qilin_wii_board_pack_press(const unsigned char* ext) {
    unsigned long long v = 0;
    unsigned i;
    for (i = 0; i < 8; ++i) v = (v << 8) | ext[i];
    return v;
}

static inline unsigned long long qilin_wii_board_pack_status(const unsigned char* ext, const unsigned char* buttons, unsigned count) {
    return (unsigned long long)ext[8] | ((unsigned long long)ext[10] << 8) | ((unsigned long long)buttons[0] << 16) |
           ((unsigned long long)buttons[1] << 24) | ((unsigned long long)count << 32);
}

static inline void qilin_wii_board_hex(const unsigned char* memory, char* out) {
    static const char digits[] = "0123456789abcdef";
    unsigned i;
    for (i = 0; i < QILIN_WII_BOARD_MEMORY; ++i) {
        out[2 * i] = digits[memory[i] >> 4];
        out[2 * i + 1] = digits[memory[i] & 15];
    }
    out[2 * QILIN_WII_BOARD_MEMORY] = 0;
}

/* The hex back into bytes; 0 if it isn't QILIN_WII_BOARD_MEMORY bytes' worth. */
static inline int qilin_wii_board_unhex(const char* hex, unsigned char* memory) {
    unsigned i;
    for (i = 0; i < 2 * QILIN_WII_BOARD_MEMORY; ++i) {
        const char c = hex[i];
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return 0;
        if (i % 2 == 0) memory[i / 2] = (unsigned char)(d << 4);
        else memory[i / 2] = (unsigned char)(memory[i / 2] | d);
    }
    return hex[2 * QILIN_WII_BOARD_MEMORY] == 0;
}

#endif
