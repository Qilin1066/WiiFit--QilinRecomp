// The SDK functions only the Wii Fit games' builds have, by their addresses
// in each main.dol: what the lifted game calls in libraries the plan
// replaces, with no name the family's matching finds. Most are the console's
// side of the Wii Fit Channel (the games tell a start from the channel by
// the reset code and a launch code in low memory, and can hand over to it).
// Its data, read when a profile begins, is missing, as on a Wii without the
// channel; the rest a start from the disc doesn't reach, and if one is
// reached the run stops with its name rather than go on wrongly.
#include "sdk_fit.hpp"

#include <cstdint>
#include <cstring>

#include "game.hpp"
#include "os.hpp"

namespace fit {
namespace rt = qilin::rt;
using rt::Cpu;

namespace {

// The check for room for the save before it is made (Wii Fit 8013E8EC, called from 802862D8 with
// RP 803CB1FC's; Wii Fit Plus 8014FF60, from 802ECFB8), NANDCheckAsync's arguments after a first
// (1): (1, blocks, inodes, u32* answer, cb, block). It asks SC for the console's free blocks, then
// NAND. The host's disk has room: no problem bits, and the callback (result 0, block) as NAND's.
void save_space_check(Cpu& c) {
    const uint32_t answer = c.r[6], cb = c.r[7], block = c.r[8];
    if (answer) rt::poke32(answer, 0);
    if (cb) post_interrupt([cb, block](Cpu& cc) { guest_callback(cc, cb, 0, block); });
    c.r[3] = 0;
}

// The Wii Fit Channel's: an open of its content through a printf-made path on the NAND (Wii Fit
// 801302B4 from CNT 8010EC8C; Wii Fit Plus 801418A0 from CNT 8011E2F0), the launch of another title
// (Wii Fit 80135E1C, with the channel's ID "_FIT" from 80286218; Wii Fit Plus 80147750), and a read
// of the channel's data (Wii Fit 8013F564, from 80286480 and 80286534; Wii Fit Plus 80150C10).
void nand_content_open(Cpu& c) { rt::fatal(&c, "the Wii Fit Channel's content on the NAND is not part of this port"); }
void launch_title(Cpu& c) { rt::fatal(&c, "starting another title (the Wii Fit Channel) is not part of this port"); }
// The channel's data: none, as on a Wii without the channel installed (NAND's "no such file", -106).
// Wii Fit takes any failure as "no channel" (80286484: state 2; 80286538: r13-30375 = 0, and the
// profile's Begin goes on).
void channel_data(Cpu& c) {
    static bool told = false;
    if (!told) told = true, rt::log("the Wii Fit Channel isn't installed: its data is read as missing");
    c.r[3] = static_cast<uint32_t>(-106);
}

const rt::Provided kFit[] = {
    {0x801302B4u, "NAND content open (801302B4)", nand_content_open},
    {0x80135E1Cu, "OS title launch (80135E1C)", launch_title},
    {0x8013E8ECu, "save space check (8013E8EC)", save_space_check},
    {0x8013F564u, "channel data read (8013F564)", channel_data},
};
const rt::Provided kFitPlus[] = {
    {0x801418A0u, "NAND content open (801418A0)", nand_content_open},
    {0x80147750u, "OS title launch (80147750)", launch_title},
    {0x8014FF60u, "save space check (8014FF60)", save_space_check},
    {0x80150C10u, "channel data read (80150C10)", channel_data},
};

}  // namespace

std::span<const rt::Provided> sdk_fit_replacements() {
    if (std::strcmp(game().id, "RFNE01") == 0) return kFit;
    if (std::strcmp(game().id, "RFPE01") == 0) return kFitPlus;
    return {};
}

}  // namespace fit
