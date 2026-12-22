#include "board.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace fit::board {

uint32_t crc32(std::span<const uint8_t> bytes) {
    uint32_t c = 0xFFFFFFFFu;
    for (const uint8_t b : bytes) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

uint32_t calibration_checksum(const Memory& m) {
    // Wii Fit 802742C8: the 24 bytes of readings, then A40020, A40021, A40060, A40061.
    std::vector<uint8_t> d(m.begin() + 0x24, m.begin() + 0x3C);
    d.insert(d.end(), {m[0x20], m[0x21], m[0x60], m[0x61]});
    return crc32(d);
}

bool checksum_ok(const Memory& m) {
    const uint32_t stored = uint32_t{m[0x3C]} << 24 | uint32_t{m[0x3D]} << 16 | uint32_t{m[0x3E]} << 8 | m[0x3F];
    return stored == calibration_checksum(m);
}

Memory simulated_memory() {
    Memory m{};
    m[0x20] = 0x01;
    m[0x21] = 0x69;  // the battery's reference (Wii Fit's low-battery level)
    // About 100 counts a kilogram from a zero near 0x1000, the sensors a little apart, as a real
    // board's are.
    static constexpr uint16_t kZero[4] = {0x0F80, 0x1040, 0x0FD0, 0x1010};
    static constexpr uint16_t kPer17[4] = {1702, 1688, 1716, 1694};
    for (size_t s = 0; s < 4; ++s)
        for (size_t p = 0; p < 3; ++p) {
            const uint16_t v = static_cast<uint16_t>(kZero[s] + kPer17[s] * p + (p == 2 ? 6 : 0));
            m[0x24 + 8 * p + 2 * s] = static_cast<uint8_t>(v >> 8);
            m[0x24 + 8 * p + 2 * s + 1] = static_cast<uint8_t>(v);
        }
    m[0x60] = kReferenceTemperature;
    // The weights the readings were taken at: 1 is 17 and 34 kg. Wii Fit Plus's WBC keeps A40061 (80187FD0)
    // and, at 80187E18, takes any other value for 12.5 and 25 kg, reading every load 12.5/17 light.
    m[0x61] = 0x01;
    const uint32_t sum = calibration_checksum(m);
    for (size_t i = 0; i < 4; ++i) m[0x3C + i] = static_cast<uint8_t>(sum >> (24 - 8 * i));
    std::copy(std::begin(kExtensionId), std::end(kExtensionId), m.begin() + 0xFA);
    return m;
}

Calibration calibration(const Memory& m) {
    Calibration c;
    for (size_t p = 0; p < 3; ++p)
        for (size_t s = 0; s < 4; ++s)
            c.at[p][s] = static_cast<uint16_t>(m[0x24 + 8 * p + 2 * s] << 8 | m[0x24 + 8 * p + 2 * s + 1]);
    return c;
}

uint16_t reading(const Calibration& c, size_t sensor, double kg) {
    const double z = c.at[0][sensor], a = c.at[1][sensor], b = c.at[2][sensor];
    const double v = kg <= 17 ? z + (a - z) * kg / 17 : a + (b - a) * (kg - 17) / 17;
    return static_cast<uint16_t>(std::clamp(std::lround(v), 0L, 0xFFFFL));
}

double load(const Calibration& c, size_t sensor, uint16_t r) {
    // Wii Fit 80273D98: the segment is the count of the 17 and 34 kg readings below it, the third
    // folded onto the second (so past 34 kg is the 17-34 kg line, extended).
    const double z = c.at[0][sensor], a = c.at[1][sensor], b = c.at[2][sensor];
    int seg = (r > c.at[1][sensor]) + (r > c.at[2][sensor]);
    if (seg == 2) seg = 1;
    return seg == 0 ? (a == z ? 0 : 17 * (r - z) / (a - z)) : (b == a ? 17 : 17 + 17 * (r - a) / (b - a));
}

std::array<double, 4> loads(double weight, double x, double y) {
    x = std::clamp(x, -1.0, 1.0), y = std::clamp(y, -1.0, 1.0);
    const double q = std::max(weight, 0.0) / 4;
    std::array<double, 4> out{};
    out[kTopRight] = q * (1 + x) * (1 + y);
    out[kBottomRight] = q * (1 + x) * (1 - y);
    out[kTopLeft] = q * (1 - x) * (1 + y);
    out[kBottomLeft] = q * (1 - x) * (1 - y);
    return out;
}

void square_lean(float& x, float& y) {
    const float most = std::max(std::fabs(x), std::fabs(y));
    if (!(most > 0)) return;
    const float scale = std::min(std::sqrt(x * x + y * y) / most, 1.5f);  // (at most sqrt 2, past rounding)
    x = std::clamp(x * scale, -1.0f, 1.0f), y = std::clamp(y * scale, -1.0f, 1.0f);
}

double simulated_weight(unsigned weight, double off, double push) {
    return std::clamp(weight, 20u, 150u) * (1.0 - std::clamp(off, 0.0, 1.0)) * (1.0 + 0.5 * std::clamp(push, 0.0, 1.0));
}

double feet_share(double left_off, double right_off, double& x) {
    const double l = 1 - std::clamp(left_off, 0.0, 1.0), r = 1 - std::clamp(right_off, 0.0, 1.0);
    x = l + r > 0 ? kFootX * (r - l) / (l + r) : 0;
    return (l + r) / 2;
}

void hip_circle(double turns, double& x, double& y) {
    const double a = 2 * 3.14159265358979323846 * (turns - std::floor(turns));
    x = kHipRadius * std::sin(a), y = kHipRadius * std::cos(a);
}

bool parse_extension(std::span<const uint8_t> data, Reading& out) {
    if (data.size() < 11) return false;
    for (size_t s = 0; s < 4; ++s) out.press[s] = static_cast<uint16_t>(data[2 * s] << 8 | data[2 * s + 1]);
    out.temperature = static_cast<int8_t>(data[8]);
    out.battery = data[10];
    return true;
}

void pack_status(const Reading& r, uint8_t* status) {
    for (size_t s = 0; s < 4; ++s) {
        status[0x2A + 2 * s] = static_cast<uint8_t>(r.press[s] >> 8);
        status[0x2A + 2 * s + 1] = static_cast<uint8_t>(r.press[s]);
    }
    status[0x32] = static_cast<uint8_t>(r.temperature);
    status[0x33] = r.battery;
}

}  // namespace fit::board
