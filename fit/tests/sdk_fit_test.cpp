// The Wii Fit Channel's side of the games (fit/src/sdk_fit.cpp): asked to install it, the game must be told
// there is no free Channel slot, which it has its own words for, and go on; and a line for NAND's error
// log must be taken, not end the program.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

#include "os.hpp"
#include "sdk_fit.hpp"
#include "qilin/rt/cpu.hpp"
#include "qilin/rt/native_memory.hpp"
#include "qilin/rt/system.hpp"

namespace rt = qilin::rt;
namespace {
std::vector<std::function<void(rt::Cpu&)>> pending;
struct Call {
    uint32_t fn, a0, a1;
};
std::vector<Call> calls;
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
}  // namespace
namespace fit {
void post_interrupt(std::function<void(rt::Cpu&)> fn) { pending.push_back(std::move(fn)); }
void guest_callback(rt::Cpu&, uint32_t fn, uint32_t a0, uint32_t a1) { calls.push_back({fn, a0, a1}); }
void restart_program() { std::puts("FAIL the game started again"), std::exit(1); }
}  // namespace fit

int main() {
    rt::init({{}, {}});
    auto cpu = rt::new_cpu();
    rt::Cpu& c = cpu;
    const auto native = [](const char* name) {
        for (const rt::Provided& p : fit::sdk_fit_replacements())
            if (std::strcmp(p.name, name) == 0) return p.fn;
        std::printf("FAIL no %s\n", name);
        std::exit(1);
    };
    constexpr uint32_t kAnswer = 0x80300000u, kCallback = 0x80123456u, kBlock = 0x80300100u, kText = 0x80300200u;
    rt::poke32(kAnswer, 0xFFFFFFFFu);
    c.r[3] = 1, c.r[4] = 500, c.r[5] = 20, c.r[6] = kAnswer, c.r[7] = kCallback, c.r[8] = kBlock;
    native("channel space check")(c);
    check(c.r[3] == 0, "the check for the channel's room is taken");
    check(rt::peek32(kAnswer) == 4, "its answer: no free Channel slot (bit 2 alone, which the game tests first)");
    check(calls.empty() && pending.size() == 1, "the callback comes later, as NAND's, not inside the call");
    for (auto& fn : std::exchange(pending, {})) fn(c);
    check(calls.size() == 1 && calls[0].fn == kCallback && calls[0].a0 == 0 && calls[0].a1 == kBlock, "once, with no error and the game's block");

    const char text[] = "NAND error %d\n";
    for (uint32_t i = 0; i < sizeof text; ++i) rt::poke8(kText + i, uint8_t(text[i]));
    c.r[3] = 0, c.r[4] = kText;
    native("NAND error log")(c);
    check(c.r[3] == 1 && pending.empty(), "a message for NAND's error log is taken");
    c.r[3] = kCallback, c.r[4] = 0;
    native("NAND error log")(c);
    check(c.r[3] == 1 && pending.size() == 1, "one without a text too, and its callback called");
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
