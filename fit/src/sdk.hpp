// Where the running game's SDK functions and variables sit.
//
// The two games link the Revolution SDK's libraries at different addresses
// (Wii Fit 2007's builds, Wii Fit Plus 2009's), so the replacements are
// written once, by the SDK's names, and each game's addresses come from
// sdk_symbols.inc, one column per game (tools/analysis/sdk_symbols.py writes
// it). The game is game()'s. A lifted program takes them from its lift's record
// instead (qilin/rt/lifted_build.hpp): found by their shape in the build lifted,
// the table's own on a supported build, a build's own on any other.
//
// Header-only: every file that replaces SDK functions includes it.
#pragma once

#include <cstdint>
#include <deque>
#include <span>
#include <string_view>
#include <vector>

#include "game.hpp"
#include "qilin/rt/lifted_build.hpp"
#include "qilin/rt/system.hpp"

namespace fit {

namespace sdk_detail {
struct Symbol {
    const char* name;
    uint32_t address[2];  // Wii Fit, Wii Fit Plus
};
inline constexpr Symbol kSymbols[] = {
#include "sdk_symbols.inc"
};
inline constexpr const char* kColumns[] = {"RFNE01", "RFPE01"};
inline uint32_t (*g_lookup)(std::string_view name) = nullptr;
}  // namespace sdk_detail

// Tests: answer every address lookup from `lookup` instead (guest functions at
// made-up addresses).
inline void set_symbol_lookup(uint32_t (*lookup)(std::string_view name)) { sdk_detail::g_lookup = lookup; }

// The address of an SDK function or variable in the game with disc ID `id`;
// 0 if the game has none, or it isn't known yet.
inline uint32_t sdk_address(std::string_view id, std::string_view name) {
    for (unsigned column = 0; column < 2; ++column)
        if (id == sdk_detail::kColumns[column])
            for (const auto& s : sdk_detail::kSymbols)
                if (name == s.name) return s.address[column];
    return 0;
}
// The same in the running game: where the lift found it by its shape (lifted_build.hpp; for a
// supported build, the same as sdk_symbols.inc's), else the table's column for the game.
inline uint32_t sdk_address(std::string_view name) {
    if (sdk_detail::g_lookup) return sdk_detail::g_lookup(name);
    if (const qilin::lifted::Build* b = qilin::lifted::build()) return b->symbol(name);
    return sdk_address(game().id, name);
}
// The same, fatal if there is none: for what the runtime can't do without.
inline uint32_t sdk_required(std::string_view name) {
    const uint32_t a = sdk_address(name);
    if (!a)
        qilin::rt::fatal(nullptr, "%.*s's address in %s isn't known (fit/src/sdk_symbols.inc, or the lift's build_record.cpp)",
                         int(name.size()), name.data(), game().title);
    return a;
}

// A replacement by its SDK name.
struct Hle {
    const char* name;
    qilin::rt::Replacement fn;
};
// The list with the running game's addresses, for rt::provide. A function the
// game doesn't link (or whose address isn't known) is left out. The result
// lives as long as the program.
inline std::span<const qilin::rt::Provided> resolve(std::span<const Hle> list) {
    static std::deque<std::vector<qilin::rt::Provided>> kept;  // one per call: spans into them stay valid
    std::vector<qilin::rt::Provided>& out = kept.emplace_back();
    for (const Hle& h : list)
        if (const uint32_t a = sdk_address(h.name)) out.push_back({a, h.name, h.fn});
    return out;
}

}  // namespace fit
