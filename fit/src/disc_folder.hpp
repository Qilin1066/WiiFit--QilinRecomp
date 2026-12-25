// The extracted disc's folder the player names (main.cpp's argument), as the
// game needs it: the folder holding sys/main.dol, sys/boot.bin, sys/fst.bin
// and files/. The launcher takes the folder Dolphin's Extract Entire Disc made
// or the DATA partition folder inside it (README.md); started by hand, the game
// takes the same, and its sys folder too, and says what is wrong with anything
// else, in words that say what to do, rather than stopping at the first file
// it can't open (a disc image given as the folder said "cannot open
// .../sys/main.dol").
//
// Then the disc's header (sys/boot.bin): which disc it is, said in words that tell the player
// what to do (the other Wii Fit's disc, another region's release, another revision), before
// main.dol's SHA-256 (boot.cpp), which can only say "not the supported build".
//
// Header-only: no runtime, so fit/tests/disc_folder_test.cpp checks it alone.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <span>
#include <string>
#include <system_error>

#include "game.hpp"
#include "qilin/disc_assets.hpp"
#include "qilin/path.hpp"

namespace fit {

struct DiscFolder {
    std::filesystem::path folder;  // the disc's root (sys/, files/), when found
    std::string note;              // for the log: when that isn't the folder given
    std::string problem;           // what is wrong, and what to do: empty when found
};

namespace disc_folder_detail {
inline bool is_file(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}
inline bool is_folder(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_directory(p, ec);
}
// What the folder lacks of an extracted disc: empty if nothing.
inline std::string missing(const std::filesystem::path& root) {
    std::string out;
    for (const char* f : {"sys/main.dol", "sys/boot.bin", "sys/fst.bin"})
        if (!is_file(root / qilin::native_path(f))) out += std::string(out.empty() ? "" : ", ") + f;
    if (!is_folder(qilin::disc_assets(root))) out += std::string(out.empty() ? "" : ", ") + "files/";
    return out;
}
inline std::string lower(std::string s) {
    for (char& c : s) c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    return s;
}
constexpr const char* kHowToExtract =
    "Choose the disc image in the launcher (it unpacks .rvz and .wia images itself, and the others with Dolphin's disc tool), "
    "or extract it in Dolphin: right-click the game, "
    "Properties, the Filesystem tab, right-click the disc, Extract Entire Disc. Then give the folder that holds sys and "
    "files (or the DATA folder inside it).";
}  // namespace disc_folder_detail

inline DiscFolder find_disc_folder(std::filesystem::path given) {
    using namespace disc_folder_detail;
    const std::string shown = qilin::utf8_path(given);
    if (!given.has_filename() && given.has_relative_path()) given = given.parent_path();  // ("disc/sys/": its sys)
    std::error_code ec;
    const auto status = std::filesystem::status(given, ec);
    if (status.type() == std::filesystem::file_type::not_found)
        return {{}, {}, shown + " doesn't exist: give the folder you extracted the disc to. " + kHowToExtract};
    if (status.type() == std::filesystem::file_type::regular) {
        const std::string ext = lower(qilin::utf8_path(given.extension()));
        static constexpr std::array<const char*, 10> kImages = {".iso", ".gcm", ".wbfs", ".rvz", ".wia", ".gcz", ".ciso", ".cso", ".nkit", ".wad"};
        for (const char* image : kImages)
            if (ext == image) return {{}, {}, shown + " is a disc image: the game runs from the disc's files, extracted. " + kHowToExtract};
        // sys/main.dol itself: its disc is two folders up.
        if (lower(qilin::utf8_path(given.filename())) == "main.dol" && lower(qilin::utf8_path(given.parent_path().filename())) == "sys") {
            const std::filesystem::path root = given.parent_path().parent_path();
            if (missing(root).empty()) return {root, "disc: " + qilin::utf8_path(root) + " (the disc that " + shown + " is in)", {}};
        }
        return {{}, {}, shown + " is a file: give the folder you extracted the disc to. " + kHowToExtract};
    }
    if (!is_folder(given)) return {{}, {}, shown + " can't be read" + (ec ? " (" + ec.message() + ")" : std::string()) + ". " + kHowToExtract};
    const std::string lacks = missing(given);
    if (lacks.empty()) return {given, {}, {}};
    // The DATA partition's folder inside what Dolphin (or wit) extracted from the whole disc, or
    // the disc's own sys folder.
    for (const std::filesystem::path& root : {given / "DATA", given / "data", given.parent_path()}) {
        if (root == given.parent_path() && lower(qilin::utf8_path(given.filename())) != "sys") continue;
        if (is_folder(root) && missing(root).empty())
            return {root, "disc: " + qilin::utf8_path(root) + " (inside or around " + shown + ", the folder given)", {}};
    }
    return {{}, {}, shown + " isn't an extracted disc: it has no " + lacks + ". " + kHowToExtract};
}

// What is wrong with `header` (sys/boot.bin, shown as `shown`) for game `g`: empty if it is g's
// disc, its ID and revision. `all_games` are the port's games, to name the one a disc is.
inline std::string disc_header_problem(const std::string& shown, std::span<const uint8_t> header, const Game& g,
                                       std::span<const Game* const> all_games, bool require_revision = true) {
    if (header.size() < 0x20) return shown + " is too short to be a disc's header: extract the disc again";
    std::string id(reinterpret_cast<const char*>(header.data()), 6);
    for (char& ch : id)
        if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7E) ch = '?';
    const unsigned revision = header[7], wanted = g.revision;
    const std::string want = std::string(g.title) + " (" + g.region + ", " + g.id + ", revision " + std::to_string(wanted) + ")";
    if (id != g.id) {
        for (const Game* other : all_games)
            if (other != &g && id == other->id)
                return shown + " is " + other->title + "'s disc (" + other->id + "), not " + g.title + "'s: play it with " + other->exe +
                       "; " + g.exe + " plays " + want;
        if (id.compare(0, 3, g.id, 3) == 0)
            return shown + " is " + g.title + " from another region (disc " + id + "): this port plays " + want;
        return shown + " isn't " + g.title + "'s disc: its header says " + id + "; this port plays " + want;
    }
    if (require_revision && revision != wanted)
        return shown + " is " + g.title + " revision " + std::to_string(revision) + ": this port plays " + want +
               ". Dolphin shows a disc's revision on the Info tab of its Properties";
    return {};
}
inline std::string disc_header_problem(const std::string& shown, std::span<const uint8_t> header, const Game& g,
                                       std::initializer_list<const Game*> all_games) {
    return disc_header_problem(shown, header, g, std::span<const Game* const>(all_games.begin(), all_games.size()));
}

}  // namespace fit
