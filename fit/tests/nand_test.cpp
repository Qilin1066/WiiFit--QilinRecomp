// Real NAND replacements over synthetic guest memory and a temporary save tree.
#include "boot.hpp"
#include "os.hpp"
#include "save_history.hpp"
#include "mii_db.hpp"
#include "sdk.hpp"
#include "priority.hpp"
#include "threads.hpp"
#include "held_save_cases.hpp"
#include "../../recomp/tests/deep_folder.hpp"
#include <thread>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include <chrono>
#if !defined(_WIN32)
#include <sys/resource.h>
#include <csignal>
#endif

namespace rt = qilin::rt;
namespace fs = std::filesystem;
namespace {
// (A name joined to it with Windows' own separators: a \\?\C:\... folder takes no '/'.)
struct DataFolder : fs::path {
    using fs::path::path;
    using fs::path::operator=;
    friend fs::path operator/(const DataFolder& folder, const fs::path& name) { return (static_cast<const fs::path&>(folder) / name).make_preferred(); }
};
DataFolder folder;
std::vector<std::function<void(rt::Cpu&)>> pending;
unsigned callbacks = 0;
uint32_t last_callback_result = 0;
uint64_t waited = 0;  // the ticks io_wait was asked for
}
namespace qilin::host {
fs::path user_folder() { return folder; }
}
namespace fit {
void post_interrupt(std::function<void(rt::Cpu&)> fn) { pending.push_back(std::move(fn)); }
void guest_callback(rt::Cpu&, uint32_t, uint32_t result, uint32_t) { ++callbacks; last_callback_result = result; }
void io_wait(rt::Cpu&, uint64_t ticks) { waited += ticks; }
bool sleeping_allowed = false;  // whether the running thread may sleep (can_wait)
bool can_wait() { return sleeping_allowed; }
void wake_idle() {}
void wake_all(rt::Cpu&, uint32_t) {}
bool set_this_thread_priority(Priority) { return true; }
bool replay() { return false; }
// The guest's clock, moved by the test, and the NAND's timer source (its replies still due).
uint64_t now_ticks = 0;
std::function<void()> nand_poll;
std::function<uint64_t()> nand_deadline;
void wait_on(rt::Cpu& c, uint32_t) {  // the thread asleep: the save thread's interrupt, when it comes
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    nand_poll();
    auto due = std::move(pending);
    pending.clear();
    for (auto& fn : due) fn(c);
}
uint64_t time_base() { return now_ticks; }
void note_deadline(uint64_t) {}
void add_timer_source(std::function<void()> poll, std::function<uint64_t()> deadline, bool) {
    nand_poll = std::move(poll);
    nand_deadline = std::move(deadline);
}
}
// "sleep": NANDClose and a first NANDWrite sleep their thread while the save thread works, as in the
// game (else, and with FIT_SAVE_THREAD=0, they do it at once, as from an interrupt's work).
int main(int argc, char** argv) {
    fit::sleeping_allowed = argc > 1 && std::strcmp(argv[1], "sleep") == 0;
    // A data folder named outside the system's code page (Japanese, accents),
    // as a player's own %LOCALAPPDATA% can be: every save goes through it.
    folder = fs::temp_directory_path() / u8"wiiplay-nand-セーブ-Ærøskøbing-";
    folder += std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(std::random_device{}());
    // Or one very deep in others, named as the launcher names such a folder on Windows (\\?\C:\...).
    std::optional<deep::Folder> far_down;
    if (argc > 1 && std::strcmp(argv[1], "deep") == 0) folder = far_down.emplace("nand-test").path / u8"セーブ";
    const bool plus = fit::game().family == fit::Family::wii_fit_plus;
    const fs::path fixture = folder;
    if (plus) folder = fixture / "wiifitplus";
    // The shared Mii database in the test's own folder (<FIT_SAVE_DIR>/miis), not beside it.
#if defined(_WIN32)
    _wputenv_s(L"FIT_SAVE_DIR", folder.c_str());
#else
    setenv("FIT_SAVE_DIR", folder.c_str(), 1);
#endif
    rt::init({{}, {}});
    // The tests' game is Wii Fit (RFNE01, home 52464e45); every NAND function at a
    // made-up address (the test calls them by name), whether or not it links it.
    fit::set_symbol_lookup([](std::string_view) { return 0x80000004u; });
    auto cpu = rt::new_cpu();
    constexpr uint32_t path = 0x80100000, info = path + 0x100, buffer = path + 0x200, result = path + 0x300, block = path + 0x400;
    int failures = 0;
    // The interrupts, until the save thread has done what it was given and every reply due is told.
    const auto drain = [&] {
        for (int wait = 0; wait < 5000; ++wait) {
            fit::nand_poll();
            const auto due = std::move(pending);
            pending.clear();
            for (auto& fn : due) fn(cpu);
            if (pending.empty() && fit::nand_deadline() == UINT64_MAX) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    const auto check = [&](bool ok, const char* what) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
        if (!ok) ++failures;
    };
    const auto call = [&](const char* name, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0,
                          uint32_t e = 0, uint32_t f = 0, uint32_t g = 0) {
        cpu.r[3] = a; cpu.r[4] = b; cpu.r[5] = c; cpu.r[6] = d; cpu.r[7] = e; cpu.r[8] = f; cpu.r[9] = g;
        for (const auto& replacement : fit::nand_replacements())
            if (std::strcmp(name, replacement.name) == 0) { replacement.fn(cpu); return int32_t(cpu.r[3]); }
        std::fprintf(stderr, "unknown test replacement: %s\n", name);
        ++failures;
        return int32_t(-999);
    };
    // A file and a folder a run closed part way left in /tmp: emptied at the start, as the console's
    // /tmp is (a leftover banner.bin made the game's next NANDCreate there EXISTS).
    fs::create_directories(folder / "nand/tmp/left-folder");
    { std::ofstream(folder / "nand/tmp/banner.bin", std::ios::binary) << "left"; }
    check(call("NANDInit") == 0, "NAND starts in temporary tree");
    check(fs::is_directory(folder / "nand/tmp") && fs::is_empty(folder / "nand/tmp"), "and /tmp is emptied at the start");
    if (plus) {
        const auto wii_fit = fixture / "wiifit/nand/title/00010000/52464e45/data";
        fs::create_directories(wii_fit);
        const auto source = wii_fit / "RPHealth.dat";
        std::ofstream(source, std::ios::binary) << "fit";
        constexpr const char* file = "/title/00010004/52464e45/data/RPHealth.dat";
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), file);
        check(call("NANDGetType", path, result) == 0 && *rt::guest_ptr(result) == 1, "Plus sees the Wii Fit channel save");
        check(call("NANDGetStatus", path, result) == 0, "Plus can inspect the Wii Fit save");
        check(call("NANDOpen", path, info, 1) == 0 && call("NANDRead", info, buffer, 3) == 3 &&
                  std::memcmp(rt::guest_ptr(buffer), "fit", 3) == 0 && call("NANDClose", info) == 0,
              "Plus reads the original Wii Fit data");
        check(call("NANDOpen", path, info, 3) == -12 && call("NANDDelete", path) == -12 && fs::exists(source),
              "Plus cannot modify the other game's save");
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/title/00010004/52464e45/data");
        check(call("NANDChangeDir", path) == 0, "Plus can find the Wii Fit save directory");
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "RPHealth.dat");
        check(call("NANDOpen", path, info, 1) == 0 && call("NANDClose", info) == 0,
              "Plus can read the Wii Fit file using a relative path");
        const auto bytes = [](const fs::path& p) {
            std::ifstream in(p, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        // Another language's Wii Fit Plus looks under its own letter: the one Wii Fit there is answers.
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/title/00010004/52464e50/data/RPHealth.dat");
        check(call("NANDGetType", path, result) == 0, "the European channel's path finds it too");
        // Moved away, or written over with a safe write: refused, as it isn't Plus's.
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), file);
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(block)), "/tmp");
        check(call("NANDMove", path, block) != 0 && bytes(source) == "fit", "Plus cannot move it away");
        // A file of that name in Plus's own folder comes first, and writing it leaves Wii Fit's as it is.
        const auto own = folder / "nand/title/00010004/52464e45/data";
        fs::create_directories(own);
        { std::ofstream(own / "RPHealth.dat", std::ios::binary) << "own"; }
        check(call("NANDOpen", path, info, 1) == 0 && call("NANDRead", info, buffer, 3) == 3 &&
                  std::memcmp(rt::guest_ptr(buffer), "own", 3) == 0 && call("NANDClose", info) == 0,
              "Plus's own copy is read before the other game's");
        std::memcpy(rt::guest_ptr(buffer), "new", 3);
        check(call("NANDOpen", path, info, 2) == 0 && call("NANDWrite", info, buffer, 3) == 3 && call("NANDClose", info) == 0,
              "and may be written");
        drain();
        check(bytes(own / "RPHealth.dat") == "new" && bytes(source) == "fit", "which leaves Wii Fit's save as it was");
        std::error_code gone;
        fs::remove_all(fixture, gone);
        return failures != 0;
    }
    // Whether a save would fit: by the disk's free space. One block fits; 0xFFFFFFFF blocks (64 TiB)
    // doesn't, and is said so (NAND_CHECK_SYS_INSSPACE) rather than "fits" (as it was, whatever the disk).
    rt::poke32(result, 0xEEEEEEEEu);
    check(call("NANDCheck", 1, 1, result) == 0 && rt::peek32(result) == 0, "a save the disk can hold fits");
    check(call("NANDCheck", 0xFFFFFFFFu, 1, result) == 0 && rt::peek32(result) == 5, "one the disk can't hold fits neither the home nor the system");
    rt::poke32(result, 0xEEEEEEEEu);
    check(call("NANDCheckAsync", 0xFFFFFFFFu, 1, result, 123, block) == 0 && rt::peek32(result) == 5, "nor asked asynchronously");
    pending.clear();
    rt::poke32(buffer, 0x12345678u);
    check(call("ESP_SeekContentFile", 1, 0, 0) == -1017 && call("ESP_ReadContentFile", 1, buffer, 32) == -1017 &&
              rt::peek32(buffer) == 0x12345678u, "ESP content calls report the missing IOS service and leave the buffer alone");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "save.dat");
    check(call("NANDCreate", path) == 0 && call("NANDCreate", path) == -6, "create and duplicate");
#if defined(_WIN32)
    {
        constexpr uint32_t held_path = 0x80140000, held_info = held_path + 0x100, held_dir = held_path + 0x180, held_buffer = held_path + 0x200;
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(held_path)), "held.bin");
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(held_dir)), "/tmp");
        held_cases::Game game;
        game.create = [&] { return call("NANDCreate", held_path); };
        game.type = [&] { return call("NANDGetType", held_path, held_buffer); };
        game.remove = [&] { return call("NANDDelete", held_path); };
        game.move = [&] { return call("NANDMove", held_path, held_dir); };
        game.close = [&] { return call("NANDClose", held_info); };
        game.open = [&](uint32_t mode) { return call("NANDOpen", held_path, held_info, mode); };
        game.safe_open = [&] {
            const int32_t started = call("NANDPrivateSafeOpenAsync", held_path, held_info, 3, held_buffer, 32, 123, block);
            if (started != 0) return started;
            drain();
            return static_cast<int32_t>(last_callback_result);
        };
        game.read = [&](uint32_t size) {
            const int32_t got = call("NANDRead", held_info, held_buffer, size);
            return got > 0 ? std::string(reinterpret_cast<const char*>(rt::guest_ptr(held_buffer)), static_cast<size_t>(got)) : std::string();
        };
        game.write = [&](const std::string& bytes) {
            std::memcpy(rt::guest_ptr(held_buffer), bytes.data(), bytes.size());
            return call("NANDWrite", held_info, held_buffer, static_cast<uint32_t>(bytes.size()));
        };
        held_cases::run(game, folder / "nand", check);
        callbacks = 0;
    }
#endif
    // One home for every region's disc (nand.cpp's one_home): Wii Fit's European (RFNP) and Japanese
    // (RFNJ) title folders are the USA one's on the host; another game's aren't.
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "/title/00010000/52464e50/data/europe.dat");
    check(call("NANDCreate", buffer) == 0 && fs::exists(folder / "nand/title/00010000/52464e45/data/europe.dat") &&
              !fs::exists(folder / "nand/title/00010000/52464e50") && call("NANDDelete", buffer) == 0,
          "a European disc's save is kept in the USA disc's folder");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "/title/00010000/52464e4a/data");
    check(call("NANDChangeDir", buffer) == 0, "so is a Japanese disc's");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "/title/00010000/52535045/data");
    check(call("NANDChangeDir", buffer) == -12, "another game's folder is its own");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "/title/00010000/52464e45/data");
    check(call("NANDChangeDir", buffer) == 0 && call("NANDCreate", path) == -6, "and back home");
    check(call("NANDOpen", path, info, 0) == -8 && call("NANDOpen", path, info, 4) == -8, "invalid open modes rejected");
    // A name a host would read as a separator or a drive never reaches the host's folders.
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "..\\..\\outside.dat");
    check(call("NANDCreate", buffer) == -8 && call("NANDOpen", buffer, info, 1) == -8 && call("NANDDelete", buffer) == -8,
          "a path with a backslash is invalid");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "C:outside.dat");
    check(call("NANDCreate", buffer) == -8 && call("NANDGetType", buffer, result) == -8 && call("NANDChangeDir", buffer) == -8,
          "a path with a colon is invalid");
    check(call("NANDOpen", path, info, 3) == 0, "read-write open");
    rt::poke32(result, 0xEEEEEEEE);
    check(call("NANDGetLength", info, result) == 0 && rt::peek32(result) == 0, "the open descriptor is usable");
    check(call("NANDRead", info, 0, 0) == 0 && call("NANDWrite", info, 0, 0) == 0,
          "zero-byte transfers do not touch a guest buffer");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "/");
    check(call("NANDDelete", buffer) == -8 && fs::is_directory(folder / "nand"), "NAND deletion protects the root directory");
    std::memcpy(rt::guest_ptr(buffer), "old-save", 8);
    waited = 0;
    check(call("NANDWrite", info, buffer, 8) == 8, "write original save");
    // The writing thread waits as the console's flash takes (a millisecond and more), so the game's
    // other threads run meanwhile; nothing written, no wait.
    check(waited >= fit::kTimerHz / 1000 && waited < fit::kTimerHz / 100, "a write waits a millisecond or so");
    {
        const uint64_t small = waited;
        waited = 0;
        check(call("NANDWrite", info, 0, 0) == 0 && waited == 0, "an empty write doesn't wait");
        // An 80 KB save in a file of its own: tens of milliseconds.
        constexpr uint32_t big_path = 0x80300000, big_info = big_path + 0x100, big_data = 0x80400000;
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(big_path)), "big.dat");
        std::memset(rt::guest_ptr(big_data), 0x5A, 0x14000);
        check(call("NANDCreate", big_path) == 0 && call("NANDOpen", big_path, big_info, 2) == 0 &&
                  call("NANDWrite", big_info, big_data, 0x14000) == 0x14000 && waited > small * 10 &&
                  waited < fit::kTimerHz / 10,
              "an 80 KB save waits tens of milliseconds");
        check(call("NANDClose", big_info) == 0 && call("NANDDelete", big_path) == 0, "and its file goes");
    }
    check(call("NANDSeek", info, 3, 0) == 3 && call("NANDGetLength", info, result) == 0 && rt::peek32(result) == 8,
          "length query reads correct length");
    check(call("NANDSeek", info, 0, 1) == 3, "length query preserves position");
    check(call("NANDSeek", info, 0, 7) == -8, "invalid seek origin rejected");
    // Outside the file: refused, as the console's file system does, and the position kept.
    check(call("NANDSeek", info, 9, 0) == -8 && call("NANDSeek", info, 1, 2) == -8 && call("NANDSeek", info, uint32_t(-4), 1) == -8,
          "a seek past the end or before the start is refused");
    check(call("NANDSeek", info, 0, 1) == 3, "and the position stays");
    check(call("NANDSeek", info, 0, 2) == 8 && call("NANDSeek", info, uint32_t(-2), 1) == 6, "the end itself, and back from there");
    check(call("NANDSeek", info, 3, 0) == 3, "back to where it was");
    // A read, then a write with no seek between: the write goes where the read stopped.
    check(call("NANDSeek", info, 0, 0) == 0 && call("NANDRead", info, buffer + 16, 3) == 3, "read the first three bytes");
    std::memcpy(rt::guest_ptr(buffer + 16), "X", 1);
    const auto now_reads = [&](const char* want) {
        return call("NANDSeek", info, 0, 0) == 0 && call("NANDRead", info, buffer + 32, 8) == 8 &&
               std::memcmp(rt::guest_ptr(buffer + 32), want, 8) == 0;
    };
    check(call("NANDWrite", info, buffer + 16, 1) == 1 && now_reads("oldXsave"), "a write after a read lands where the read ended");
    std::memcpy(rt::guest_ptr(buffer + 16), "-", 1);
    check(call("NANDSeek", info, 3, 0) == 3 && call("NANDWrite", info, buffer + 16, 1) == 1 && now_reads("old-save"), "and put back");
    // Buffers in the uncached mirror (valid on the console, which DMAs by the physical address) are
    // read into and answered through their cached view; a null one is refused, not written through.
    {
        const uint32_t uncached = 0xC0000000u | (buffer & 0x1FFFFFFFu);
        std::memset(rt::guest_ptr(buffer + 48), 0, 8);
        check(call("NANDSeek", info, 0, 0) == 0 && call("NANDRead", info, uncached + 48, 8) == 8 &&
                  std::memcmp(rt::guest_ptr(buffer + 48), "old-save", 8) == 0,
              "a read into an uncached buffer lands in the same memory");
        check(call("NANDGetLength", info, 0xC0000000u | (result & 0x1FFFFFFFu)) == 0 && rt::peek32(result) == 8,
              "a length answered into an uncached word");
        check(call("NANDRead", info, 0, 8) == -8 && call("NANDGetLength", info, 0) == -8, "null buffers are refused as invalid");
    }
    check(call("NANDClose", info) == 0 && rt::peek32(info) == 0xFFFFFFFFu, "close invalidates descriptor");
    check(call("NANDClose", info) == -8 && call("NANDRead", info, buffer, 1) == -8 &&
              call("NANDSeek", info, 0, 0) == -8 && call("NANDGetLength", info, result) == -8,
          "operations on a closed descriptor report INVALID");
    const size_t backups = fit::save_backups(folder).size();
    check(call("NANDOpen", path, info, 1) == 0, "read-only open");
    check(call("NANDWrite", info, buffer, 8) == -1, "a write of a file opened for reading is refused (ACCESS)");
    check(fit::save_backups(folder).size() == backups, "and takes no history copy");
    check(call("NANDClose", info) == 0, "the refused write leaves the close OK");
    check(call("NANDOpen", path, info, 2) == 0 && call("NANDRead", info, buffer + 16, 3) == -1 && call("NANDClose", info) == 0,
          "a read of a file opened for writing is refused (ACCESS)");
    const auto saved = folder / "nand/title/00010000/52464e45/data/save.dat";
    const auto content = [&] { std::ifstream file(saved, std::ios::binary); return std::string(std::istreambuf_iterator<char>(file), {}); };
    check(content() == "old-save", "failed write leaves save intact");
    check(call("NANDPrivateSafeOpenAsync", path, info, 3, buffer, 32, 123, block) == 0 && callbacks == 0 && pending.size() == 1,
          "safe open queues rather than invokes callback");
    drain();
    std::memcpy(rt::guest_ptr(buffer), "new-save", 8);
    check(call("NANDWrite", info, buffer, 8) == 8 && content() == "old-save", "safe write keeps old save until close");
    check(call("NANDSafeCloseAsync", info, 123, block) == 0, "safe close is taken");
    drain();  // (the save thread does it)
    check(content() == "new-save" && last_callback_result == 0, "safe close commits complete replacement");
    check(fs::is_empty(folder / "nand/tmp"), "successful safe save leaves no temporary copies");
    check(fit::take_save_warning().empty(), "a save that is written leaves nothing to tell the player");
    check(call("NANDOpen", path, info, 1) == 0 && call("NANDRead", info, buffer, 32) == 8 &&
          std::memcmp(rt::guest_ptr(buffer), "new-save", 8) == 0, "short read at EOF returns bytes, not an error");
    call("NANDClose", info);
    {
        // An asynchronous write is told when the flash would have written it, and a close asked for
        // after it is told after it, as IOS answers in order.
        drain();
        check(call("NANDOpen", path, info, 3) == 0, "open for an asynchronous write");
        std::memcpy(rt::guest_ptr(buffer), "new-save", 8);
        check(call("NANDWriteAsync", info, buffer, 8, 0x80001234u, block) == 0 && pending.empty(), "an asynchronous write waits for the flash");
        check(call("NANDCloseAsync", info, 0x80001234u, block) == 0 && pending.empty(), "and a close after it waits behind it");
        const unsigned before = callbacks;
        fit::nand_poll();  // (the save thread's own interrupt may be there: it wakes threads, and tells nothing)
        const auto early = std::move(pending);
        pending.clear();
        for (auto& fn : early) fn(cpu);
        check(callbacks == before, "neither is told before the write's time");
        fit::now_ticks += fit::kTimerHz;  // a second on
        drain();
        check(callbacks == before + 2 && last_callback_result == 0, "both told once it's passed, the close's OK last");
        constexpr uint32_t outside = 0x30000000u;  // no memory there
        check(call("NANDGetHomeDir", outside) == -8 && call("NANDGetType", path, outside) == -8,
              "answers into a buffer outside memory are refused");
        check(call("NANDPrivateGetStatus", path, result) == 0, "the private status call is answered");
    }
#if !defined(_WIN32)
    // Simulate a full/limited filesystem after a safe copy has been opened.
    // A later successful close must not commit a partially written copy.
    check(call("NANDPrivateSafeOpenAsync", path, info, 3, buffer, 32, 123, block) == 0, "safe open before injected write error");
    struct rlimit previous{};
    if (getrlimit(RLIMIT_FSIZE, &previous) == 0) {
        auto limited = previous; limited.rlim_cur = 8;
        const auto signal_before = std::signal(SIGXFSZ, SIG_IGN);
        if (setrlimit(RLIMIT_FSIZE, &limited) == 0) {
            std::memset(rt::guest_ptr(buffer), 'x', 16);
            const auto result_write = call("NANDWrite", info, buffer, 16);
            setrlimit(RLIMIT_FSIZE, &previous);
            check(result_write == -1, "failed flush reports write failure");
            check(call("NANDSafeCloseAsync", info, 123, block) == 0, "async close queues failed result");
            check(content() == "new-save", "failed safe write never replaces last complete save");
            drain();
            check(int32_t(last_callback_result) == -1, "failed safe close reaches its callback");
            {
                const std::string said = fit::take_save_warning();
                check(said.find("save.dat") != std::string::npos && said.find("disk space") != std::string::npos,
                      "a failed write is told to the player, naming the save and what to do");
                check(fit::take_save_warning().empty(), "and told once");
            }
        } else { call("NANDClose", info); }
        std::signal(SIGXFSZ, signal_before);
    } else { call("NANDClose", info); }
#endif
    // A history-storage failure must preserve the last complete save too.
    check(call("NANDPrivateSafeOpenAsync", path, info, 3, buffer, 32, 123, block) == 0, "safe open before blocked backup");
    std::memcpy(rt::guest_ptr(buffer), "bad-save", 8);
    check(call("NANDWrite", info, buffer, 8) == 8, "replacement staged before history failure");
    fs::rename(folder / "save-backups", folder / "saved-history");
    { std::ofstream obstruction(folder / "save-backups"); obstruction << "blocked"; }
    call("NANDSafeCloseAsync", info, 123, block);
    drain();
    check(int32_t(last_callback_result) == -1 && content() == "new-save", "backup failure aborts save replacement");
    check(fit::take_save_warning().find("save.dat") != std::string::npos, "a save that can't be swapped in is told to the player");
    fs::remove(folder / "save-backups"); fs::rename(folder / "saved-history", folder / "save-backups");
    // Descriptor limit, followed by reuse of a released slot.
    for (uint32_t i = 0; i < 15; ++i) check(call("NANDOpen", path, info + i * 4, 1) == 0, "open within descriptor limit");
    check(call("NANDOpen", path, info + 60, 1) == -10, "sixteenth open reports descriptor limit");
    for (uint32_t i = 0; i < 15; ++i) call("NANDClose", info + i * 4);
    check(call("NANDOpen", path, info, 1) == 0, "released descriptor is reusable");
    call("NANDClose", info);
    {
        // A NANDFileInfo opened again while still open: the SDK writes the new descriptor over the old
        // one, which stays open out of reach. A safe write left so is never swapped in, and its copy goes.
        check(call("NANDPrivateSafeOpenAsync", path, info, 3, buffer, 32, 123, block) == 0, "a safe open");
        drain();
        const uint32_t safe_fd = rt::peek32(info);
        std::memcpy(rt::guest_ptr(buffer), "lost-sav", 8);
        check(call("NANDWrite", info, buffer, 8) == 8, "written to");
        check(call("NANDOpen", path, info, 3) == 0 && rt::peek32(info) != safe_fd, "the same file info opened again: a new descriptor");
        drain();  // (the save thread lets the old one go)
        check(content() == "new-save" && fs::is_empty(folder / "nand/tmp"), "the safe write left open is never swapped in");
        check(call("NANDRead", info, buffer, 8) == 8 && std::memcmp(rt::guest_ptr(buffer), "new-save", 8) == 0 &&
                  call("NANDClose", info) == 0, "the new descriptor reads and closes");
        // A plain open left so doesn't hold the save open: a safe save onto it still swaps in (Windows
        // refuses a rename onto an open file).
        check(call("NANDOpen", path, info, 1) == 0, "a plain open");
        const uint32_t plain_fd = rt::peek32(info);
        // An open that fails writes nothing to the info: the descriptor it holds stays its own.
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "missing.dat");
        check(call("NANDOpen", buffer, info, 1) == -12 && rt::peek32(info) == plain_fd &&
                  call("NANDGetLength", info, result) == 0 && rt::peek32(result) == 8,
              "a failed open again leaves the info's descriptor open and usable");
        check(call("NANDOpen", path, info, 1) == 0 && rt::peek32(info) != plain_fd && call("NANDClose", info) == 0,
              "a plain open opened again");
        check(call("NANDPrivateSafeOpenAsync", path, info, 3, buffer, 32, 123, block) == 0, "a safe open after it");
        drain();
        std::memcpy(rt::guest_ptr(buffer), "re-saved", 8);
        check(call("NANDWrite", info, buffer, 8) == 8 && call("NANDSafeCloseAsync", info, 123, block) == 0, "written");
        drain();
        check(last_callback_result == 0 && content() == "re-saved", "and swapped in");
        // The two left open keep their places among the 15.
        for (uint32_t i = 0; i < 13; ++i) check(call("NANDOpen", path, info + i * 4, 1) == 0, "open beside those left open");
        check(call("NANDOpen", path, info + 52, 1) == -10, "the fourteenth reports the descriptor limit");
        for (uint32_t i = 0; i < 13; ++i) call("NANDClose", info + i * 4);
    }
    {
        // A save deleted goes to the save history first (a game that deletes it and makes it again).
        const size_t before = fit::save_backups(folder).size();
        check(call("NANDDelete", path) == 0 && !fs::exists(saved), "a save deleted");
        bool kept = false;
        for (const auto& backup : fit::save_backups(folder)) kept |= [&] {
            std::ifstream in(backup.file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {}) == "re-saved";
        }();
        check(fit::save_backups(folder).size() == before + 1 && kept, "is in the save history");
    }

    // Directories, as the save code and the Mii library make them.
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/shared2/test2");
    check(call("NANDPrivateCreateDir", path, 0x3F, 0) == 0 && call("NANDPrivateCreateDir", path, 0x3F, 0) == -6,
          "directory made once, then it exists");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/shared2/none/deeper");
    check(call("NANDPrivateCreateDir", path, 0x3F, 0) == -12, "directory needs its parent");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/shared2/test2/x");
    const unsigned before = callbacks;
    check(call("NANDPrivateCreateDirAsync", path, 0x3F, 0, 0x80001234u, block) == 0 && pending.size() == 1, "async directory queued");
    drain();
    check(callbacks == before + 1 && last_callback_result == 0 && fs::is_directory(folder / "nand/shared2/test2/x"),
          "async directory made, callback with OK");
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/title/00010000/52464e45/data");
    check(call("NANDGetHomeDir", buffer) == 0 && std::strcmp(reinterpret_cast<const char*>(rt::guest_ptr(buffer)),
                                                              reinterpret_cast<const char*>(rt::guest_ptr(path))) == 0,
          "home directory from the game's ID");

    // A save banner: its mark, flags and two lines; an empty line is a space.
    constexpr uint32_t banner = 0x80200000u, title = banner + 0x10000, empty = title + 0x100;
    std::memset(rt::guest_ptr(banner), 0xAA, 0xF0A0);
    for (uint32_t i = 0; i < 3; ++i) rt::poke16(title + 2 * i, uint16_t(u"Wii"[i]));
    rt::poke16(title + 6, 0);
    rt::poke16(empty, 0);
    call("NANDInitBanner", banner, 0x10, title, empty);
    check(rt::peek32(banner) == 0x5749424Eu && rt::peek32(banner + 4) == 0x10 && rt::peek16(banner + 0x20) == 'W' &&
              rt::peek16(banner + 0x24) == 'i' && rt::peek16(banner + 0x26) == 0 && rt::peek16(banner + 0x60) == ' ' &&
              rt::peek16(banner + 0x62) == 0 && rt::peek32(banner + 0xF09C) == 0,
          "NANDInitBanner fills the banner");

    // The Mii database: NANDInit made the shared one, with the starter Miis, and copied it into the flash.
    std::vector<uint8_t> db, shared_db;
    std::string why;
    check(fit::mii::read_all(folder / "nand/shared2/menu/FaceLib/RFL_DB.dat", db) && fit::mii::valid_database(db, why) &&
              fit::mii::count_miis(db) == 8 && fit::mii::read_all(folder / "miis/database/RFL_DB.dat", shared_db) &&
              shared_db == db,
          "a valid Mii database with the starter Miis is made at start, shared, and copied into the flash");

    // Importing a player's database: a damaged one is refused, a good one
    // replaces it (the one before kept in the save history), and the dropped
    // file is renamed so it isn't imported again.
    namespace mii = fit::mii;
    std::vector<std::string> said;
    const auto log = [&](const std::string& line) { said.push_back(line); };
    const fs::path nand = folder / "nand", drop = folder / "RFL_DB.dat", shared = folder / "miis";
    std::vector<uint8_t> mine = mii::empty_database();
    for (int k = 0; k < 8; ++k) mine[4 + 0x4A * 2 + 0x18 + k] = uint8_t(0x80 + k);  // a Mii in slot 2
    mii::seal(mine);
    std::vector<uint8_t> broken = mine;
    broken[100] ^= 1;
    check(mii::write_all(drop, broken), "damaged database dropped");
    mii::prepare(nand, folder, shared, log);
    check(fs::exists(drop) && !said.empty() && said.back().find("checksum") != std::string::npos &&
              mii::read_all(mii::database_file(nand), db) && mii::count_miis(db) == 8,
          "a damaged database is refused and the starter Miis stay");
    check(mii::write_all(drop, mine), "good database dropped");
    mii::prepare(nand, folder, shared, log);
    check(!fs::exists(drop) && fs::exists(folder / "RFL_DB.dat.imported") && mii::read_all(mii::database_file(nand), db) &&
              db == mine && mii::count_miis(db) == 1,
          "a good database is imported, and the dropped file renamed");
    check(fs::is_directory(shared / "save-backups" / "RFL_DB.dat.history"), "the database before is in the save history");
    mii::prepare(nand, folder, shared, log);
    check(mii::read_all(mii::database_file(nand), db) && db == mine, "the next start keeps the imported Miis");

    // RFL writing the database through NAND (open, write, close): its hidden part reaches the shared one.
    std::vector<uint8_t> written = db;
    written[mii::kHiddenAt + 8] = 0x80, written[mii::kHiddenAt + 15] = 0x42;  // a hidden entry's create ID
    mii::seal(written);
    constexpr uint32_t whole_db = 0x80200000;
    std::memcpy(rt::guest_ptr(whole_db), written.data(), mii::kDatabaseSize);
    std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/shared2/menu/FaceLib/RFL_DB.dat");
    check(call("NANDOpen", path, info, 2) == 0 && call("NANDWrite", info, whole_db, mii::kDatabaseSize) == int32_t(mii::kDatabaseSize) &&
              call("NANDClose", info) == 0,
          "the game writes the Mii database");
    std::vector<uint8_t> now;
    check(mii::read_all(mii::shared_file(shared), now) && mii::valid_database(now, why) && now[mii::kHiddenAt + 8] == 0x80 &&
              now[mii::kHiddenAt + 15] == 0x42 && mii::count_miis(now) == 1,
          "the game's write of the Mii database is shared");
    {
        // NANDMove: a file made in /tmp moved home (a save's last step), the name taken; a folder too.
        const auto home = saved.parent_path();
        { std::ofstream(folder / "nand/tmp/moved.dat", std::ios::binary) << "moved-save"; }
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/tmp/moved.dat");
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(buffer)), "/title/00010000/52464e45/data");
        const auto read = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
        check(call("NANDMove", path, buffer) == 0 && read(home / "moved.dat") == "moved-save" && !fs::exists(folder / "nand/tmp/moved.dat"),
              "a file is moved from /tmp into the save's folder");
        { std::ofstream(folder / "nand/tmp/moved.dat", std::ios::binary) << "second"; }
        // Onto a file that is there: replaced, as the console's rename does (it said EXISTS, so a file
        // made in /tmp and moved home over the one before never arrived); the one before in the history.
        const size_t kept_before = fit::save_backups(folder).size();
        check(call("NANDMove", path, buffer) == 0 && read(home / "moved.dat") == "second" && !fs::exists(folder / "nand/tmp/moved.dat") &&
                  fit::save_backups(folder).size() == kept_before + 1,
              "onto a file that is there: replaced, the one before kept in the save history");
        { std::ofstream(folder / "nand/tmp/moved.dat", std::ios::binary) << "third"; }
        fs::create_directories(home / "taken");
        fs::rename(folder / "nand/tmp/moved.dat", folder / "nand/tmp/taken");
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/tmp/taken");
        check(call("NANDMove", path, buffer) == -8 && fs::is_directory(home / "taken") && read(folder / "nand/tmp/taken") == "third",
              "a file onto a folder: INVALID, both left as they were");
        fs::remove(folder / "nand/tmp/taken");
        fs::remove(home / "taken");
        fs::create_directories(folder / "nand/tmp/folder");
        { std::ofstream(folder / "nand/tmp/folder/inside.dat", std::ios::binary) << "inside"; }
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/tmp/folder");
        check(call("NANDMove", path, buffer) == 0 && read(home / "folder" / "inside.dat") == "inside" && !fs::exists(folder / "nand/tmp/folder"),
              "a folder is moved with what it holds");
    }
    {
        // /tmp is scratch: a file written there (Wii Fit makes its banner there and moves it home)
        // keeps no copy in the save history, which the Saves page offered as "Wii data: banner.bin".
        const size_t kept_before = fit::save_backups(folder).size();
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/tmp/banner.bin");
        std::memcpy(rt::guest_ptr(buffer + 64), "banner", 6);
        check(call("NANDCreate", path) == 0 && call("NANDOpen", path, info, 3) == 0 && call("NANDWrite", info, buffer + 64, 6) == 6 &&
                  call("NANDWrite", info, buffer + 64, 6) == 6 && call("NANDClose", info) == 0,
              "a file in /tmp written");
        check(call("NANDOpen", path, info, 3) == 0 && call("NANDWrite", info, buffer + 64, 6) == 6 && call("NANDClose", info) == 0 &&
                  fit::save_backups(folder).size() == kept_before,
              "and written over: no copy of it in the save history");
        check(call("NANDDelete", path) == 0, "and deleted");
    }
    {
        // A save the game holds open for reading while a safe write replaces it (the console allows
        // it): on Windows the open file blocked the swap (ACCESS after a second's retries).
        const uint32_t reader = info + 0x40, writer = info + 0x80;
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/title/00010000/52464e45/data/held.dat");
        check(call("NANDCreate", path) == 0 && call("NANDOpen", path, writer, 2) == 0 && call("NANDWrite", writer, buffer, 4) == 4 &&
                  call("NANDClose", writer) == 0,
              "a save made");
        check(call("NANDOpen", path, reader, 1) == 0, "and held open for reading");
        std::memcpy(rt::guest_ptr(buffer + 64), "newer", 5);
        pending.clear();
        last_callback_result = 0xEEEEEEEEu;
        check(call("NANDPrivateSafeOpenAsync", path, writer, 3, buffer, 32, 123, block) == 0 &&
                  call("NANDWrite", writer, buffer + 64, 5) == 5 && call("NANDSafeCloseAsync", writer, 123, block) == 0,
              "a safe write of it meanwhile");
        drain();
        std::ifstream in(folder / "nand/title/00010000/52464e45/data/held.dat", std::ios::binary);
        check(last_callback_result == 0 && std::string(std::istreambuf_iterator<char>(in), {}) == "newer",
              "replaces it while it is held open");
        in.close();
        check(call("NANDClose", reader) == 0, "and the reader's close is fine");
        // A name longer than the console's twelve characters is refused, as the SDK's NAND does.
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "thirteen.char");
        check(call("NANDCreate", path) == -8 && !fs::exists(folder / "nand/title/00010000/52464e45/data/thirteen.char"),
              "a name of 13 characters is INVALID");
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "twelve.chars");
        check(call("NANDCreate", path) == 0 && call("NANDDelete", path) == 0, "one of 12 is made");
        // Names Windows reads as a device, or with a trailing dot or space, are INVALID.
        for (const char* name : {"CON", "aux.dat", "com1", "save.", "save "}) {
            std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), name);
            check(call("NANDCreate", path) == -8, "a device name or trailing dot/space is INVALID");
        }
    }
    // The program ending with a save's close still on its way: waited for, and whole.
    {
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "last.dat");
        std::memcpy(rt::guest_ptr(buffer + 64), "the last", 8);
        check(call("NANDCreate", path) == 0 && call("NANDPrivateSafeOpenAsync", path, info, 3, buffer, 32, 123, block) == 0 &&
                  call("NANDWrite", info, buffer + 64, 8) == 8 && call("NANDSafeCloseAsync", info, 123, block) == 0,
              "a save as the program ends");
        check(fit::settle_saves(std::chrono::seconds(10)), "is finished first after a crash");
        // A save is under way for a while of the game's own time: with the game parked (a menu over it) it stays so, however long.
        std::strcpy(reinterpret_cast<char*>(rt::guest_ptr(path)), "/tmp/half.dat");
        fit::now_ticks += fit::kTimerHz;
        check(call("NANDCreate", path) == 0, "a file is made");
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        check(fit::save_under_way(std::chrono::milliseconds(500)), "a save half made stays under way while the game's clock stands still");
        fit::now_ticks += fit::kTimerHz;
        check(!fit::save_under_way(std::chrono::milliseconds(500)), "and is over half a second of the game's time after its last change");
        check(fit::finish_saves(), "and at the ordinary end");
        std::ifstream in(folder / "nand/title/00010000/52464e45/data/last.dat", std::ios::binary);
        check(std::string(std::istreambuf_iterator<char>(in), {}) == "the last", "and whole");
    }
    std::error_code gone;
    fs::remove_all(folder, gone);
    return failures ? 1 : 0;
}
