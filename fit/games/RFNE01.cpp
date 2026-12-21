// Wii Fit (USA), disc RFNE01 revision 1: the description the shared runtime
// reads (game.hpp). Addresses are found by reading the game's own code;
// docs/runtime.md says how and where to add them.
#include "game.hpp"

namespace fit::games {

namespace {

constexpr uint8_t kLanguages[] = {1, 3, 4};  // English, French, Spanish

constexpr Program kPrograms[] = {
    {
        .name = "main",
        .dol = "sys/main.dol",
        .sha256 = "ba637709e823aef4aac5ee946d12c4a7784cf795cd06944e948609c825375acc",
        // entry 80006124; text1 800074A0 + 4,391,488 B; BSS 805E1780 + 771,232 B
        // From __start (80006124), __init_registers (80006290) and __init_data (80006320).
        .boot = {.stack_top = 0x806ADC20u, .sda_base = 0x8069C240u, .sda2_base = 0x8069E5E0u,
                 .rom_copy_info = 0x80006420u, .bss_init_info = 0x800064A4u, .init_user = 0x8013F890u,
                 .main = 0x80184EDCu, .exit = 0x8013F8F8u, .db_init = 0x8010EDDCu, .os_init = 0x801312F0u},
        .camera_set_perspective = 0x8004AB0Cu,
        .gx_load_pos_mtx_imm = 0x80123CA4u,  // GXLoadPosMtxImm
        // sdk_fit.cpp's: the channel's content open (from CNT 8010EC8C), the title launch (with "_FIT"
        // from 80286218), the room check before a save (from 802862D8) and the channel's data read
        // (from 80286480 and 80286534).
        .fit_sdk = {.nand_content_open = 0x801302B4u, .title_launch = 0x80135E1Cu, .save_space_check = 0x8013E8ECu,
                    .channel_data = 0x8013F564u},
        // KPAD's channels, as KPADSetSensorHeight (80126D98) keeps the height in them.
        .kpad = {.base = 0x80682300u, .stride = 1336, .height = 188},
        // The board's calibration (three u16), for FIT_BOARD_LOG.
        .board_log = {.calibration = 0x806934C8u},
    },
};

}  // namespace

const Game wii_fit = {
    .id = "RFNE01",
    .revision = 1,
    .exe = "wiifit",
    .title = "Wii Fit",
    .region = "USA",
    .plan = "data/RFNE01/plan.tsv",
    .sdk = Sdk::rvl_2007,
    .family = Family::wii_fit,
    .languages = kLanguages,
    .programs = kPrograms,
};

}  // namespace fit::games
