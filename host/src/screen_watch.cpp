// See screen_watch.hpp. (After Grabbed by the Ghoulies'.)
#include "qilin/host/screen_watch.hpp"

#include <atomic>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#endif

namespace qilin::host {

namespace {
std::atomic<bool> g_dark{false};

#if defined(_WIN32)
// On a thread of the system's own, as the screens go dark or light up. (A window's own message for it goes
// to SDL's window procedure alone.)
ULONG CALLBACK on_power(void*, ULONG type, void* setting) {
    const auto* const now = static_cast<const POWERBROADCAST_SETTING*>(setting);
    if (type != PBT_POWERSETTINGCHANGE || !now || now->DataLength < sizeof(DWORD)) return 0;
    DWORD state = 1;  // 0: off, 1: on, 2: dimmed
    std::memcpy(&state, now->Data, sizeof state);
    // (How it is now is told at once: dark from the start isn't gone dark.)
    static std::atomic<bool> lit{false};
    const bool was = lit.exchange(state != 0);
    if (state == 0 && was) g_dark.store(true);
    return 0;
}
#endif
}  // namespace

void watch_screen_dark() {
#if defined(_WIN32)
    static std::atomic<bool> asked{false};
    if (asked.exchange(true)) return;
    // GUID_SESSION_DISPLAY_STATUS, and what powrprof.h has (not linked: it is there on every Windows).
    static constexpr GUID kDisplay{0x2B84C20E, 0xAD23, 0x4DDF, {0x93, 0xDB, 0x05, 0xFF, 0xBD, 0x7E, 0xFC, 0xA5}};
    struct Subscribe {
        ULONG(CALLBACK* callback)(void*, ULONG, void*);
        void* context;
    };
    static Subscribe subscribe{on_power, nullptr};
    const HMODULE lib = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return;
    using Register = DWORD(WINAPI*)(const GUID*, DWORD, HANDLE, void**);
    const auto ask = reinterpret_cast<Register>(reinterpret_cast<void*>(GetProcAddress(lib, "PowerSettingRegisterNotification")));
    static void* registered = nullptr;  // (for as long as the program runs)
    constexpr DWORD kCallback = 2;      // DEVICE_NOTIFY_CALLBACK
    if (ask) (void)ask(&kDisplay, kCallback, &subscribe, &registered);
#endif
}

bool take_screen_dark() { return g_dark.exchange(false); }

}  // namespace qilin::host
