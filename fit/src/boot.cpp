// Booting the game: main.dol into MEM1, the boot information the disc loader
// leaves in low memory, then what __start does, natively (the plan replaces
// the start-up code: docs/code-analysis.md). Which game, and where its
// start-up code is, come from its description (game.hpp).
#include "qilin/rt/report.hpp"
#include "boot.hpp"

#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "disc_folder.hpp"
#include "dol.hpp"
#include "game.hpp"
#include "os.hpp"
#include "sc.hpp"
#include "threads.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/file.hpp"
#include "qilin/rt/system.hpp"

namespace fit {
namespace rt = qilin::rt;

namespace {

std::vector<uint8_t> read_file(const std::filesystem::path& p) {
    std::vector<uint8_t> out;
    if (FILE* f = rt::open_file(p, "rb")) {
        uint8_t buf[65536];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.insert(out.end(), buf, buf + n);
        std::fclose(f);
    } else {
        rt::fatal(nullptr, "cannot read %s", qilin::utf8_path(p).c_str());
    }
    return out;
}

// What the console leaves in low memory before a disc game's first instruction, by WiiBrew ("Memory
// map", "IOS53"), YAGCD's chapter 4.2.1 and the game's OSInit, which reads the memory's sizes and arenas
// here. Only the words with a public source for their value: the rest of the area stays zero.
void write_boot_info(std::span<const uint8_t> disc_header) {
    struct Word {
        uint32_t at, value;
    };
    static constexpr Word kWords[] = {
        {0x80000020, 0x0D15EA5E}, {0x80000024, 1},           // started from a disc; the area's version
        {0x80000028, 0x01800000}, {0x800000F0, 0x01800000},  // MEM1: 24 MB, real and simulated
        {0x8000002C, 0x00000023},                            // the board
        {0x80000030, 0},          {0x80000034, 0x817FEC60},  // MEM1's arena: no start given, its end (place_fst lowers it)
        {0x800000EC, 0x81800000}, {0x800000F4, 0},           // the debug monitor's place; no BI2
        {0x800000F8, 0x0E7BE2C0}, {0x800000FC, 0x2B73A840},  // the bus's and the processor's clock: 243 and 729 MHz
        {0x80003100, 0x01800000}, {0x80003104, 0x01800000},  // MEM1 again, as the Wii's OSInit reads it,
        {0x8000310C, 0},          {0x80003110, 0x81800000},  // its arena's start (none given) and its end
        {0x80003118, 0x04000000}, {0x8000311C, 0x04000000},  // MEM2: 64 MB, real and simulated,
        {0x80003124, 0x90000800}, {0x80003128, 0x935E0000},  // and its arena (the end: observed)
        {0x80003138, 0x00000011},                            // Hollywood's version
        {0x80003140, 0x0035161F},                            // IOS 53, version 5663
        {0x80003148, 0x93600000}, {0x8000314C, 0x93620000},  // IOS's own heap
    };
    for (const Word& w : kWords) rt::poke32(w.at, w.value);
    rt::poke32(0x800000CC, eu_rgb60() ? 5 : 0);  // the TV: PAL at 60 Hz, or NTSC
    rt::poke8(0x8000315C, 0x80);
    rt::poke16(0x8000315E, 0x0113);
    rt::poke8(0x80003184, 0x80);  // a disc game
    // The disc header's first 32 bytes, and the game's four-letter code again.
    std::memcpy(rt::guest_ptr(0x80000000), disc_header.data(), 32);
    std::memcpy(rt::guest_ptr(0x80003180), disc_header.data(), 4);
}

}  // namespace

void load_game(const std::filesystem::path& folder) {
    const Game& g = game();
    const Program& program = g.main_program();
    set_game_folder(folder);
    const auto boot_path = folder / "sys" / "boot.bin";
    const std::vector<uint8_t> boot = read_file(boot_path);
    // Which disc it is, before main.dol's SHA-256, which only says "not the supported build".
    // (The game is the build this program was lifted from, game.hpp's choose_game: its disc's ID and revision.)
    if (const std::string problem = disc_header_problem(qilin::utf8_path(boot_path), boot, g, all_games(), false); !problem.empty())
        rt::fatal(nullptr, "%s", problem.c_str());
    const auto dol_path = folder / program.dol;
    auto dol = qilin::Dol::load(dol_path);
    if (!dol) rt::fatal(nullptr, "%s: %s", qilin::utf8_path(dol_path).c_str(), dol.error().c_str());
    if (!game_problem().empty())
        rt::fatal(nullptr, "%s (%s, %s revision %u): %.*s", g.title, g.region, g.id, unsigned(g.revision), int(game_problem().size()),
                  game_problem().data());
    if (dol->sha256 != program.sha256)
        rt::fatal(nullptr, "%s isn't the build this program was made from (%s, %s, %s revision %u): SHA-256 %s. The disc's header says "
                  "it is that disc, so its main.dol was changed (a mod, or a bad extraction): extract the disc again from an unmodified "
                  "image, or build the game again from this disc",
                  qilin::utf8_path(dol_path).c_str(), g.title, g.region, g.id, unsigned(g.revision), dol->sha256.c_str());
    if (boot[7] != g.revision)
        rt::log("disc: partition revision %u has the same main.dol as this build", unsigned(boot[7]));
    if (g.standing != Standing::supported)
        rt::log("disc: %s (%s, %s revision %u) is %s: not tried with this port, its addresses found by their shape when it was "
                "built. Anything that goes wrong may be this build's own.",
                g.title, g.region, g.id, unsigned(g.revision),
                g.standing == Standing::described ? "a build described from a decompilation's map" : "a build taken unchecked");
    // The image covers every section and the BSS; bytes outside the sections are zero.
    std::memcpy(rt::guest_ptr(dol->base()), dol->image().data(), dol->image().size());

    write_boot_info(std::span(boot).first(0x20));
    place_fst();
}

[[noreturn]] void start_game() {
    const BootAddresses& b = game().main_program().boot;
    if (!b.known() || !b.db_init || !b.os_init)
        rt::fatal(nullptr, "%s: the start-up addresses of main.dol aren't in the game's description yet (fit/games/%s.cpp, BootAddresses)",
                  game().title, game().id);
    rt::Cpu c = rt::new_cpu();
    rt::set_thread_cpu(&c);  // for a crash report's call stack
    init_threads(c);
    // __init_registers: the stack and the two small-data bases.
    c.r[1] = b.stack_top;
    c.r[2] = b.sda2_base;
    c.r[13] = b.sda_base;
    // __init_hardware (FP on, paired singles on, FPRs and caches cleared) has
    // nothing left to do: the Cpu starts zeroed, with both on.
    // The outermost frame: a back chain and LR of -1 end the stack.
    c.r[1] -= 8;
    rt::poke32(c.r[1], 0xFFFFFFFFu);
    rt::poke32(c.r[1] + 4, 0xFFFFFFFFu);
    // __init_data: copy each ROM section to its address (none moves in a DOL),
    // zero each BSS range.
    for (uint32_t e = b.rom_copy_info; rt::peek32(e + 8) != 0; e += 12) {
        const uint32_t rom = rt::peek32(e), to = rt::peek32(e + 4), size = rt::peek32(e + 8);
        if (rom != to) std::memmove(rt::guest_ptr(to), rt::guest_ptr(rom), size);
    }
    for (uint32_t e = b.bss_init_info; rt::peek32(e + 4) != 0; e += 8)
        std::memset(rt::guest_ptr(rt::peek32(e)), 0, rt::peek32(e + 4));
    rt::poke32(0x80000044u, 0);  // the debugger's exception mask
    // DBInit, OSInit: native (os.cpp). No debugger, so no MetroTRK.
    rt::call(c, b.db_init);
    rt::call(c, b.os_init);
    // __check_pad3 resets when the buttons that ask for it are held at boot: none are.
    rt::call(c, b.init_user);  // static constructors
    c.r[3] = 0;                // argc
    c.r[4] = 0;                // argv
    rt::call(c, b.main);
    rt::call(c, b.exit);  // exit(main's result)
    rt::fatal(&c, "exit returned");
}

}  // namespace fit
