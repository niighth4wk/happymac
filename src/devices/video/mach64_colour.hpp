// mach64_colour.hpp - the scalers' colour arithmetic, shared by the overlay and the 3d pipe
// references: RAGE PRO and Derivatives Programmer's Guide 8.4 ("RPG"); RRG-G02700 ch. 6

#pragma once

#include <algorithm>
#include <cstdint>

namespace happymac::mach64 {

struct Yuv {
    int y, u, v;
};

// the two-tap filter: a five-bit coefficient
inline int blend(int a, int b, unsigned alpha) { return (a * int(32 - alpha) + b * int(alpha)) >> 5; }
inline uint8_t clamped(int v) { return uint8_t(std::clamp(v, 0, 255)); }

// ccir 601 to rgb at 9300 K, or with 6500 K's red (RPG 8.4.5)
inline uint32_t toRgb(Yuv p, bool warm) {
    const int y = std::clamp(p.y, 16, 235), u = std::clamp(p.u, 16, 240), v = std::clamp(p.v, 16, 240);
    const int r = warm ? (9 * y + 25 * v) / 8 - 418 : (18 * y + 25 * v) / 16 - 218;
    const int g = (72 * y - 52 * v - 25 * u) / 64 + 136;
    const int b = 9 * y / 8 + 2 * u - 274;
    return uint32_t(clamped(r)) << 16 | uint32_t(clamped(g)) << 8 | clamped(b);
}

}  // namespace happymac::mach64
