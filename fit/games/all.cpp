// Every build's description, and the choice of one for the build a program
// was lifted from (game.hpp: all_games, choose_game, area_of). As Wii Sports
// QilinRecomp's rp/games/all.cpp, with the Wii Fit games' own addresses.
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "game.hpp"

namespace fit {

namespace {
constexpr const Game* kAll[] = {&games::wii_fit, &games::wii_fit_plus, &games::wii_fit_kor};

constexpr uint8_t kJapan[] = {0};
constexpr uint8_t kUsa[] = {1, 3, 4};               // English, French, Spanish
constexpr uint8_t kEurope[] = {1, 2, 3, 4, 5, 6};   // English, German, French, Spanish, Italian, Dutch
constexpr uint8_t kKorea[] = {9};

const char* area_name(Area a) {
    switch (a) {
    case Area::japan: return "Japan";
    case Area::europe: return "Europe";
    case Area::korea: return "Korea";
    case Area::usa: break;
    }
    return "USA";
}

// What choose_game makes lives as long as the program (game() hands it out).
std::mutex g_lock;
std::deque<Game> g_games;
std::deque<std::vector<Program>> g_programs;
std::deque<std::string> g_text;
const char* keep(std::string s) { return g_text.emplace_back(std::move(s)).c_str(); }

// One address of a description against the lift's: the description's zero filled from the lift,
// a disagreement named in `problem`.
void take(std::string& problem, uint32_t& mine, uint32_t found, const char* name) {
    if (!mine) mine = found;
    else if (found && found != mine) problem += std::string(problem.empty() ? "" : ", ") + name;
}

// Where a description's start-up and Wii Fit SDK addresses and the lift's disagree ("" if
// nowhere); fills the description's zeros from the lift's.
std::string merge(Program& p, const LiftedBuildView& lifted) {
    std::string problem;
    BootAddresses& b = p.boot;
    const BootAddresses& l = lifted.boot;
    take(problem, b.stack_top, l.stack_top, "the stack's top");
    take(problem, b.sda_base, l.sda_base, "_SDA_BASE_");
    take(problem, b.sda2_base, l.sda2_base, "_SDA2_BASE_");
    take(problem, b.rom_copy_info, l.rom_copy_info, "__rom_copy_info");
    take(problem, b.bss_init_info, l.bss_init_info, "__bss_init_info");
    take(problem, b.init_user, l.init_user, "__init_user");
    take(problem, b.main, l.main, "main");
    take(problem, b.exit, l.exit, "exit");
    take(problem, b.db_init, l.db_init, "DBInit");
    take(problem, b.os_init, l.os_init, "OSInit");
    FitSdkAddresses& f = p.fit_sdk;
    const FitSdkAddresses& lf = lifted.fit_sdk;
    take(problem, f.nand_content_open, lf.nand_content_open, "the channel's content open");
    take(problem, f.title_launch, lf.title_launch, "the title launch");
    take(problem, f.save_space_check, lf.save_space_check, "the save's room check");
    take(problem, f.channel_data, lf.channel_data, "the channel's data read");
    return problem;
}
}  // namespace

std::span<const Game* const> all_games() { return kAll; }

Area area_of(const char* id) {
    switch (id && std::strlen(id) >= 4 ? id[3] : 'E') {
    case 'J': return Area::japan;
    case 'K': return Area::korea;
    // Europe's and Australia's discs (P), and Europe's by language (D German, F French, S Spanish,
    // I Italian, H Dutch, X/Y/Z other mixes, U Australia).
    case 'P': case 'D': case 'F': case 'S': case 'I': case 'H': case 'X': case 'Y': case 'Z': case 'U': return Area::europe;
    default: return Area::usa;
    }
}

std::span<const uint8_t> area_languages(Area area) {
    switch (area) {
    case Area::japan: return kJapan;
    case Area::europe: return kEurope;
    case Area::korea: return kKorea;
    case Area::usa: break;
    }
    return kUsa;
}

GameChoice choose_game(const Game& supported, const LiftedBuildView& lifted) {
    const std::lock_guard lock(g_lock);
    const auto same = [](const char* a, const char* b) { return a && b && *a && std::strcmp(a, b) == 0; };
    const Game* match = nullptr;
    for (const Game* g : kAll)  // by main.dol's SHA-256, then its SHA-1
        if (g->family == supported.family && same(g->main_program().sha256, lifted.sha256)) match = g;
    if (!match)
        for (const Game* g : kAll)
            if (g->family == supported.family && same(g->main_program().sha1, lifted.sha1)) match = g;
    if (!match)  // then the disc's ID and revision, for a build described without its main.dol's SHA-256
        for (const Game* g : kAll)
            if (g->family == supported.family && !*g->main_program().sha256 && same(g->id, lifted.disc_id) &&
                g->revision == lifted.revision)
                match = g;

    std::string problem;
    if (match && match->standing == Standing::supported) {
        Program p = match->main_program();
        problem = merge(p, lifted);
        if (!problem.empty())
            problem = std::string("main.dol's start-up or SDK isn't where the description says (") + problem + "): fit/games/" +
                      match->id + ".cpp";
        return {match, problem.empty() ? std::string_view() : keep(problem)};
    }
    // A described build: its description, with what only the lift knows; any other: the game's, with the build's own.
    Game& g = g_games.emplace_back(match ? *match : supported);
    std::vector<Program>& programs = g_programs.emplace_back(g.programs.begin(), g.programs.end());
    Program& p = programs[0];
    p.sha256 = keep(lifted.sha256 ? lifted.sha256 : "");
    p.sha1 = keep(lifted.sha1 ? lifted.sha1 : "");
    if (!match) {
        g.id = keep(lifted.disc_id ? lifted.disc_id : supported.id);
        g.revision = static_cast<uint8_t>(lifted.revision);
        const Area area = area_of(g.id);
        g.region = area_name(area);
        if (area != area_of(supported.id)) g.languages = area_languages(area);
        g.standing = Standing::unchecked;
        // Addresses only the supported build has: left out (their features off); the start-up and
        // the Wii Fit SDK calls are the lift's.
        p.boot = BootAddresses{};
        p.hooks = {};
        p.gx_load_pos_mtx_imm = 0;
        p.matrix_sites = {};
        p.g3d_arrays = {};
        p.wenc_get_encode_data = 0;
        p.fit_sdk = {};
        p.engine = {};
        p.kpad = {};
        p.board_log = {};
    }
    problem = merge(p, lifted);
    if (!problem.empty())
        problem = std::string("main.dol's start-up or SDK isn't where the description of ") + g.id + " revision " +
                  std::to_string(g.revision) + " says (" + problem + ")";
    g.programs = programs;
    return {&g, problem.empty() ? std::string_view() : keep(problem)};
}

}  // namespace fit
