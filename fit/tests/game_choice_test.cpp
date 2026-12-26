// Which description a lifted build gets (game.hpp's choose_game, fit/games/all.cpp): by
// main.dol's SHA-256, then its SHA-1, then the disc's ID and revision; any other build of the
// game unchecked, with its own start-up and Wii Fit SDK addresses, its disc's region and that
// region's languages, and every address only the supported build has left out. And the regions.
#include <cstdio>
#include <cstring>
#include <string_view>

#include "game.hpp"

namespace {

int failures = 0;
#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                            \
        }                                                                          \
    } while (0)

using namespace fit;

bool same(const char* a, const char* b) { return std::strcmp(a, b) == 0; }

LiftedBuildView lifted(const char* sha256, const char* sha1, const char* id, unsigned revision, BootAddresses boot = {},
                       FitSdkAddresses fit_sdk = {}) {
    return {sha256, sha1, id, revision, boot, fit_sdk};
}

void test_supported() {
    const Game& base = games::wii_fit;
    const Program& p = base.main_program();
    // The supported main.dol, with what the lift found agreeing (or not found): its own description.
    GameChoice c = choose_game(base, lifted(p.sha256, "", "RFNE01", 1, p.boot, p.fit_sdk));
    CHECK(c.game == &base && c.problem.empty() && c.game->standing == Standing::supported);
    c = choose_game(base, lifted(p.sha256, "", "RFNE01", 1));
    CHECK(c.game == &base && c.problem.empty());
    // The lift found main elsewhere: said, by name.
    BootAddresses moved = p.boot;
    moved.main += 4;
    c = choose_game(base, lifted(p.sha256, "", "RFNE01", 1, moved));
    CHECK(c.game == &base && std::string_view(c.problem).find("main") != std::string_view::npos);
    // And one of the Wii Fit SDK calls.
    FitSdkAddresses calls = p.fit_sdk;
    calls.save_space_check += 8;
    c = choose_game(base, lifted(p.sha256, "", "RFNE01", 1, p.boot, calls));
    CHECK(std::string_view(c.problem).find("room check") != std::string_view::npos);
    // Each game's own, by its hash, whichever game's program asks (the family decides).
    const Game& plus = games::wii_fit_plus;
    c = choose_game(plus, lifted(plus.main_program().sha256, "", "RFPE01", 0, plus.main_program().boot, plus.main_program().fit_sdk));
    CHECK(c.game == &plus && c.problem.empty());
    // The Korean Wii Fit, a supported build of the same game: its own description from the USA game's program.
    const Game& kor = games::wii_fit_kor;
    c = choose_game(base, lifted(kor.main_program().sha256, "", "RFNK01", 0, kor.main_program().boot, kor.main_program().fit_sdk));
    CHECK(c.game == &kor && c.problem.empty() && same(kor.region, "Korea") && kor.languages.size() == 1 && kor.languages[0] == 9);
    c = choose_game(plus, lifted(p.sha256, "", "RFNE01", 1));
    CHECK(c.game != &base && c.game->family == Family::wii_fit_plus && c.game->standing == Standing::unchecked);
}

void test_unchecked() {
    const Game& base = games::wii_fit;
    const BootAddresses found{.stack_top = 1, .sda_base = 2, .sda2_base = 3, .rom_copy_info = 4, .bss_init_info = 5, .init_user = 6,
                              .main = 7, .exit = 8, .db_init = 9, .os_init = 10};
    const FitSdkAddresses calls{.nand_content_open = 11, .title_launch = 12, .save_space_check = 13, .channel_data = 14};
    // A European disc: its ID, region and languages, its own start-up and SDK calls; nothing only revision 1 has.
    GameChoice c = choose_game(base, lifted("dd", "ee", "RFNP01", 0, found, calls));
    CHECK(c.problem.empty() && c.game->standing == Standing::unchecked && c.game->family == Family::wii_fit);
    CHECK(same(c.game->id, "RFNP01") && c.game->revision == 0 && same(c.game->region, "Europe") && same(c.game->exe, "wiifit"));
    CHECK(c.game->languages.size() == 6 && c.game->languages[0] == 1 && c.game->languages[1] == 2);
    const Program& p = c.game->main_program();
    CHECK(same(p.sha256, "dd") && same(p.sha1, "ee") && p.boot.stack_top == 1 && p.boot.os_init == 10 && p.boot.known());
    CHECK(p.fit_sdk.nand_content_open == 11 && p.fit_sdk.save_space_check == 13 && p.fit_sdk.channel_data == 14);
    CHECK(p.gx_load_pos_mtx_imm == 0 && p.engine.scene_manager == 0 && p.kpad.base == 0 && p.board_log.calibration == 0 &&
          p.matrix_sites.empty() && p.hooks.empty());
    // The supported build's ID and revision with another main.dol (a modified one): unchecked too.
    c = choose_game(base, lifted("ff", "", "RFNE01", 1, found, calls));
    CHECK(c.game->standing == Standing::unchecked && same(c.game->region, "USA") && c.game->languages.size() == 3);
    // Japan's and Korea's.
    c = choose_game(games::wii_fit_plus, lifted("gg", "", "RFPJ01", 0, found, calls));
    CHECK(same(c.game->region, "Japan") && c.game->languages.size() == 1 && c.game->languages[0] == 0);
    CHECK(c.game->main_program().board_log.wbc_zero == 0 && c.game->main_program().kpad.base == 0);
    c = choose_game(games::wii_fit_plus, lifted("hh", "", "RFPK01", 0, found, calls));
    CHECK(same(c.game->region, "Korea") && c.game->languages.size() == 1 && c.game->languages[0] == 9);
    // What the lift didn't find stays unknown (start_game says so; sdk_fit.cpp leaves the call out).
    c = choose_game(base, lifted("jj", "", "RFNP01", 0));
    CHECK(!c.game->main_program().boot.known() && c.game->main_program().fit_sdk.title_launch == 0);
}

void test_regions() {
    CHECK(area_of("RFNE01") == Area::usa && area_of("RFNP01") == Area::europe && area_of("RFNJ01") == Area::japan);
    CHECK(area_of("RFPK01") == Area::korea && area_of("RFPD01") == Area::europe && area_of("RFPU01") == Area::europe);
    CHECK(area_languages(Area::usa).size() == 3 && area_languages(Area::europe).size() == 6);
    // Every description: the supported builds, distinct, each with its own build's addresses.
    CHECK(all_games().size() == 3 && all_games()[0] == &games::wii_fit && all_games()[1] == &games::wii_fit_plus &&
          all_games()[2] == &games::wii_fit_kor);
    for (const Game* g : all_games()) {
        const Program& p = g->main_program();
        CHECK(!g->languages.empty() && g->programs.size() >= 1 && g->standing == Standing::supported && p.boot.known());
        CHECK(p.fit_sdk.nand_content_open && p.fit_sdk.title_launch && p.fit_sdk.save_space_check && p.fit_sdk.channel_data);
        CHECK(p.kpad.base && p.kpad.stride && p.kpad.height);
    }
    CHECK(games::wii_fit.family == Family::wii_fit && games::wii_fit_plus.family == Family::wii_fit_plus);
    CHECK(games::wii_fit.main_program().board_log.calibration && games::wii_fit_plus.main_program().board_log.wbc_zero);
    // A program without lifted code (these tests): the supported build's description.
    CHECK(&game() == &games::wii_fit && game_problem().empty());
}

}  // namespace

int main() {
    test_supported();
    test_unchecked();
    test_regions();
    if (failures) {
        std::fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    std::printf("game_choice_test: all checks passed\n");
    return 0;
}
