// The SDK functions only the Wii Fit games' builds have, by their addresses
// in each main.dol: what the lifted game calls in libraries the plan
// replaces, with no name the family's matching finds. Most are the console's
// side of the Wii Fit Channel (the games tell a start from the channel by
// the reset code and a launch code in low memory, and can hand over to it).
// Its data, read when a profile begins, is missing, as on a Wii without the
// channel, and it can't be installed: the game says its own words for it.
// Their addresses are each build's description's (game.hpp's
// FitSdkAddresses).
#include "sdk_fit.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "game.hpp"
#include "os.hpp"

namespace fit {
namespace rt = qilin::rt;
using rt::Cpu;

namespace {

// The check for room for the Wii Fit Channel before it is installed (Wii Fit 8013E8EC, called from
// 802862D8 with RP 803CB1FC's; Wii Fit Plus 8014FF60, from 802ECFB8): (1, blocks, inodes, u32* answer,
// cb, block). There is no Wii Menu to install a channel on, so the answer is the one of the game's own
// that says so: bit 2 (4), "There are not enough available Channel slots on your Wii Menu.", after which
// the player goes back to the game. Answered "room enough" (0), the game went on to install the channel
// and to start it, which stopped the program. (Bits 0 and 1 are too few blocks and inodes.)
void save_space_check(Cpu& c) {
    const uint32_t answer = c.r[6], cb = c.r[7], block = c.r[8];
    rt::log("the Wii Fit Channel can't be installed here (there is no Wii Menu): the game is told there is no free Channel slot");
    if (answer) rt::poke32(answer, 4);
    if (cb) post_interrupt([cb, block](Cpu& cc) { guest_callback(cc, cb, 0, block); });
    c.r[3] = 0;
}

// The log NAND keeps of what went wrong on the console's own memory (Wii Fit 801302B4, Wii Fit Plus
// 801418A0): (cb, format, ...), 1 when the message is taken. There is no such log here: the message goes
// to this program's. (It was taken for an open of the channel's content, and stopped the program: a save
// that had gone wrong ended the game rather than show its message.)
void nand_content_open(Cpu& c) {
    const uint32_t cb = c.r[3], format = c.r[4];
    std::string text;
    const auto in_memory = [](uint32_t a) { return a - 0x80000000u < 0x01800000u || a - 0x90000000u < 0x04000000u; };
    for (uint32_t at = format; in_memory(at) && text.size() < 200; ++at) {
        const char ch = static_cast<char>(*rt::guest_ptr(at));
        if (ch == 0) break;
        text += static_cast<unsigned char>(ch) >= 0x20 ? ch : ' ';
    }
    static int said = 0;  // (a call tried again at every retrace would fill the log)
    if (said < 20 && ++said) rt::log("the game's NAND library reports: %s%s", text.c_str(), said == 20 ? " (the last one written)" : "");
    if (cb) post_interrupt([cb](Cpu& cc) { guest_callback(cc, cb, 1, 0); });
    c.r[3] = 1;
}

// The launch of another title (Wii Fit 80135E1C, with the channel's ID "_FIT" from 80286218; Wii Fit
// Plus 80147750): there is none to start, and the console wouldn't come back from it, so the game starts
// again.
void launch_title(Cpu&) {
    rt::log("the game starts another title (the Wii Fit Channel), which isn't here: it starts again instead");
    std::fflush(nullptr);
    restart_program();
}
// The channel's data: none, as on a Wii without the channel installed (NAND's "no such file", -106).
// Wii Fit takes any failure as "no channel" (80286484: state 2; 80286538: r13-30375 = 0, and the
// profile's Begin goes on).
void channel_data(Cpu& c) {
    static bool told = false;
    if (!told) told = true, rt::log("the Wii Fit Channel isn't installed: its data is read as missing");
    c.r[3] = static_cast<uint32_t>(-106);
}

}  // namespace

// Where each is in the running build: its description's (game.hpp's FitSdkAddresses; another
// build's found by their shape when it was lifted). One not known is left out.
std::span<const rt::Provided> sdk_fit_replacements() {
    static const std::vector<rt::Provided> list = [] {
        const FitSdkAddresses& a = game().main_program().fit_sdk;
        const rt::Provided all[] = {
            {a.nand_content_open, "NAND error log", nand_content_open},
            {a.title_launch, "OS title launch", launch_title},
            {a.save_space_check, "channel space check", save_space_check},
            {a.channel_data, "channel data read (the Wii Fit Channel's)", channel_data},
        };
        std::vector<rt::Provided> out;
        for (const rt::Provided& p : all)
            if (p.address) out.push_back(p);
        return out;
    }();
    return list;
}

}  // namespace fit
