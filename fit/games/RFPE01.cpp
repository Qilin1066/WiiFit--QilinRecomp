// Wii Fit Plus (USA), disc RFPE01 (revision 0): the description the shared
// runtime reads (game.hpp). Addresses are found by reading the game's own
// code; docs/runtime.md says how and where to add them.
#include "game.hpp"

namespace fit::games {

namespace {

constexpr uint8_t kLanguages[] = {1, 3, 4};  // English, French, Spanish

// Pictures between frames (mtxtag.cpp), as Wii Fit's: the 3D models' and the Miis' matrix loads,
// under NW4R g3d's current camera (G3DState::GetCameraMtxPtr, 800496F0: 48-byte matrices from
// 80775628, numbered by the u16 at 807755F6).
constexpr MatrixSite kMatrixSites[] = {
    // G3DState::LoadResShpPrimitive (80048E80): a shape's one matrix; the shape (r27) points at its data.
    {.lr = 0x80048F74u, .reg = 27, .field = 0, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x80775628u,
     .view_index = 0x807755F6u, .view_stride = 48},
    // RFLDrawOpaCore (8018D4BC), RFLDrawXluCore (8018D9C8), RFLDrawShape (8018EAE0): a Mii's head (r28, r29, r30).
    {.lr = 0x8018D548u, .reg = 28, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x80775628u, .view_index = 0x807755F6u,
     .view_stride = 48},
    {.lr = 0x8018DA34u, .reg = 29, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x80775628u, .view_index = 0x807755F6u,
     .view_stride = 48},
    {.lr = 0x8018EB6Cu, .reg = 30, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x80775628u, .view_index = 0x807755F6u,
     .view_stride = 48},
    // The 2D layouts as flat drawing: lyt::Pane::LoadMtx (8005E840: r3 the pane + 132, or the
    // stack), lyt::TextBox::LoadMtx (80061750: always the stack, so text boxes pair in drawing
    // order) and the HOME Menu's Pane::LoadMtx (8017A750).
    {.lr = 0x8005E880u, .reg = 3, .view = MatrixSite::View::kFlat},
    {.lr = 0x800617BCu, .reg = 3, .view = MatrixSite::View::kFlat},
    {.lr = 0x8017A83Cu, .reg = 3, .view = MatrixSite::View::kFlat},
};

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
        .matrix_sites = kMatrixSites,
        // G3DState's matrix arrays (80049170: the three words at 80771DB0, then GXSetArray 8012E9B0 for
        // GX_POS_MTX_ARRAY, GX_NRM_MTX_ARRAY and GX_TEX_MTX_ARRAY), under the camera the tagged sites read.
        .g3d_arrays = {.setter = 0x80049170u, .state = 0x80771DB0u, .gx_set_array = 0x8012E9B0u, .cameras = 0x80775628u,
                       .camera_index = 0x807755F6u},
        // sdk_fit.cpp's: NAND's error log (.nand_content_open), the title launch, the room check
        // for the Wii Fit Channel (from 802ECFB8) and the channel's data read.
        .fit_sdk = {.nand_content_open = 0x801418A0u, .title_launch = 0x80147750u, .save_space_check = 0x8014FF60u,
                    .channel_data = 0x80150C10u},
        // The scene manager (its instance pointer in small data; seen in memory: 0x15 in the Training menu,
        // 0x2B in Island Cycling) and the scene table (52 rows of 24 bytes, scenes 0 to 0x33).
        .engine = {.scene_manager = 0x80816CC8u, .scene_table = 0x80698CC8u, .scene_row = 24, .scene_count = 52,
                   .scene_folder = 0x10, .scene_title = 0x14},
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
