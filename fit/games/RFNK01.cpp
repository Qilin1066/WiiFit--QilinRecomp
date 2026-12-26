// Wii Fit (Korea), disc RFNK01 revision 0: the description the shared runtime
// reads (game.hpp). The USA revision 1's program (RFNE01.cpp) with NW4R and
// the game built a little differently: the SDK sits 0x4420 to 0x4918 bytes on,
// BSS and small data about 0x63000. Each address below was read off the
// instruction that uses it, the counterpart of the USA build's; what each is,
// RFNE01.cpp says.
#include "game.hpp"

namespace fit::games {

namespace {

constexpr uint8_t kLanguages[] = {9};  // Korean

// G3DState's current camera: 48-byte matrices from 806591B4, numbered by the u16 at 80659182 (80045FA8).
constexpr MatrixSite kMatrixSites[] = {
    // G3DState::LoadResShpPrimitive (800457B0): the shape's handle is r27 here.
    {.lr = 0x800458A4u, .reg = 27, .field = 0, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x806591B4u, .view_index = 0x80659182u,
     .view_stride = 48},
    // RFLDrawOpaCore, RFLDrawXluCore, RFLDrawShape: a Mii's head.
    {.lr = 0x8017FD3Cu, .reg = 28, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x806591B4u, .view_index = 0x80659182u,
     .view_stride = 48},
    {.lr = 0x80180228u, .reg = 29, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x806591B4u, .view_index = 0x80659182u,
     .view_stride = 48},
    {.lr = 0x80181308u, .reg = 30, .view = MatrixSite::View::kIndexed3x4At, .view_at = 0x806591B4u, .view_index = 0x80659182u,
     .view_stride = 48},
    // lyt::Pane::LoadMtx (8005AC50) and the HOME Menu's (80172220).
    {.lr = 0x8005AC90u, .reg = 3, .view = MatrixSite::View::kFlat},
    {.lr = 0x8017230Cu, .reg = 3, .view = MatrixSite::View::kFlat},
};

constexpr Program kPrograms[] = {
    {
        .name = "main",
        .dol = "sys/main.dol",
        .sha256 = "688b7008c773d6102fba7757283bc242dfa1d07079015cb88c9c1b2ae111c2f6",
        // entry 80006124; text1 800074C0 + 4,430,144 B; BSS 80644300 + 772,384 B
        // From __start (80006124), __init_registers (80006290) and __init_data (80006320).
        .boot = {.stack_top = 0x80710C20u, .sda_base = 0x806FF180u, .sda2_base = 0x80701560u,
                 .rom_copy_info = 0x80006420u, .bss_init_info = 0x800064A4u, .init_user = 0x801441A8u,
                 .main = 0x80189B14u, .exit = 0x80144210u, .db_init = 0x801135FCu, .os_init = 0x80135B40u},
        .camera_set_perspective = 0x8004C50Cu,
        .gx_load_pos_mtx_imm = 0x801284F4u,  // GXLoadPosMtxImm
        .matrix_sites = kMatrixSites,
        .g3d_arrays = {.setter = 0x80045AA0u, .state = 0x80655930u, .gx_set_array = 0x80123718u, .cameras = 0x806591B4u,
                       .camera_index = 0x80659182u},
        .fit_sdk = {.nand_content_open = 0x80134B04u, .title_launch = 0x8013A66Cu, .save_space_check = 0x801431F8u,
                    .channel_data = 0x80143E7Cu},
        // The scene manager (its instance pointer kept at 8018BD38) and the scene table (31 rows, the USA's).
        .engine = {.scene_manager = 0x806F8D78u, .scene_table = 0x80448DB0u, .scene_row = 32, .scene_count = 31,
                   .scene_folder = 0x18, .scene_title = 0x1C},
        .kpad = {.base = 0x806E5240u, .stride = 1336, .height = 188},  // (KPADSetSensorHeight, 8012B5E8)
        .board_log = {.calibration = 0x806F6408u},
    },
};

}  // namespace

const Game wii_fit_kor = {
    .id = "RFNK01",
    .revision = 0,
    .exe = "wiifit",
    .title = "Wii Fit",
    .region = "Korea",
    .plan = "data/RFNK01/plan.tsv",
    .sdk = Sdk::rvl_2007,
    .family = Family::wii_fit,
    .languages = kLanguages,
    .programs = kPrograms,
};

}  // namespace fit::games
