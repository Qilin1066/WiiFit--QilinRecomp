#include "save_import.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/file.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>
#include <system_error>
#include <utility>

namespace fit {
namespace fs = std::filesystem;
namespace {
constexpr const char* kRequest = "import-wii-fit.txt";
constexpr std::string_view kAside = "save-before-wii-fit-";
constexpr uintmax_t kWiiFitBytes = 0x50000;  // RPHealth.dat, whole
fs::path plus_data(const fs::path& folder) { return folder / "nand" / "title" / "00010000" / "52465045" / "data"; }

// As Plus reads it: a Wii Fit save of the version it knows, and whole. Its last word is two sums of all before it, of
// the 16-bit words and of their complements; Plus takes nothing from a save whose sums are wrong, and begins an empty one.
constexpr size_t kSumsAt = 0x4C198;
bool is_wii_fit_save(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) != kWiiFitBytes || ec) return false;
    std::string bytes;
    if (!qilin::rt::read_file(file, bytes) || bytes.size() != kWiiFitBytes || !bytes.starts_with("RPHE0000")) return false;
    const auto word = [&](size_t at) { return uint32_t{static_cast<uint8_t>(bytes[at])} << 8 | static_cast<uint8_t>(bytes[at + 1]); };
    uint32_t sum = 0, complements = 0;
    for (size_t at = 0; at < kSumsAt; at += 2) sum += word(at), complements += word(at) ^ 0xFFFFu;
    return word(kSumsAt) == (sum & 0xFFFFu) && word(kSumsAt + 2) == (complements & 0xFFFFu);
}
// The name of a save put aside: ours and nothing else, no path out of the folder.
bool aside_name(std::string_view name) {
    return name.starts_with(kAside) && name.size() > kAside.size() && name.size() <= kAside.size() + 18 &&
           name.find_first_not_of("0123456789", kAside.size()) == std::string_view::npos;
}
// Either of the two copies the game keeps: it reads the second when the first is damaged.
bool has_plus_save(const fs::path& data) {
    std::error_code ec;
    return fs::is_regular_file(data / "FitPlus0.dat", ec) || fs::is_regular_file(data / "FitPlus1.dat", ec);
}
// A name for the save there is now, chosen as it is asked for, so that a start that was cut off knows whether the save
// has moved already. (Never one that is taken: the clock may have been set back.)
std::string new_aside(const fs::path& folder) {
    auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::error_code ec;
    while (fs::exists(folder / (std::string(kAside) + std::to_string(now)), ec)) ++now;
    return std::string(kAside) + std::to_string(now);
}
bool write_request(const fs::path& folder, const std::string& text, std::string& error) {
    std::error_code ec;
    const bool written = qilin::rt::write_file_atomically(folder / kRequest, text, &ec);
    error = written ? std::string() : ec.message();
    return written;
}
}  // namespace

fs::path wii_fit_save(const fs::path& folder) {
    if (folder.filename() != "wiifitplus") return {};  // (nand.cpp's read_path looks no further either)
    // Wii Fit keeps its save twice, and Plus reads the second when the first is damaged. (Of each its own copy first, and
    // not the other's if there is one: as the game will read it.)
    for (const char* name : {"RPHealth.dat", "RPWiiFit.dat"}) {
        const fs::path relative = fs::path("title") / "00010000" / "52464e45" / "data" / name;
        const fs::path own = folder / "nand" / relative;
        std::error_code ec;
        const fs::path file = fs::exists(own, ec) || ec ? own : folder.parent_path() / "wiifit" / "nand" / relative;
        if (is_wii_fit_save(file)) return file;
    }
    return {};
}

bool plus_has_save(const fs::path& folder) { return has_plus_save(plus_data(folder)); }

std::vector<SaveAside> saves_aside(const fs::path& folder) {
    std::vector<std::pair<int64_t, SaveAside>> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = qilin::utf8_path(it->path().filename());
        if (!aside_name(name) || !has_plus_save(it->path())) continue;
        const int64_t at = std::strtoll(name.c_str() + kAside.size(), nullptr, 10);
        const auto seconds = static_cast<std::time_t>(at);
        std::tm calendar{};
#if defined(_WIN32)
        const bool converted = localtime_s(&calendar, &seconds) == 0;
#else
        const bool converted = localtime_r(&seconds, &calendar) != nullptr;
#endif
        char when[64]{};
        if (!converted || std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &calendar) == 0) std::snprintf(when, sizeof when, "%s", name.c_str());
        found.push_back({at, {name, when}});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<SaveAside> out;
    for (auto& [at, save] : found) out.push_back(std::move(save));
    return out;
}

bool request_wii_fit_import(const fs::path& folder, std::string& error) {
    if (wii_fit_save(folder).empty()) {
        error = "Wii Fit's save wasn't found";
        return false;
    }
    return write_request(folder, new_aside(folder) + "\n", error);
}

bool request_save_back(const fs::path& folder, const std::string& name, std::string& error) {
    if (!aside_name(name) || !has_plus_save(folder / name)) {
        error = "the save put aside wasn't found";
        return false;
    }
    return write_request(folder, new_aside(folder) + "\n" + name + "\n", error);
}

bool apply_wii_fit_import(const fs::path& folder, fs::path& aside, std::string& error, bool* put_back) {
    aside.clear();
    error.clear();
    if (put_back) *put_back = false;
    const fs::path request = folder / kRequest;
    std::error_code ec;
    if (!fs::exists(request, ec)) return true;
    const auto done = [&] {
        std::error_code gone;
        fs::remove(request, gone);
        return error.empty();
    };
    const auto failed = [&](const std::string& why) {
        error = why;
        return done();
    };
    // One line, the name the save now goes under; for a save put back, a second: which.
    std::string text;
    if (!qilin::rt::read_file(request, text)) return failed("the request can't be read");
    std::erase(text, '\r');
    while (!text.empty() && text.back() == '\n') text.pop_back();
    const size_t line = text.find('\n');
    const std::string name = text.substr(0, line), back = line == std::string::npos ? std::string() : text.substr(line + 1);
    if (!aside_name(name) || (line != std::string::npos && (!aside_name(back) || back == name))) return failed("the request can't be read");
    const fs::path to = folder / name, data = plus_data(folder);
    const bool moved = fs::exists(to, ec);  // by a start that ended before it could forget the request
    if (ec) return failed(ec.message());

    // Whole folders renamed: at no moment is half a save there.
    if (back.empty()) {
        if (moved) return done();  // (what is there now is the new save)
        if (wii_fit_save(folder).empty()) return failed("Wii Fit's save wasn't found");
    } else {
        const fs::path from = folder / back;
        const bool there = fs::exists(from, ec);
        if (ec) return failed(ec.message());
        if (!there && has_plus_save(data)) return done();  // (put back already)
        if (!there || !has_plus_save(from)) return failed("the save put aside wasn't found");
    }
    const bool now = fs::exists(data, ec);
    if (ec) return failed(ec.message());
    if (now) {
        if (moved) return failed("there is a newer save");  // (nothing of ours leaves both)
        qilin::rt::rename_file(data, to, ec);
        if (ec) return failed(ec.message());
        qilin::rt::sync_folder(data.parent_path());
    }
    if (now || moved) aside = to;
    if (!back.empty()) {
        fs::create_directories(data.parent_path(), ec);
        if (!ec) qilin::rt::rename_file(folder / back, data, ec);
        if (ec) {
            const std::string why = ec.message();
            std::error_code undone;
            if (now || moved) qilin::rt::rename_file(to, data, undone);
            aside.clear();
            if (undone) {  // (the request stays: the next start goes on with it, unless the game has made another save by then)
                error = why;
                return false;
            }
            return failed(why);
        }
        qilin::rt::sync_folder(folder);
        if (put_back) *put_back = true;
    }
    return done();
}
}  // namespace fit
