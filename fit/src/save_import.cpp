#include "save_import.hpp"
#include "qilin/rt/file.hpp"
#include <chrono>
#include <cstdio>
#include <memory>
#include <string_view>
#include <system_error>

namespace fit {
namespace fs = std::filesystem;
namespace {
constexpr const char* kRequest = "import-wii-fit.txt";
constexpr std::string_view kAside = "save-before-wii-fit-";
constexpr uintmax_t kWiiFitBytes = 0x50000;  // RPHealth.dat, whole
fs::path plus_data(const fs::path& folder) { return folder / "nand" / "title" / "00010000" / "52465045" / "data"; }

bool is_wii_fit_save(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) != kWiiFitBytes || ec) return false;
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> in(qilin::rt::open_file(file, "rb"), &std::fclose);
    char magic[4] = {};
    return in && std::fread(magic, 1, 4, in.get()) == 4 && std::string_view(magic, 4) == "RPHE";
}
}  // namespace

fs::path wii_fit_save(const fs::path& folder) {
    if (folder.filename() != "wiifitplus") return {};  // (nand.cpp's read_path looks no further either)
    // (Its own copy first, and nothing else if there is one: as the game will read it.)
    const fs::path relative = fs::path("title") / "00010000" / "52464e45" / "data" / "RPHealth.dat";
    const fs::path own = folder / "nand" / relative;
    std::error_code ec;
    const fs::path file = fs::exists(own, ec) || ec ? own : folder.parent_path() / "wiifit" / "nand" / relative;
    return is_wii_fit_save(file) ? file : fs::path();
}

bool plus_has_save(const fs::path& folder) {
    std::error_code ec;
    return fs::is_regular_file(plus_data(folder) / "FitPlus0.dat", ec);
}

bool request_wii_fit_import(const fs::path& folder, std::string& error) {
    if (wii_fit_save(folder).empty()) {
        error = "Wii Fit's save wasn't found";
        return false;
    }
    // The name is chosen now, so a start that was cut off knows whether the save has moved already.
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::error_code ec;
    if (!qilin::rt::write_file_atomically(folder / kRequest, std::string(kAside) + std::to_string(now) + "\n", &ec)) {
        error = ec.message();
        return false;
    }
    error.clear();
    return true;
}

bool apply_wii_fit_import(const fs::path& folder, fs::path& aside, std::string& error) {
    aside.clear();
    error.clear();
    const fs::path request = folder / kRequest;
    std::error_code ec;
    if (!fs::exists(request, ec)) return true;
    const auto done = [&] {
        std::error_code gone;
        fs::remove(request, gone);
        return error.empty();
    };
    std::string name;
    if (!qilin::rt::read_file(request, name)) {
        error = "the request can't be read";
        return done();
    }
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
    // (A name of ours and nothing else: no path out of the folder.)
    if (!name.starts_with(kAside) || name.size() == kAside.size() || name.find_first_not_of("0123456789", kAside.size()) != std::string::npos) {
        error = "the request can't be read";
        return done();
    }
    const fs::path to = folder / name;
    // Moved by a start that ended before it could forget the request: what is there now is the new save.
    if (fs::exists(to, ec)) return done();
    if (ec) {
        error = ec.message();
        return done();
    }
    if (wii_fit_save(folder).empty()) {
        error = "Wii Fit's save wasn't found";
        return done();
    }
    // The whole folder in one rename: at no moment is half a save there.
    if (const fs::path data = plus_data(folder); fs::exists(data, ec)) {
        qilin::rt::rename_file(data, to, ec);
        if (ec) {
            error = ec.message();
            return done();
        }
        qilin::rt::sync_folder(folder);
        aside = to;
    }
    return done();
}
}  // namespace fit
