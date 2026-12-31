// Wii Fit (USA), disc RFNE01 revision 1: the description the shared runtime
// reads (game.hpp). Addresses are found by reading the game's own code;
// docs/runtime.md says how and where to add them.
#include "game.hpp"

namespace fit::games {

namespace {

constexpr uint8_t kLanguages[] = {1, 3, 4};  // English, French, Spanish

// Pictures between frames (mtxtag.cpp): the 3D models' and the Miis' matrix loads, under NW4R g3d's
// current camera (G3DState::GetCameraMtxPtr, 800448C4: 48-byte matrices from 805F65F4, numbered by
// the u16 at 805F65C2), and the 2D layouts' panes (NW4R lyt's and the HOME Menu's) as flat drawing.
// Effects and the game's own 2D are left untagged.
constexpr MatrixSite kMatrixSites[] = {
    // G3DState::LoadResShpPrimitive (80044038): a shape's one matrix; the shape (r24) points at its data.
    {.lr = 0x8004413Cu, .reg = 24, .field = 0, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x805F65F4u,
     .view_index = 0x805F65C2u, .view_stride = 48},
    // RFLDrawOpaCore (8017B0E4), RFLDrawXluCore (8017B5F0), RFLDrawShape (8017C6B0): a Mii's head,
    // its matrix the first of its model (r28, r29, r30).
    {.lr = 0x8017B170u, .reg = 28, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x805F65F4u, .view_index = 0x805F65C2u,
     .view_stride = 48},
    {.lr = 0x8017B65Cu, .reg = 29, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x805F65F4u, .view_index = 0x805F65C2u,
     .view_stride = 48},
    {.lr = 0x8017C73Cu, .reg = 30, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x805F65F4u, .view_index = 0x805F65C2u,
     .view_stride = 48},
    // lyt::Pane::LoadMtx (800590A8) and the HOME Menu's (8016D654): a pane's global matrix, loaded
    // from the pane (r3 = the pane + 132) or, multiplied by the DrawInfo's view, from the stack (all
    // such panes one kind, paired in their drawing order).
    {.lr = 0x8005918Cu, .reg = 3, .view = MatrixSite::View::kFlat},
    {.lr = 0x8016D740u, .reg = 3, .view = MatrixSite::View::kFlat},
};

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
        .matrix_sites = kMatrixSites,
        // G3DState's matrix arrays (80044380: the three words at 805F2D70, then GXSetArray 8011EEC8 for
        // GX_POS_MTX_ARRAY, GX_NRM_MTX_ARRAY and GX_TEX_MTX_ARRAY), under the camera the tagged sites read.
        .g3d_arrays = {.setter = 0x80044380u, .state = 0x805F2D70u, .gx_set_array = 0x8011EEC8u, .cameras = 0x805F65F4u,
                       .camera_index = 0x805F65C2u},
        // sdk_fit.cpp's: NAND's error log (.nand_content_open), the title launch (with "_FIT"
        // from 80286218), the room check for the Wii Fit Channel (from 802862D8) and the channel's data read
        // (from 80286480 and 80286534).
        .fit_sdk = {.nand_content_open = 0x801302B4u, .title_launch = 0x80135E1Cu, .save_space_check = 0x8013E8ECu,
                    .channel_data = 0x8013F564u},
        // The scene manager (its instance pointer in small data; seen in memory: 0x1C at the Mii's choice,
        // 0x2C in the Training menu, 0x32 in Basic Step) and the scene table beside the scenes' folder names
        // (31 rows of 32 bytes, scenes 0x1C to 0x3A).
        .engine = {.scene_manager = 0x80695E18u, .scene_table = 0x8043E710u, .scene_row = 32, .scene_count = 31,
                   .scene_folder = 0x18, .scene_title = 0x1C},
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
