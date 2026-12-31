// "Start again with Wii Fit's save" in Wii Fit Plus (save_import.hpp): Plus's save goes aside whole, once,
// and never without Wii Fit's save there to begin from.
#include "save_import.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
namespace fs = std::filesystem;
namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}
void put(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}
std::string get(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
}  // namespace
// The two sums at a Wii Fit save's end: its 16-bit words, and their complements.
std::string sums(const std::string& bytes) {
    unsigned a = 0, b = 0;
    for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
        const unsigned word = static_cast<unsigned char>(bytes[i]) * 256u + static_cast<unsigned char>(bytes[i + 1]);
        a += word, b += word ^ 0xFFFFu;
    }
    return {static_cast<char>(a >> 8), static_cast<char>(a), static_cast<char>(b >> 8), static_cast<char>(b)};
}
int main() {
    const fs::path root = fs::temp_directory_path() / ("fit-save-import-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path plus = root / "wiifitplus", data = plus / "nand/title/00010000/52465045/data", request = plus / "import-wii-fit.txt";
    const fs::path fit_save = root / "wiifit/nand/title/00010000/52464e45/data/RPHealth.dat";
    std::string whole = "RPHE0000";
    whole.resize(0x4C198, '\1');
    whole += sums(whole);
    whole.resize(0x50000, '\0');
    std::string error;
    fs::path aside;

    fs::create_directories(plus);
    check(!fit::plus_has_save(plus) && fit::apply_wii_fit_import(plus, aside, error) && aside.empty(), "nothing asked, nothing done");
    put(data / "FitPlus0.dat", "mine");
    put(data / "FitPlus1.dat", "mine too");
    check(fit::plus_has_save(plus) && fit::wii_fit_save(plus).empty() && !fit::request_wii_fit_import(plus, error) && !error.empty() &&
              !fs::exists(request),
          "without Wii Fit's save nothing can be asked");
    put(fit_save, "RPHE");
    check(fit::wii_fit_save(plus).empty(), "a save cut short isn't offered");
    put(fit_save, std::string(0x50000, '\2'));
    check(fit::wii_fit_save(plus).empty(), "nor one still encrypted");
    std::string damaged = whole;
    damaged[0x9200] ^= 1;
    put(fit_save, damaged);
    check(fit::wii_fit_save(plus).empty(), "nor a damaged one: Plus would begin an empty save, the player's put aside for nothing");
    const fs::path second = fit_save.parent_path() / "RPWiiFit.dat";
    put(second, whole);
    check(fit::wii_fit_save(plus) == second, "unless Wii Fit's second copy is whole: Plus reads that one then");
    fs::remove(second);
    std::string other_version = whole;
    other_version[7] = '1';
    put(fit_save, other_version);
    check(fit::wii_fit_save(plus).empty(), "nor one of a version Plus doesn't know");
    put(fit_save, whole);
    check(fit::wii_fit_save(plus) == fit_save, "the Wii Fit beside it is found");
    check(fit::wii_fit_save(root / "wiifit").empty(), "and only by Wii Fit Plus");

    check(fit::request_wii_fit_import(plus, error) && get(data / "FitPlus0.dat") == "mine", "asked for, nothing moves yet");
    const std::string asked = get(request);
    fs::remove(fit_save);
    check(!fit::apply_wii_fit_import(plus, aside, error) && !error.empty() && get(data / "FitPlus0.dat") == "mine" && !fs::exists(request),
          "Wii Fit's save gone meanwhile: Plus keeps its own, and isn't asked again");
    put(fit_save, whole);
    put(request, asked);
    check(fit::apply_wii_fit_import(plus, aside, error) && !aside.empty() && get(aside / "FitPlus0.dat") == "mine" &&
              get(aside / "FitPlus1.dat") == "mine too" && !fit::plus_has_save(plus) && !fs::exists(request),
          "Plus's save is put aside whole, and the request forgotten");
    check(get(fit_save) == whole, "Wii Fit's own save is untouched");
    // The game made its new save, but the request had stayed (the program ended before it was removed).
    put(data / "FitPlus0.dat", "new");
    put(request, asked);
    check(fit::apply_wii_fit_import(plus, aside, error) && aside.empty() && get(data / "FitPlus0.dat") == "new" && !fs::exists(request),
          "a request already carried out doesn't move the new save");
    put(request, "../wiifit\n");
    check(!fit::apply_wii_fit_import(plus, aside, error) && get(data / "FitPlus0.dat") == "new" && get(fit_save) == whole && !fs::exists(request),
          "a request that names another folder is refused");
    // The way back: the save put aside gets its place again, and the one there goes aside.
    std::vector<fit::SaveAside> kept = fit::saves_aside(plus);
    check(kept.size() == 1 && !kept[0].when.empty(), "the save put aside is listed");
    const std::string mine = kept.empty() ? std::string("none") : kept[0].name;
    fs::create_directories(plus / "save-before-wii-fit-12");
    put(plus / "save-before-wii-fit-x/FitPlus0.dat", "no");
    check(fit::saves_aside(plus).size() == 1, "an empty folder or another name isn't");
    bool put_back = false;
    check(!fit::request_save_back(plus, "../wiifit", error) && !fit::request_save_back(plus, "save-before-wii-fit-12", error) && !fs::exists(request),
          "nor can one that isn't there be asked for");
    check(fit::request_save_back(plus, mine, error) && get(data / "FitPlus0.dat") == "new", "asked back, nothing moves yet");
    const std::string back = get(request);
    check(fit::apply_wii_fit_import(plus, aside, error, &put_back) && put_back && get(data / "FitPlus0.dat") == "mine" &&
              get(data / "FitPlus1.dat") == "mine too" && get(aside / "FitPlus0.dat") == "new" && !fs::exists(plus / mine) && !fs::exists(request),
          "it is back whole, and the newer one is put aside");
    put(request, back);
    check(fit::apply_wii_fit_import(plus, aside, error, &put_back) && !put_back && get(data / "FitPlus0.dat") == "mine" && !fs::exists(request),
          "a request already carried out changes nothing");
    // Ended between the two renames: the next start goes on.
    kept = fit::saves_aside(plus);
    check(kept.size() == 1 && fit::request_save_back(plus, kept[0].name, error), "and back again");
    const std::string first_line = get(request).substr(0, get(request).find('\n'));
    fs::rename(data, plus / first_line);
    check(fit::apply_wii_fit_import(plus, aside, error, &put_back) && put_back && get(data / "FitPlus0.dat") == "new" &&
              get(plus / first_line / "FitPlus0.dat") == "mine" && !fs::exists(request),
          "a power cut half way: both saves are there, each in its place");
#if defined(_WIN32)
    {   // The one asked back is held by another program: the save there was stays (the wait for it is a second).
        fit::request_save_back(plus, first_line, error);
        std::ifstream held(plus / first_line / "FitPlus0.dat", std::ios::binary);
        check(!fit::apply_wii_fit_import(plus, aside, error, &put_back) && !error.empty() && get(data / "FitPlus0.dat") == "new" &&
                  fit::saves_aside(plus).size() == 1 && !fs::exists(request),
              "the one asked back is held open: the present save stays in its place");
    }
#endif
    fs::remove(data / "FitPlus0.dat");
    put(data / "FitPlus1.dat", "second");
    check(fit::plus_has_save(plus), "Plus with only its second copy left still has a save");
    // Asked twice in one second, or with the clock set back: never a name that is taken.
    fit::request_wii_fit_import(plus, error);
    const std::string one = get(request);
    fs::create_directories(plus / one.substr(0, one.size() - 1));
    fit::request_wii_fit_import(plus, error);
    check(get(request) != one, "a name that is taken isn't chosen");
    fs::remove(request);
    // A copy placed in Plus's own flash comes first, as the game reads it.
    const fs::path own = plus / "nand/title/00010000/52464e45/data/RPHealth.dat";
    put(own, whole);
    check(fit::wii_fit_save(plus) == own, "a copy in Plus's own folder comes first");
    put(own, "RP");
    check(fit::wii_fit_save(plus).empty(), "also a bad one: the game would read it");
    std::error_code gone;
    fs::remove_all(root, gone);
    return failures ? 1 : 0;
}
