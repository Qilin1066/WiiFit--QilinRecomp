// "Start again with Wii Fit's save" in Wii Fit Plus (save_import.hpp): Plus's save goes aside whole, once,
// and never without Wii Fit's save there to begin from.
#include "save_import.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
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
int main() {
    const fs::path root = fs::temp_directory_path() / ("fit-save-import-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path plus = root / "wiifitplus", data = plus / "nand/title/00010000/52465045/data", request = plus / "import-wii-fit.txt";
    const fs::path fit_save = root / "wiifit/nand/title/00010000/52464e45/data/RPHealth.dat";
    std::string whole = "RPHE";
    whole.resize(0x50000, '\1');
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
