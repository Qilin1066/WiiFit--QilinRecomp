// Wii Fit's save taken into Wii Fit Plus once more. Plus takes it over when it makes its own save, at its
// first start, and never looks again: who started Plus first had to move files by hand (GitHub #2).
#pragma once
#include <filesystem>
#include <string>
#include <vector>
namespace fit {
// Wii Fit's save as Wii Fit Plus, its data in `folder`, would find it: a copy placed in Plus's own flash, else
// that of the Wii Fit beside it. Empty: there is none, or none Plus could read.
std::filesystem::path wii_fit_save(const std::filesystem::path& folder);
// Plus has a save of its own, so it won't look for Wii Fit's by itself.
bool plus_has_save(const std::filesystem::path& folder);
// Asks the next start to put Plus's own save aside (whole, in the data folder), so that Plus begins a new one
// with Wii Fit's. False: `error` says why not; nothing has changed.
bool request_wii_fit_import(const std::filesystem::path& folder, std::string& error);
// Plus's saves put aside, the newest first: the folder's name, and when that was, for the player to read.
struct SaveAside { std::string name, when; };
std::vector<SaveAside> saves_aside(const std::filesystem::path& folder);
// Asks the next start to put one of them back in its place, the save there is by then going aside itself.
bool request_save_back(const std::filesystem::path& folder, const std::string& name, std::string& error);
// Before the flash is opened. True: nothing was asked, or it is done (`aside`: where the save went; `put_back`: one put
// aside before has its place). False: Plus's save is as it was, and the request is gone. A start ended in between is
// carried on by the next.
bool apply_wii_fit_import(const std::filesystem::path& folder, std::filesystem::path& aside, std::string& error, bool* put_back = nullptr);
}  // namespace fit
