// The SDK functions only the Wii Fit games' builds have (or have where the
// family's matching finds no name for them), replaced by their addresses
// (sdk_fit.cpp).
#pragma once

#include <span>

#include "qilin/rt/system.hpp"

namespace fit {

// The current game's (game.hpp).
std::span<const qilin::rt::Provided> sdk_fit_replacements();

}  // namespace fit
