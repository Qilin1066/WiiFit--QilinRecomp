// The crash handler (report.hpp): signals on POSIX, the unhandled-exception
// filter on Windows, and std::terminate. What it does isn't async-signal-safe
// (formatting, stdio), but the program is ending either way; SA_RESETHAND
// means a second fault inside the handler just ends it.
#include "qilin/rt/report.hpp"
#include "qilin/rt/system.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <csignal>
#include <cstring>
#else
#include <csignal>
#include <cstring>
#if !defined(__APPLE__)  // (macOS's <signal.h> gives ucontext_t; its <ucontext.h> refuses without _XOPEN_SOURCE)
#include <ucontext.h>
#endif
#if __has_include(<dlfcn.h>)
#include <dlfcn.h>
#define QILIN_HAVE_DLADDR 1
#endif
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace qilin::rt {

namespace {
// Where an address is, as a module and an offset in it ("fit.exe+0x1A2B3C"): a raw address means
// nothing in a report, as each run loads the program at another (ASLR).
void describe_address(const void* at, char* out, size_t size) {
#if defined(_WIN32)
    HMODULE module = nullptr;
    char path[MAX_PATH] = {};
    if (at && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 static_cast<LPCSTR>(at), &module) &&
        GetModuleFileNameA(module, path, sizeof path)) {
        const char* name = std::strrchr(path, '\\');
        std::snprintf(out, size, "%p (%s+0x%llX)", at, name ? name + 1 : path,
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(at) - reinterpret_cast<uintptr_t>(module)));
        return;
    }
#elif defined(QILIN_HAVE_DLADDR)
    Dl_info info{};
    if (at && dladdr(at, &info) && info.dli_fname && info.dli_fbase) {
        const char* name = std::strrchr(info.dli_fname, '/');
        std::snprintf(out, size, "%p (%s+0x%llX)", at, name ? name + 1 : info.dli_fname,
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(at) - reinterpret_cast<uintptr_t>(info.dli_fbase)));
        return;
    }
#endif
    std::snprintf(out, size, "%p", at);
}
// A fault inside the guest's memory (lifted code reading or writing an address nothing backs): the
// console's address it was, beside the host's, which alone said nothing (" = guest 81A00000"; empty
// for any other address).
void guest_note(const void* at, char* out, size_t size) {
    out[0] = 0;
    const auto base = reinterpret_cast<uintptr_t>(qilin::rt::guest_base_if_reserved()), a = reinterpret_cast<uintptr_t>(at);
    if (base && a >= base && a - base < (uint64_t{1} << 32))
        std::snprintf(out, size, " = guest %08llX", static_cast<unsigned long long>(a - base));
}

[[noreturn]] void on_terminate() {
    const char* what = "an error nothing caught (std::terminate)";
    std::string text;
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            text = std::string("an exception nothing caught: ") + x.what();
            what = text.c_str();
        } catch (...) {
            what = "an exception nothing caught";
        }
    }
    report_crash(what);
    std::_Exit(70);
}

#if defined(_WIN32)
#if defined(_MSC_VER) && defined(_M_X64)
// A C++ exception nothing caught (code E06D7363, raised in KERNELBASE): which type it was, and what() of a
// std::exception, from the throw's record (Microsoft's x64 layout: the object, its ThrowInfo and the image
// base its offsets count from). The report said only "an exception at KERNELBASE.dll+0xC56CA".
void describe_cpp_exception(const EXCEPTION_RECORD& r, char* out, size_t size) {
    out[0] = 0;
    if (r.NumberParameters < 4 || r.ExceptionInformation[0] != 0x19930520u || !r.ExceptionInformation[2]) return;
    const auto object = reinterpret_cast<const char*>(r.ExceptionInformation[1]);
    const auto image = reinterpret_cast<const char*>(r.ExceptionInformation[3]);
    const auto throw_info = reinterpret_cast<const int32_t*>(r.ExceptionInformation[2]);  // attributes, unwind, forward, types
    __try {
        const auto types = reinterpret_cast<const int32_t*>(image + throw_info[3]);  // count, then each CatchableType
        const char* first = nullptr;
        const std::exception* standard = nullptr;
        for (int32_t k = 0; k < types[0] && k < 64; ++k) {
            const auto type = reinterpret_cast<const int32_t*>(image + types[1 + k]);  // properties, TypeDescriptor, mdisp...
            const char* name = image + type[1] + 2 * sizeof(void*);                     // (after its vftable and spare)
            if (!first) first = name;
            if (object && std::strcmp(name, ".?AVexception@std@@") == 0)
                standard = reinterpret_cast<const std::exception*>(object + type[2]);
        }
        if (standard) std::snprintf(out, size, ": %s, \"%s\"", first ? first : "?", standard->what());
        else if (first) std::snprintf(out, size, ": %s", first);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
    }
}
#endif
LONG WINAPI on_exception(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD& r = *e->ExceptionRecord;
    const char* kind = r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION        ? "an access violation"
                       : r.ExceptionCode == EXCEPTION_STACK_OVERFLOW        ? "a stack overflow"
                       : r.ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION   ? "an illegal instruction"
                       : r.ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO    ? "an integer division by zero"
                       : r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR         ? "a page that couldn't be read in"
                                                                            : "an exception";
    char what[400], where[MAX_PATH + 64];
    describe_address(r.ExceptionAddress, where, sizeof where);
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2) {
        char guest[48];
        guest_note(reinterpret_cast<const void*>(r.ExceptionInformation[1]), guest, sizeof guest);
        std::snprintf(what, sizeof what, "%s (%s address %p%s) at %s", kind, r.ExceptionInformation[0] == 1   ? "writing"
                                                                       : r.ExceptionInformation[0] == 8 ? "executing"
                                                                                                        : "reading",
                      reinterpret_cast<void*>(r.ExceptionInformation[1]), guest, where);
    }
    else {
        char thrown[300] = "";
#if defined(_MSC_VER) && defined(_M_X64)
        if (r.ExceptionCode == 0xE06D7363u) describe_cpp_exception(r, thrown, sizeof thrown);
#endif
        std::snprintf(what, sizeof what, "%s (code %08lX%s) at %s", r.ExceptionCode == 0xE06D7363u ? "a C++ exception nothing caught" : kind,
                      static_cast<unsigned long>(r.ExceptionCode), thrown, where);
    }
    report_crash(what);
    std::_Exit(70);
}
// The C runtime's own failures, which end the program past the exception filter (a fast fail):
// abort(), a pure virtual call, a bad argument to a C library function. They left no report.
void on_abort(int) {
    report_crash("an abort (abort())");
    std::_Exit(70);
}
void on_purecall() {
    report_crash("a pure virtual function called");
    std::_Exit(70);
}
void on_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    report_crash("an invalid argument to a C library function");
    std::_Exit(70);
}
#else
void on_signal(int sig, siginfo_t* info, void* context) {
    const char* kind = sig == SIGSEGV ? "a segmentation fault"
                       : sig == SIGBUS ? "a bus error"
                       : sig == SIGILL ? "an illegal instruction"
                       : sig == SIGFPE ? "an arithmetic fault"
                       : sig == SIGTRAP ? "a trap (a check that failed, or an unreachable point reached)"
                                       : "an abort";
    char what[800], where[320], code[320], guest[48];
    describe_address(info ? info->si_addr : nullptr, where, sizeof where);
    guest_note(info ? info->si_addr : nullptr, guest, sizeof guest);
    // The code that faulted, from the signal's context (si_addr is the data address of a fault): the
    // report had no place in the program, only the address it touched.
    const void* pc = nullptr;
#if defined(__linux__) && defined(__x86_64__) && defined(REG_RIP)
    if (context) pc = reinterpret_cast<const void*>(static_cast<const ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__linux__) && defined(__aarch64__)
    if (context) pc = reinterpret_cast<const void*>(static_cast<const ucontext_t*>(context)->uc_mcontext.pc);
#elif defined(__APPLE__) && defined(__x86_64__)
    if (context) pc = reinterpret_cast<const void*>(static_cast<const ucontext_t*>(context)->uc_mcontext->__ss.__rip);
#elif defined(__APPLE__) && defined(__aarch64__)
    if (context) pc = reinterpret_cast<const void*>(static_cast<const ucontext_t*>(context)->uc_mcontext->__ss.__pc);
#else
    (void)context;
#endif
    if (pc) {
        describe_address(pc, code, sizeof code);
        std::snprintf(what, sizeof what, "%s (address %s%s) at %s", kind, where, guest, code);
    } else {
        std::snprintf(what, sizeof what, "%s (address %s%s)", kind, where, guest);
    }
    report_crash(what);
    std::_Exit(70);
}
#endif
}  // namespace

void install_crash_handler() {
    std::set_terminate(on_terminate);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(on_exception);
    std::signal(SIGABRT, on_abort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_purecall_handler(on_purecall);
    _set_invalid_parameter_handler(on_invalid_parameter);
#else
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;  // (on prepare_crash_stack's stack where the thread has one)
    sigemptyset(&sa.sa_mask);
    // (SIGTRAP: a failed hardening check or __builtin_trap on ARM64, which left no report.)
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP}) sigaction(sig, &sa, nullptr);
#endif
    prepare_crash_stack();
}

void prepare_crash_stack() {
    // Microsoft's runtime keeps the terminate handler per thread (the standard's is the
    // program's): each thread that asks gets it (found by Rhythm Heaven Fever's exception test).
    std::set_terminate(on_terminate);
#if defined(_WIN32)
    // What is left for the handler once the stack has overflowed: without it, a
    // report of the overflow would overflow again and end the program silently.
    ULONG reserve = 64u << 10;
    SetThreadStackGuarantee(&reserve);
#else
    struct AltStack {
        stack_t s{};
        AltStack() {
            s.ss_size = 64u << 10;
            s.ss_sp = std::malloc(s.ss_size);
            if (s.ss_sp && sigaltstack(&s, nullptr) != 0) std::free(s.ss_sp), s.ss_sp = nullptr;
        }
        ~AltStack() {  // the thread ends: the stack goes with it
            if (!s.ss_sp) return;
            stack_t off{};
            off.ss_flags = SS_DISABLE;
            sigaltstack(&off, nullptr);
            std::free(s.ss_sp);
        }
    };
    thread_local AltStack stack;
    (void)stack;
#endif
}

// (Compiled into each platform's kit, and once for each architecture of the macOS one: the
// player's own build of the game says what it runs on.)
const char* platform() {
#if defined(_WIN32)
#define QILIN_PLATFORM_OS "Windows"
#elif defined(__ANDROID__)
#define QILIN_PLATFORM_OS "Android"
#elif defined(__APPLE__) && TARGET_OS_IPHONE
#define QILIN_PLATFORM_OS "iOS"
#elif defined(__APPLE__)
#define QILIN_PLATFORM_OS "macOS"
#else
#define QILIN_PLATFORM_OS "Linux"
#endif
#if defined(__x86_64__) || defined(_M_X64)
#define QILIN_PLATFORM_ARCH "x86-64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define QILIN_PLATFORM_ARCH "ARM64"
#else
#define QILIN_PLATFORM_ARCH "(another CPU)"
#endif
    return QILIN_PLATFORM_OS " " QILIN_PLATFORM_ARCH;
#undef QILIN_PLATFORM_OS
#undef QILIN_PLATFORM_ARCH
}

}  // namespace qilin::rt
