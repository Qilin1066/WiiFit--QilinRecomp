// GX's position-matrix loader, natively (Mario Kart's mtxtag.cpp): the same
// bytes to the write-gather pipe as the original, and for the recorder who is
// loading and under which camera, so a matrix can be found again in the next
// frame and pictures drawn between the two (interp.hpp).
//
//   GXLoadPosMtxImm(Mtx m, u32 id)   a leaf: stb 0x10; stw (id * 4) | 0x000B0000;
//     then six psq_l/psq_st pairs of m through GQR0 (floats as they are).
//
// What the original leaves in r0, r4, r5 and f0-f5 (and their paired halves)
// is not reproduced: they are volatile, and each call site in the game's
// description must be read to confirm no caller reads them after the call.
// The paired-single copy would quieten a signalling NaN where this copies the
// bits; a matrix holds none.
//
// Where the loader is and which call sites are tagged is the game's
// (game.hpp: Program::gx_load_pos_mtx_imm, matrix_sites), found by reading
// its renderer: for each site, what tells one thing drawn from another (a
// register, or a word it points at; none: the n-th load of the site pairs with
// the n-th, and the jump rule catches any two that swap places) and where the
// camera's view is. Loads from other sites are left untagged: their draws are
// never blended. Pictures between frames are offered only when the game's
// description has the loader and at least one site (interp::supported()).
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <span>

#include "game.hpp"
#include "gpu.hpp"
#include "interp.hpp"
#include "qilin/rt/system.hpp"

namespace fit::mtxtag {
namespace rt = qilin::rt;
using rt::Cpu;

namespace {

std::atomic<bool> g_installed{false};

// A 4x4 with rows as vectors at `at` as GX's three rows of four: transposed.
void view_of_4x4(uint32_t at, float out[12]) {
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 4; ++c) out[4 * r + c] = std::bit_cast<float>(rt::peek32(at + 4 * (4 * c + r)));
}
// GX's 3x4 at `at`, as it is.
void view_of_3x4(uint32_t at, float out[12]) {
    for (unsigned i = 0; i < 12; ++i) out[i] = std::bit_cast<float>(rt::peek32(at + 4 * i));
}

void GXLoadPosMtxImm(Cpu& c) {
    const uint32_t matrix = c.r[3], xf_address = c.r[4] << 2;
    for (const MatrixSite& s : game().main_program().matrix_sites) {
        if (s.lr != c.lr) continue;
        float view[12];
        switch (s.view) {
        case MatrixSite::View::k4x4At: view_of_4x4(s.view_at, view); break;
        case MatrixSite::View::k3x4At: view_of_3x4(s.view_at, view); break;
        case MatrixSite::View::kCallerStack: view_of_3x4(c.r[1] + s.view_at, view); break;
        case MatrixSite::View::kIndexed3x4At: {
            // (A wild number would read past the cameras: it is the engine's, bounded by its own count.)
            const uint32_t n = std::min<uint32_t>(rt::peek16(s.view_index), 255u);
            view_of_3x4(s.view_at + uint32_t(s.view_stride) * n, view);
            break;
        }
        case MatrixSite::View::kFlat:
            for (unsigned i = 0; i < 12; ++i) view[i] = i % 5 == 0 ? 1.0f : 0.0f;
            break;
        }
        const uint32_t id = s.reg == 0 ? 0u : s.field < 0 ? c.r[s.reg] : rt::peek32(c.r[s.reg] + uint32_t(int32_t(s.field)));
        // Who called, bit 1 set: one call site is one kind of thing drawn.
        return load_position_matrix(c, matrix, xf_address, (c.lr & ~3u) | 2u, view, id);
    }
    interp::note_untagged(c.lr);
    load_position_matrix(c, matrix, xf_address, 0, nullptr);  // untagged: never blended
}

// G3DState's matrix-array setter (game.hpp's g3d_arrays), natively: it keeps the model's three
// arrays (positions, normals, textures: r3, r4, r5) and gives GX each that isn't null, with
// GXSetArray (GX_POS_MTX_ARRAY 48 bytes apart, GX_NRM_MTX_ARRAY 36, GX_TEX_MTX_ARRAY 48), as the
// original does. Before them it marks g3d's current camera in the stream: the model's matrices
// were worked out under it, and the indexed loads that draw it (GXLoadPosMtxIndx, its shapes'
// display lists) then blend between frames as the tagged loads do. Its callers read none of the
// volatile registers it leaves (each of the six call sites read, in both games).
void G3dSetMtxArrays(Cpu& c) {
    const Program::G3dArrays& g = game().main_program().g3d_arrays;
    const uint32_t arrays[3] = {c.r[3], c.r[4], c.r[5]};
    for (unsigned i = 0; i < 3; ++i) rt::poke32(g.state + 4 * i, arrays[i]);
    if (arrays[0]) {
        float view[12];
        view_of_3x4(g.cameras + 48u * std::min<uint32_t>(rt::peek16(g.camera_index), 255u), view);
        mark_camera(view);
    }
    static constexpr uint32_t kAttribute[3] = {21, 22, 23}, kStride[3] = {48, 36, 48};
    const uint32_t lr = c.lr;
    for (unsigned i = 0; i < 3; ++i) {
        if (!arrays[i]) continue;
        c.r[3] = kAttribute[i], c.r[4] = arrays[i], c.r[5] = kStride[i];
        rt::call(c, g.gx_set_array);
    }
    c.lr = lr;
}

}  // namespace

std::span<const rt::Provided> replacements() {
    static rt::Provided loader[2];
    const Program& p = game().main_program();
    if (!p.gx_load_pos_mtx_imm) return {};
    // The plan replaces the loader in every game: without tagged sites it
    // loads every matrix untagged, and pictures between frames aren't offered.
    loader[0] = {p.gx_load_pos_mtx_imm, "GXLoadPosMtxImm", GXLoadPosMtxImm};
    g_installed.store(!p.matrix_sites.empty(), std::memory_order_relaxed);
    // g3d's matrix-array setter, where the game's description has it (its plan replaces it then).
    const Program::G3dArrays& g = p.g3d_arrays;
    if (!g.setter || !g.state || !g.gx_set_array || !g.cameras || !g.camera_index) return std::span(loader, 1);
    loader[1] = {g.setter, "G3DState::SetMtxArrays", G3dSetMtxArrays};
    return loader;
}
bool installed() { return g_installed.load(std::memory_order_relaxed); }

}  // namespace fit::mtxtag
