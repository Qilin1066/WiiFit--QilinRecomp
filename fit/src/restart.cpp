// Starting the program again, for the game's reset (OSRestart, os.cpp): a new
// process with the original command line replaces this one. The game's state,
// threads, window and sound go with the old process; saves are already on disk
// (NAND writes are synchronous).
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX  // MinGW defines it already
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "game.hpp"
#include "os.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/system.hpp"
#if defined(QILIN_IOS)
#include "qilin/host/ios.hpp"
#include "qilin/host/paths.hpp"
#endif
#if defined(QILIN_ANDROID)
#include <SDL3/SDL_messagebox.h>
#include "qilin/host/paths.hpp"
#endif

namespace fit {
namespace {
std::vector<std::string> g_args;  // argv, with argv[0] made absolute if it was a path
}

// argv in UTF-8 (main reads it through qilin::CommandLine).
void set_command_line(int argc, char** argv) {
    g_args.assign(argv, argv + argc);
    // A relative path to the program would break if anything changed folder;
    // a bare name is found on PATH again.
    if (!g_args.empty() && g_args[0].find_first_of("/\\") != std::string::npos)
        g_args[0] = qilin::utf8_path(std::filesystem::absolute(qilin::native_path(g_args[0])));
}

void restart_program() {
    before_exit();  // the pipeline cache, for the program started next
#if defined(QILIN_IOS)
    // An app can't start itself again: the game starts afresh when the
    // player opens it again, and a save chosen in the settings menu is
    // restored then (its request is written already: apply_save_restore, at
    // the start). Said before the app closes.
    std::error_code ec;
    const bool restoring = std::filesystem::exists(qilin::host::user_folder() / "restore-save.txt", ec) ||
                           std::filesystem::exists(qilin::host::user_folder() / "import-wii-fit.txt", ec);
    qilin::host::ios::tell(game().title, restoring ? "The save you chose is restored when the game starts again. It closes now: open it "
                                                      "again from the Home Screen."
                                                    : "The game asked to start again. It closes now: open it again from the Home Screen.");
    std::fflush(nullptr);
    std::_Exit(0);  // guest threads are parked on host threads: no static destructors
#elif defined(QILIN_ANDROID)
    // Android's game can't start itself again either: its process ends (the
    // game runs in a process of its own, GameActivity's, in every kind of APK)
    // and the player is back on the app's screen, where Play starts it afresh
    // (a save chosen in the menu is restored then).
    std::error_code ec;
    const bool restoring = std::filesystem::exists(qilin::host::user_folder() / "restore-save.txt", ec) ||
                           std::filesystem::exists(qilin::host::user_folder() / "import-wii-fit.txt", ec);
    qilin::rt::log("reset: the game closes; started again (Play), it starts afresh");
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, game().title,
                             restoring ? "The save you chose is restored when the game starts again. It closes now: tap Play "
                                         "to start it again."
                                       : "The game asked to start again. It closes now: tap Play to start it again.",
                             nullptr);
    qilin::rt::flush_log();
    std::fflush(nullptr);
    std::_Exit(0);
#elif defined(_WIN32)
    // The command line exactly as this process got it: arguments with spaces
    // (game folders often have them) stay quoted as the user quoted them.
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring line = GetCommandLineW();
    // The program by its own file, not by the command line's first word: that is limited to MAX_PATH, so
    // a game in a deep folder started (the launcher names it with \\?\) and its first reset failed.
    std::wstring self(32768, L'\0');
    const DWORD self_length = GetModuleFileNameW(nullptr, self.data(), DWORD(self.size()));
    self.resize(self_length < self.size() ? self_length : 0);
    if (self.size() >= MAX_PATH && !self.starts_with(L"\\\\?\\"))
        self = self.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + self.substr(2) : L"\\\\?\\" + self;
    // The same output as this process: the launcher keeps the game's in run.log, and everything after a
    // reset, its last error too, was lost. Only those handles are passed on.
    const HANDLE standard[3] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)};
    std::vector<HANDLE> pass_on;
    for (const HANDLE h : standard)
        if (h && h != INVALID_HANDLE_VALUE && std::find(pass_on.begin(), pass_on.end(), h) == pass_on.end() &&
            SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
            pass_on.push_back(h);
    STARTUPINFOEXW with{};
    with.StartupInfo.cb = sizeof with;
    with.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    with.StartupInfo.hStdInput = standard[0], with.StartupInfo.hStdOutput = standard[1], with.StartupInfo.hStdError = standard[2];
    std::vector<unsigned char> attributes;
    if (!pass_on.empty()) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attributes.resize(size);
        auto* const list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (size && InitializeProcThreadAttributeList(list, 1, 0, &size)) {
            if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass_on.data(),
                                          pass_on.size() * sizeof(HANDLE), nullptr, nullptr))
                with.lpAttributeList = list;
            else
                DeleteProcThreadAttributeList(list);
        }
    }
    // The data folder's lock goes first: the new process starts before this one ends, and
    // waits for the lock (main.cpp).
    if (g_before_restart) g_before_restart();
    // The log is buffered and _Exit doesn't flush it: the old run's last lines, the reset's reason
    // among them, were lost (and the new copy renames that log to .old.log as it starts).
    qilin::rt::flush_log();
    std::fflush(nullptr);
    const wchar_t* const program = self.empty() ? nullptr : self.c_str();
    std::wstring again = line;  // (CreateProcessW may write into the line it is given)
    // (Without the output where it can't be passed on: a game that starts again and isn't logged is
    // better than one that doesn't.)
    const bool started = (with.lpAttributeList && CreateProcessW(program, line.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT,
                                                                 nullptr, nullptr, &with.StartupInfo, &pi)) ||
                         CreateProcessW(program, again.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    if (!started)
        qilin::rt::fatal(nullptr, "reset: cannot start the program again (error %lu)", GetLastError());
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::_Exit(0);
#else
    if (g_args.empty()) qilin::rt::fatal(nullptr, "reset: the command line wasn't recorded");
    std::vector<char*> argv;
    for (std::string& a : g_args) argv.push_back(a.data());
    argv.push_back(nullptr);
    qilin::rt::flush_log();
    std::fflush(nullptr);  // a new program image drops this one's buffered output: the log's last lines
    execvp(argv[0], argv.data());  // returns only on failure
    int error = errno;
#if defined(__linux__)
    // A bare name that isn't on PATH (started by a program that gave none), or a program moved meanwhile:
    // this one's own file, as the kernel knows it (unless an update has replaced it since).
    if (error == ENOENT || error == EACCES) {
        execv("/proc/self/exe", argv.data());
        error = errno;
    }
#endif
    qilin::rt::fatal(nullptr, "reset: cannot start %s again (%s): start the game again yourself", argv[0], std::strerror(error));
#endif
}

}  // namespace fit
