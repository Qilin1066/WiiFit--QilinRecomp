// A pad's face buttons by their labels (pad.hpp's face_buttons): a pad lettered A, B,
// X and Y has each letter be that letter's button; any other keeps an Xbox pad's positions.
#include "qilin/host/pad.hpp"
#include <cstdio>
int main() {
    using namespace qilin::host;
    using L = FaceLabel;
    using Faces = std::array<uint32_t, 4>;
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
        if (!ok) ++failures;
    };
    const Faces positional{kPadA, kPadB, kPadX, kPadY};
    // In SDL's order: south, east, west, north.
    check(face_buttons({L::a, L::b, L::x, L::y}) == positional, "an Xbox pad (ABXY) is unchanged");
    check(face_buttons({L::b, L::a, L::y, L::x}) == Faces{kPadB, kPadA, kPadY, kPadX},
          "a Switch Pro Controller or Joy-Con (BAYX): its east button, printed A, is A");
    check(face_buttons({L::a, L::x, L::b, L::y}) == Faces{kPadA, kPadX, kPadB, kPadY},
          "a GameCube-style pad (AXBY): its west button, printed B, is B");
    check(face_buttons({L::other, L::other, L::other, L::other}) == positional,
          "a PlayStation pad (shapes) keeps the positions");
    check(face_buttons({L::unknown, L::unknown, L::unknown, L::unknown}) == positional,
          "unknown labels keep the positions");
    check(face_buttons({L::a, L::a, L::x, L::y}) == positional, "a letter twice keeps the positions");
    check(face_buttons({L::b, L::a, L::y, L::unknown}) == positional, "a missing label keeps the positions");
    static_assert(face_buttons({L::b, L::a, L::y, L::x})[1] == kPadA, "usable at compile time");
    return failures ? 1 : 0;
}
