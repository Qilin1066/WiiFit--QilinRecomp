// The disc folder the game is given (fit/src/disc_folder.hpp): an extracted disc is taken as it
// is, from inside its DATA partition folder, or from its sys folder or main.dol; a disc image,
// a missing folder or one without the disc's files is refused with what to do, naming what lacks.
// Then its header: the game's own disc passes; the other Wii Fit's, another region's or another
// revision's is named as what it is.
#include "disc_folder.hpp"
#include "../../recomp/tests/deep_folder.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}
void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream(p) << "x";
}
// An extracted disc's layout at `root`.
void make_disc(const fs::path& root) {
    for (const char* f : {"sys/main.dol", "sys/boot.bin", "sys/fst.bin", "files/a.arc"}) touch(root / qilin::native_path(f));
}
bool says(const fit::DiscFolder& d, const char* text) { return d.folder.empty() && d.problem.find(text) != std::string::npos; }

// A disc header (the first 0x20 bytes of sys/boot.bin): the ID, then the revision at byte 7.
std::array<uint8_t, 0x20> header(const char* id, uint8_t revision) {
    std::array<uint8_t, 0x20> h{};
    std::memcpy(h.data(), id, 6);
    h[7] = revision;
    return h;
}
bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

}  // namespace

int main() {
    const fs::path top = fs::temp_directory_path() /
                         ("fit-disc-folder-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                          std::to_string(std::random_device{}()));
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } cleanup{top};

    make_disc(top / "plain");
    {
        const fit::DiscFolder d = fit::find_disc_folder(top / "plain");
        check(d.folder == top / "plain" && d.problem.empty() && d.note.empty(), "an extracted disc is taken as given");
    }
    {
        const fit::DiscFolder d = fit::find_disc_folder(top / "plain" / "sys");
        check(d.folder == top / "plain" && d.problem.empty() && !d.note.empty(), "its sys folder: the disc around it, said in the log");
        const fit::DiscFolder slash = fit::find_disc_folder((top / "plain" / "sys").string() + "/");
        check(slash.folder == top / "plain", "its sys folder with a separator after it too");
        const fit::DiscFolder dol = fit::find_disc_folder(top / "plain" / "sys" / "main.dol");
        check(dol.folder == top / "plain" && dol.problem.empty(), "its main.dol: the disc two folders up");
    }
    {
        // Very deep in folders, as the launcher names such a folder on Windows (\\?\C:\...).
        const deep::Folder far_down("fit-disc-folder");
        const fs::path disc = far_down.path / "disc";
        make_disc(disc);
        const fit::DiscFolder d = fit::find_disc_folder(disc);
        check(d.folder == disc && d.problem.empty() && d.note.empty(), "an extracted disc very deep in folders is taken as given");
        check(fit::find_disc_folder(disc / "sys" / "main.dol").folder == disc, "and from its main.dol");
    }
    make_disc(top / "whole" / "DATA");
    fs::create_directories(top / "whole" / "UPDATE" / "sys");
    {
        const fit::DiscFolder d = fit::find_disc_folder(top / "whole");
        check(d.folder == top / "whole" / "DATA" && d.problem.empty() && !d.note.empty(),
              "the whole disc's folder (Extract Entire Disc): its DATA partition");
    }
    {
        touch(top / "game.wbfs");
        check(says(fit::find_disc_folder(top / "game.wbfs"), "is a disc image"), "a disc image is refused, saying how to extract it");
        touch(top / "Game.RVZ");
        check(says(fit::find_disc_folder(top / "Game.RVZ"), "Extract Entire Disc"), "whatever the extension's case");
        touch(top / "notes.txt");
        check(says(fit::find_disc_folder(top / "notes.txt"), "is a file"), "another file is refused");
    }
    check(says(fit::find_disc_folder(top / "nowhere"), "doesn't exist"), "a folder that isn't there is refused");
    {
        make_disc(top / "partial");
        fs::remove(top / "partial" / "sys" / "fst.bin");
        fs::remove_all(top / "partial" / "files");
        const fit::DiscFolder d = fit::find_disc_folder(top / "partial");
        check(says(d, "sys/fst.bin") && says(d, "files/") && !says(d, "sys/main.dol"), "an incomplete disc names what it lacks");
    }
    {
        fs::create_directories(top / "empty");
        check(says(fit::find_disc_folder(top / "empty"), "isn't an extracted disc"), "an empty folder is refused");
        // A folder named sys that isn't a disc's: nothing taken from around it.
        fs::create_directories(top / "empty" / "sys");
        check(says(fit::find_disc_folder(top / "empty" / "sys"), "isn't an extracted disc"), "a sys folder of no disc is refused");
    }

    {
        // The two games as their descriptions have them (fit/games/RFNE01.cpp, RFPE01.cpp).
        fit::Game wii_fit{}, wii_fit_plus{};
        wii_fit.id = "RFNE01", wii_fit.revision = 1, wii_fit.exe = "wiifit", wii_fit.title = "Wii Fit", wii_fit.region = "USA";
        wii_fit_plus.id = "RFPE01", wii_fit_plus.revision = 0, wii_fit_plus.exe = "wiifitplus", wii_fit_plus.title = "Wii Fit Plus";
        wii_fit_plus.region = "USA";
        const auto problem = [&](const std::array<uint8_t, 0x20>& h, const fit::Game& g) {
            return fit::disc_header_problem("boot.bin", h, g, {&wii_fit, &wii_fit_plus});
        };
        check(problem(header("RFNE01", 1), wii_fit).empty() && problem(header("RFPE01", 0), wii_fit_plus).empty(), "each game's own disc passes");
        const std::string other = problem(header("RFPE01", 0), wii_fit);
        check(has(other, "Wii Fit Plus's disc") && has(other, "play it with wiifitplus"), "the other game's disc names the program that plays it");
        const std::string region = problem(header("RFNP01", 0), wii_fit);
        check(has(region, "another region") && has(region, "RFNP01") && has(region, "USA"), "another region's release is named so");
        const std::string revision = problem(header("RFNE01", 0), wii_fit);
        check(has(revision, "revision 0") && has(revision, "revision 1"), "another revision names both revisions");
        const std::string stranger = problem(header("RSPE01", 1), wii_fit);
        check(has(stranger, "isn't Wii Fit's disc") && has(stranger, "RSPE01"), "another game's disc is refused, naming its ID");
        std::array<uint8_t, 0x20> junk = header("RF\x01" "E\xFF" "1", 1);
        check(has(problem(junk, wii_fit), "RF?E?1"), "an unprintable ID is shown with its bytes replaced");
        check(has(fit::disc_header_problem("boot.bin", std::span(junk).first(8), wii_fit, {&wii_fit}), "too short"), "a short header is refused");
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
