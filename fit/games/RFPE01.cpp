// Wii Fit Plus (USA), disc RFPE01 (revision 0): the description the shared
// runtime reads (game.hpp). Addresses are found by reading the game's own
// code; docs/runtime.md says how and where to add them.
#include "game.hpp"

namespace fit::games {

namespace {

constexpr uint8_t kLanguages[] = {1, 3, 4};  // English, French, Spanish

constexpr Program kPrograms[] = {
    {
        .name = "main",
        .dol = "sys/main.dol",
        .sha256 = "5a03d9e473053fbe76a245ef163a6ae1ff1e5bfbf29c6a89358bbdff66a71365",
        // entry 80006310; text1 80007280 + 6,822,464 B; BSS 80760500 + 799,664 B
        // From __start (80006310), __init_registers (80006480) and __init_data (80006510).
        .boot = {.stack_top = 0x808338B0u, .sda_base = 0x8081BAA0u, .sda2_base = 0x8081F980u,
                 .rom_copy_info = 0x80006624u, .bss_init_info = 0x800066B4u, .init_user = 0x80150F40u,
                 .main = 0x801D8B24u, .exit = 0x80150FB0u, .db_init = 0x8011E6C0u, .os_init = 0x801428F0u},
        .camera_set_perspective = 0x8004FE80u,
        .gx_load_pos_mtx_imm = 0x80133B80u,  // GXLoadPosMtxImm
        // sdk_fit.cpp's: the channel's content open (from CNT 8011E2F0), the title launch, the room
        // check before a save (from 802ECFB8) and the channel's data read.
        .fit_sdk = {.nand_content_open = 0x801418A0u, .title_launch = 0x80147750u, .save_space_check = 0x8014FF60u,
                    .channel_data = 0x80150C10u},
        // KPAD's channels, as KPADSetSensorHeight (80136D90) keeps the height in them.
        .kpad = {.base = 0x80800840u, .stride = 1392, .height = 232},
        // WBC's zero points (WBCSetZEROPoint, 801883D0) and calibration, for FIT_BOARD_LOG.
        .board_log = {.wbc_zero = 0x80810890u, .wbc_calibration = 0x80810830u},
    },
};

}  // namespace

const Game wii_fit_plus = {
    .id = "RFPE01",
    .revision = 0,
    .exe = "wiifitplus",
    .title = "Wii Fit Plus",
    .region = "USA",
    .plan = "data/RFPE01/plan.tsv",
    .sdk = Sdk::rvl_2009,
    .family = Family::wii_fit_plus,
    .languages = kLanguages,
    .programs = kPrograms,
};

}  // namespace fit::games
