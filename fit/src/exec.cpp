// Handing the console over to another program on the disc (OSExecl): Wii
// Sports Resort's MotionPlus introduction movie.
#include <cstdio>
#include <string>

#include "boot.hpp"
#include "game.hpp"
#include "os.hpp"
#include "sc.hpp"
#include "sdk.hpp"
#include "qilin/rt/report.hpp"

namespace fit {
namespace rt = qilin::rt;
using rt::Cpu;

namespace {

// OSExecl(dol, arg0, ..., NULL): hand the console over to another program on
// the disc. Wii Sports Resort starts its MotionPlus introduction movie this
// way (files/sys/mpls_movie/player.dol, game.hpp); the movie marks the
// console's MPLS.MOVIE setting and starts the game again. The movie isn't
// part of this port: the setting is marked and the game starts again at once,
// as it does once the movie ends.
void OSExecl(Cpu& c) {
    // The path from RAM, bounded (a bad pointer was read through as it came, off the guest's memory).
    std::string dol;
    for (uint32_t a = c.r[3], i = 0; i < 256; ++i, ++a) {
        const uint32_t physical = a & 0x3FFFFFFFu;
        if (a == 0 || !(physical < 0x01800000u || (physical >= 0x10000000u && physical < 0x14000000u))) break;
        const char ch = static_cast<char>(*rt::guest_ptr(physical | 0x80000000u));
        if (!ch) break;
        dol += ch;
    }
    for (const Program& p : game().programs)
        if (!p.built && std::string("files/") + dol == p.dol) {
            rt::log("OSExecl(%s): the %s program isn't part of this port; the game starts again as after it", dol.c_str(), p.name);
            set_mpls_movie_seen();
            std::fflush(nullptr);
            restart_program();
        }
    rt::fatal(&c, "OSExecl(%s): no such program here", dol.c_str());
}

const Hle kReplacements[] = {
    {"OSExecl", OSExecl},
};

}  // namespace

std::span<const rt::Provided> exec_replacements() {
    static const auto list = resolve(kReplacements);
    return list;
}

}  // namespace fit
