// Which game this program is: everything that differs between Wii Fit and Wii
// Fit Plus, as data the shared runtime reads. The runtime
// (fit/src) is compiled once; each game's description is in fit/games/<id>.cpp,
// and each executable picks its own with one small file compiled for it
// (fit/games/select.cpp, -DFIT_GAME=<name>), as CMake's fit_game() does.
//
// An address of 0 is one not known yet: what needs it says so and stops, or
// leaves its feature off (pictures between frames without matrix sites, the
// speaker check without the encoder).
//
// Runtime code: no std::format (macOS 10.15).
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "qilin/rt/system.hpp"

namespace fit {

// Which game, whatever the build: what the runtime does differently for each
// (the board's log), never which disc it is.
enum class Family : uint8_t { wii_fit, wii_fit_plus };

// The console's region, from the disc's game ID (its fourth letter): what the
// console reports (SCGetProductArea, VIGetTvFormat, SCGetEuRgb60Mode) and the
// languages a disc of that region has when its description doesn't say.
enum class Area : uint8_t { japan, usa, europe, korea };
Area area_of(const char* id);
// SC language codes (SCGetLanguage: 0 Japanese, 1 English, 2 German, 3 French,
// 4 Spanish, 5 Italian, 6 Dutch, 9 Korean) a disc of that region has.
std::span<const uint8_t> area_languages(Area area);

// The Revolution SDK a game links. Wii Fit links the builds of August to
// December 2007 (OS, GX and NAND Dec 2007, WPAD Feb 2008), whose structures
// are those of Wii Sports' 2007 SDK; Wii Fit Plus links Wii Sports Resort's
// 2009 builds (WPAD Mar 2009). Where a replaced SDK function's guest structures
// differ between the two, the replacement branches on game().sdk.
enum class Sdk : uint8_t {
    rvl_2007,  // Wii Fit
    rvl_2009,  // Wii Fit Plus
};

// What __start does and the OS globals the runtime sets, in one lifted program
// (boot.cpp, os.cpp). Found by reading the program's code: __init_registers
// gives the stack top and the two small-data bases, __init_data the copy and
// zero tables.
struct BootAddresses {
    uint32_t stack_top = 0;      // _stack_addr (r1)
    uint32_t sda_base = 0;       // _SDA_BASE_ (r13)
    uint32_t sda2_base = 0;      // _SDA2_BASE_ (r2)
    uint32_t rom_copy_info = 0;  // __rom_copy_info: {rom, address, size}, size 0 ends
    uint32_t bss_init_info = 0;  // __bss_init_info: {address, size}, size 0 ends
    uint32_t init_user = 0;      // __init_user: the static constructors
    uint32_t main = 0;           // main(argc, argv)
    uint32_t exit = 0;           // exit(status)
    uint32_t db_init = 0;        // DBInit
    uint32_t os_init = 0;        // OSInit
    // OSArena's globals (small data): __OSArenaLo/Hi and the MEM2 pair.
    uint32_t arena_lo_mem1 = 0, arena_hi_mem1 = 0, arena_lo_mem2 = 0, arena_hi_mem2 = 0;
    bool known() const { return stack_top && sda_base && sda2_base && rom_copy_info && bss_init_info && init_user && main && exit; }
};

// The SDK calls only the Wii Fit games' builds have, which the plan replaces
// (sdk_fit.cpp), in one build: the Wii Fit Channel's side of the console and
// NAND's error log. Found again at lift time by their shape
// (the lift's fit_sdk.* rows, sdk_fingerprints.py), so another build of a game
// gets its own; 0: not known, and the call is left to the lifted code.
struct FitSdkAddresses {
    uint32_t nand_content_open = 0;  // NAND's error log (callback, printf format, ...); the name is the fingerprints' row's
    uint32_t title_launch = 0;       // the launch of another title (the channel)
    uint32_t save_space_check = 0;   // NANDCheckAsync's caller: room for the channel before it is installed
    uint32_t channel_data = 0;       // the read of the channel's data when a profile begins
};

// Objects of the game's engine the runtime reads, in one build: 0 where not
// known, which leaves what needs it off.
struct EngineAddresses {
    uint32_t scene_manager = 0;  // where RPSysSceneMgr's instance pointer is kept (its current scene's ID at +0x18)
    // The game's table of its scenes, one row a scene: its ID (a word at the row's start), its folder on the
    // disc ("RPHealthStep/") and its internal title ("Step Class", "Segway"), each a string pointer at the
    // offsets given. The board's exercise mapping and the Nunchuk follow the scene by it. 0: not known.
    uint32_t scene_table = 0;
    uint16_t scene_row = 0;    // the row's size
    uint16_t scene_count = 0;  // the rows
    uint8_t scene_folder = 0, scene_title = 0;
};

// KPAD's channels (inside_kpads), for the aiming height KPADSetSensorHeight
// keeps (wpad.cpp): the first's address, the distance between them, and the
// height's offset in one. 0: not known, the console's usual height is used.
struct KpadLayout {
    uint32_t base = 0, stride = 0, height = 0;
};

// What FIT_BOARD_LOG=1 adds to the board's log line in one build (wpad.cpp):
// 0 where not known, and the line has the board's own readings only.
struct BoardLogAddresses {
    uint32_t calibration = 0;      // Wii Fit: the three u16 of its calibration
    uint32_t wbc_zero = 0;         // Wii Fit Plus: WBC's zero points (WBCSetZEROPoint: doubles, 56 bytes a sensor)
    uint32_t wbc_calibration = 0;  // Wii Fit Plus: WBC's calibration (three u16 readings a sensor)
};

// A call site of GXLoadPosMtxImm whose loads the recorder tags for pictures
// between frames (mtxtag.cpp, interp.hpp): by its return address, which thing
// each load is and where the camera's view is.
struct MatrixSite {
    enum class View : uint8_t {
        k4x4At,         // a 4x4 with rows as vectors at view_at (an engine's current camera), transposed to GX's 3x4
        k3x4At,         // GX's 3x4 at view_at
        kCallerStack,   // GX's 3x4 at the caller's r1 + view_at
        kIndexed3x4At,  // GX's 3x4 at view_at + view_stride * the u16 at view_index (one of an engine's cameras)
        kFlat,          // none: the identity, the matrix already in the screen's units (a 2D layout's panes)
    };
    uint32_t lr;         // the return address
    uint8_t reg = 0;     // the register that tells which thing (0: none; loads pair by their order)
    int16_t field = -1;  // the thing is the word at that register plus this (-1: the register itself)
    View view = View::k4x4At;
    uint32_t view_at = 0;
    uint32_t view_index = 0;  // kIndexed3x4At: the camera's number, a u16
    uint16_t view_stride = 0;
};

// One lifted program: main.dol. (A game handing over to a second program would
// list it here; a program past the first needs its lifted code in a namespace
// of its own and a hand-over in the runtime.)
struct Program {
    const char* name;    // "main", "mpls_movie"
    const char* dol;     // on the extracted disc: "sys/main.dol"
    const char* sha256;  // the build's, lower-case hex ("" if not known: a build described without its disc)
    const char* sha1 = "";  // also known by its SHA-1 (a decompilation's build.sha1)
    bool built = true;   // lifted and linked into the executable
    BootAddresses boot{};
    // Replacements particular to this program (widescreen and other
    // enhancements, fixes), beside the shared SDK ones: for rt::provide.
    std::span<const qilin::rt::Provided> hooks{};
    uint32_t camera_set_perspective = 0;  // NW4R camera setter in this build's lift plan
    // Pictures between frames: GXLoadPosMtxImm's address and the call sites
    // tagged. Without the address or any site, they aren't offered.
    uint32_t gx_load_pos_mtx_imm = 0;
    std::span<const MatrixSite> matrix_sites{};
    // NW4R g3d's models load their matrices by index (GXLoadPosMtxIndx and their shapes' display
    // lists) from the arrays G3DState's setter gives GX before each is drawn, worked out under
    // g3d's current camera. The setter is replaced (its plan row) to say which camera that is, so
    // those loads blend between frames: the setter, where it keeps the three arrays, GXSetArray,
    // and the cameras as kIndexed3x4At's (48-byte matrices from `cameras`, the u16 at `camera_index`).
    struct G3dArrays {
        uint32_t setter = 0, state = 0, gx_set_array = 0, cameras = 0, camera_index = 0;
    } g3d_arrays{};
    // The SDK's WENC encoder (state, flag, samples, count, out), for
    // --check-speaker.
    uint32_t wenc_get_encode_data = 0;
    FitSdkAddresses fit_sdk{};
    EngineAddresses engine{};
    KpadLayout kpad{};
    BoardLogAddresses board_log{};
};

// How the description of the running build was chosen (all.cpp's choose_game).
enum class Standing : uint8_t {
    supported,  // the build this port is played on: its description, checked against the disc
    described,  // a build described without its disc here (from a decompilation's map): not tried
    unchecked,  // a build not described at all: the game's description with its own addresses found by shape
};

struct Game {
    const char* id;        // the disc's game ID: "RFNE01"
    uint8_t revision;      // the disc's revision
    const char* exe;       // "wiifit": the executable, <exe>.ini, <exe>.log, the data folder qilin/<exe>
    const char* title;     // "Wii Fit": the window, the menu, messages
    const char* region;    // "USA"
    const char* plan;      // the library plan, from the source tree: "data/RFNE01/plan.tsv"
    Sdk sdk;
    Family family;
    Standing standing = Standing::supported;
    std::span<const uint8_t> languages;  // SC language codes the disc has (SCGetLanguage: 1 English, 3 French, 4 Spanish, ...)
    std::span<const Program> programs;   // [0]: main.dol
    const Program& main_program() const { return programs[0]; }
};

// This program's game (fit/games/select.cpp, compiled into each executable):
// the description of the build it was lifted from (qilin/rt/lifted_build.hpp),
// chosen by choose_game; before that is known, or in a program without lifted
// code, the game's supported build's.
const Game& game();

// Every build's description (fit/games/<id>.cpp), the supported ones first.
namespace games {
extern const Game wii_fit;       // RFNE01 revision 1
extern const Game wii_fit_plus;  // RFPE01 revision 0
extern const Game wii_fit_kor;   // RFNK01 revision 0 (Korea)
}  // namespace games
std::span<const Game* const> all_games();

// The description for the build a program was lifted from (fit/games/all.cpp), of the
// game whose supported build is `supported`: the one with main.dol's SHA-256, else its
// SHA-1, else the disc's ID and revision; else the game's own, unchecked, with the
// build's own start-up and SDK addresses (found at lift time by their shape), the disc's
// ID, revision and region, and every address only one build has (matrix sites, the
// engine's objects, KPAD's channels, the board log's) left out. Where a description and
// the lifted record disagree, `problem` says so (load_game stops with it). Never fatal:
// game() calls it.
struct GameChoice {
    const Game* game;
    std::string_view problem;  // "" if none
};
struct LiftedBuildView {  // (lifted_build.hpp's Build, without the header: the tests make these)
    const char* sha256;
    const char* sha1;
    const char* disc_id;
    unsigned revision;
    BootAddresses boot;        // from __start's shape (db_init and os_init from the SDK table)
    FitSdkAddresses fit_sdk{};  // the lift's fit_sdk.* rows
};
GameChoice choose_game(const Game& supported, const LiftedBuildView& lifted);
// What choose_game said about this program's build ("" if nothing).
std::string_view game_problem();

}  // namespace fit
