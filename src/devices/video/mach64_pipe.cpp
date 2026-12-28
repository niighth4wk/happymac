// mach64_pipe.cpp - the 3D RAGE's scaler and 3d pipe: shading, textures, z, blending and dither
// references: ATI mach64 Register Reference Guide, ATI-264VT and 3D RAGE, RRG-G02700 ("RRG-G") ch. 4, 6;
//             3D RAGE LT PRO Register Reference Guide RRG-G03300 5-18; Apple's copy of ATI 3D Accelerator

#include <algorithm>
#include <cstdlib>

#include "happymac/devices/video/mach64.hpp"
#include "mach64_colour.hpp"

namespace happymac {

namespace {
using mach64::blend;
using mach64::clamped;

// --- SCALE_3D_CNTL ---
constexpr uint32_t kFullRange = 1u << 0, kTableDither = 1u << 1, kDither = 1u << 2, kDitherInit = 1u << 3,
                   kRound = 1u << 4, kReplicate = 1u << 8, kNearestVisible = 1u << 9, kSignedColour = 1u << 10,
                   kColourOverride = 1u << 13, kRedLimit = 1u << 14, kSignedDestination = 1u << 15,
                   kOneMap = 1u << 24, kBilinear = 1u << 25, kMaskAlpha = 1u << 28, kMaskBlends = 1u << 29,
                   kTexelAlpha = 1u << 30, kFromHost = 1u << 31;
enum Function : unsigned { kNone = 0, kScaling = 1, kTexture = 2, kShading = 3 };
enum Fog : unsigned { kAlphaBlend = 1, kFog = 2 };
enum MapBlend : unsigned { kNearestMap = 0, kTwoMaps = 1, kWithinNearest = 2, kWithinNext = 3 };
// --- Z_CNTL ---
constexpr uint32_t kDepthOn = 1u << 0, kDepthFromSource = 1u << 1, kDepthWritten = 1u << 8;
// --- DP_PIX_WIDTH ---
constexpr uint32_t kNeutralRed = 1u << 25, kLowNibble = 1u << 26, kHighNibble = 1u << 27;
enum Format : unsigned {
    kCi4 = 1, kCi8 = 2, k1555 = 3, k565 = 4, k8888 = 6, k332 = 7, kY8 = 8, kYuyv = 11, kAyuv = 14, k4444 = 15
};
constexpr unsigned kLargestMap = 10;  // the log of 1024, which a map's longer side spans in s and t

int64_t field(uint32_t v, unsigned bits, unsigned low) {
    return int64_t(int32_t(v << (32 - bits)) >> (32 - bits)) & ~((int64_t(1) << low) - 1);
}
// an eight-bit fraction of an eight-bit value
int times(int a, int b) { return (a * (b + (b >> 7))) >> 8; }

bool tested(unsigned test, int a, int b) {
    switch (test) {
        case 0: return false;
        case 1: return a < b;
        case 2: return a <= b;
        case 3: return a == b;
        case 4: return a >= b;
        case 5: return a > b;
        case 6: return a != b;
        default: return true;
    }
}

// neither guide prints the 2-d table: the usual ordered one, in sixteenths
constexpr uint8_t kDitherTable[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
}  // namespace

// --- interpolators: forward differences of a quadratic, as ati's driver sets them up ---

// an increment is a step along DST_CNTL's own direction, so a leftward one is already negative
void Mach64::Interpolator::stepX(bool along) {
    if (along) {
        at += dx;
        dx += dxx;
        dy += dxy;
    } else {
        dx -= dxx;
        dy -= dxy;
        at -= dx;
    }
}

void Mach64::Interpolator::stepY() {
    at += dy;
    dy += dyy;
    dx += dxy;
}

void Mach64::beginPipe() {
    op_.pipe = gt() && ((reg(kScale3d) >> 6 & 3) != kNone || (reg(kZCntl) & kDepthOn));
    if (!op_.pipe) return;
    auto linear = [this](unsigned r, unsigned bits, unsigned low) {
        Interpolator i;
        i.dx = field(reg(r), bits, low);
        i.dy = field(reg(r + 4), bits, low);
        i.at = field(reg(r + 8), bits, low);
        return i;
    };
    auto quadratic = [this](unsigned r) {
        Interpolator i;
        i.dxx = field(reg(r), 27, 0);
        i.dyy = field(reg(r + 4), 27, 0);
        i.dxy = field(reg(r + 8), 27, 0);
        i.dx = field(reg(r + 12), 28, 0);
        i.dy = field(reg(r + 16), 28, 0);
        i.at = reg(r + 20) & 0x3FFFFE0;
        return i;
    };
    pipe_.edge = {linear(kRed, 25, 4), linear(kGreen, 25, 4), linear(kBlue, 25, 4), linear(kDepth, 29, 0),
                  linear(kAlpha, 25, 4), quadratic(kTexelS), quadratic(kTexelT)};
    pipe_.down = field(reg(kScaleVacc), 21, 4);
    pipeStartSpan();
}

// the edge's values stay in the registers: a triangle's lower half goes on from them
void Mach64::endPipe() {
    const unsigned function = reg(kScale3d) >> 6 & 3;
    if (function == kScaling) {
        at(kScaleVacc) = uint32_t(pipe_.down) & 0x1FFFF0;
        return;
    }
    if (!op_.trapezoid) return;
    using P = Pipe;
    static constexpr struct { unsigned from, to; uint32_t mask; } kLinear[] = {
        {P::kR, kRed, 0x1FFFFF0}, {P::kG, kGreen, 0x1FFFFF0}, {P::kB, kBlue, 0x1FFFFF0},
        {P::kZ, kDepth, 0x1FFFFFFF}, {P::kA, kAlpha, 0x1FFFFF0}};
    for (const auto& l : kLinear) at(l.to + 8) = uint32_t(pipe_.edge[l.from].at) & l.mask;
    for (const auto& [from, to] : {std::pair<unsigned, unsigned>{P::kS, kTexelS}, {P::kT, kTexelT}}) {
        const Interpolator& i = pipe_.edge[from];
        at(to + 12) = uint32_t(i.dx) & 0xFFFFFFF;
        at(to + 16) = uint32_t(i.dy) & 0xFFFFFFF;
        at(to + 20) = uint32_t(i.at) & 0x3FFFFE0;
    }
}

void Mach64::pipeStartSpan() {
    if (!op_.pipe) return;
    pipe_.pixel = pipe_.edge;
    pipe_.across = field(reg(kRed + 8), 21, 4);
    pipe_.chromaAcross = field(reg(kBlue + 8), 21, 4);
    if (reg(kScale3d) & kDitherInit) std::fill(std::begin(pipe_.carried), std::end(pipe_.carried), 0);
}

void Mach64::pipeStepX(bool along) {
    if (!op_.pipe) return;
    for (auto& i : pipe_.pixel) i.stepX(along);
    pipe_.across += reg(kRed) & 0xFFFF0;
    pipe_.chromaAcross += reg(kBlue) & 0xFFFF0;
}

void Mach64::pipeNextRow() {
    if (!op_.pipe) return;
    for (auto& i : pipe_.edge) i.stepY();
    pipe_.down += reg(kGreen) & 0xFFFF0;
}

// --- source pixels, expanded to eight bits a component (a yuv one stays yuv) ---

Mach64::Texel Mach64::expanded(unsigned code, uint32_t v) const {
    const bool full = reg(kScale3d) & kFullRange;
    auto wide = [full](uint32_t c, unsigned bits) {
        c &= (1u << bits) - 1;
        int r = int(c << (8 - bits));
        if (full)
            for (unsigned n = bits; n < 8; n += bits) r |= int(c << (8 - bits) >> n);
        return r;
    };
    Texel t;
    auto colours = [&t](int a, int r, int g, int b) {
        t.a = a;
        t.c[0] = r;
        t.c[1] = g;
        t.c[2] = b;
    };
    switch (code) {
        case kCi4: case kCi8: {
            const uint32_t widths = reg(kPixWidth);
            const uint32_t high = (widths >> 20 & 15) << 4;
            unsigned index = v & 0xFF;
            if (code == kCi4) index = high | (v & 15);
            else if (widths & kLowNibble) index = high | (v & 15);
            else if (widths & kHighNibble) index = high | (v >> 4 & 15);
            const uint32_t rgb = rageDac_.indexed(uint8_t(index));
            colours(255, int(rgb >> 16 & 0xFF), int(rgb >> 8 & 0xFF), int(rgb & 0xFF));
            break;
        }
        case k1555: colours(v >> 15 & 1 ? 255 : 0, wide(v >> 10, 5), wide(v >> 5, 5), wide(v, 5)); break;
        case k565: colours(255, wide(v >> 11, 5), wide(v >> 5, 6), wide(v, 5)); break;
        case k8888: case kAyuv:
            colours(int(v >> 24), int(v >> 16 & 0xFF), int(v >> 8 & 0xFF), int(v & 0xFF));
            break;
        case k332: colours(255, wide(v >> 5, 3), wide(v >> 2, 3), wide(v, 2)); break;
        case kY8: colours(255, int(v & 0xFF), int(v & 0xFF), int(v & 0xFF)); break;
        case k4444: colours(int(v >> 12 & 15) * 17, wide(v >> 8, 4), wide(v >> 4, 4), wide(v, 4)); break;
        default: unbuilt("a mach64 3d pixel width"); break;
    }
    return t;
}

Mach64::Texel Mach64::texelAt(uint32_t base, unsigned pitch, int64_t x, int64_t y) const {
    const uint32_t widths = reg(kPixWidth);
    const unsigned code = widths >> 28;
    const Surface s{base & ~7u, pitch, pixelBits(code), (widths >> 24 & 1) != 0};
    if (!s.bits) {
        unbuilt("a mach64 3d pixel width");
        return {};
    }
    Texel t;
    if (code == kYuyv) {  // a pair shares its u and v
        t.c[0] = int(fetch(s, x, y) & 0xFF);
        t.c[1] = int(fetch(s, x & ~int64_t(1), y) >> 8);
        t.c[2] = int(fetch(s, x | 1, y) >> 8);
    } else {
        t = expanded(code, fetch(s, x, y));
    }
    const uint32_t compare = reg(kCompareCntl);
    if ((compare & 7) && (compare >> 24 & 3) == 2) {
        const uint32_t mask = reg(kCompareMask);
        const uint32_t seen = code == kCi8 ? fetch(s, x, y)
                                           : uint32_t(t.c[0]) << 16 | uint32_t(t.c[1]) << 8 | uint32_t(t.c[2]);
        const bool equal = (seen & mask & 0xFFFFFF) == (reg(kCompareColour) & mask & 0xFFFFFF);
        t.keyed = (compare & 7) == 1 || ((compare & 7) == 4 && !equal) || ((compare & 7) == 5 && equal);
    }
    if ((reg(kScale3d) & (kTexelAlpha | kMaskAlpha | kMaskBlends)) == (kTexelAlpha | kMaskAlpha))
        t.keyed |= !(code == k1555 ? t.a : code == k4444 ? t.a >> 4 & 1 : t.a & 1);
    return t;
}

namespace {
template <class T>
T mixedTexels(const T& a, const T& b, unsigned f) {
    T t;
    t.a = blend(a.a, b.a, f);
    for (int i = 0; i < 3; ++i) t.c[i] = blend(a.c[i], b.c[i], f);
    t.keyed = a.keyed || b.keyed;
    return t;
}
unsigned coefficient(int64_t at) { return unsigned(at >> 11) & 31; }  // the high five fraction bits
}  // namespace

// --- the scaler: down between two lines, then across (RRG-G 6-1) ---

Mach64::Texel Mach64::scaled() const {
    const uint32_t control = reg(kScale3d);
    const int64_t w = std::max<int64_t>(reg(kScaleWidth) & 0xFFF, 1), h = std::max<int64_t>(reg(kScaleHeight) & 0xFFF, 1);
    const uint32_t base = reg(kTexture0) & 0xFFFFFF;
    const unsigned pitch = reg(kSYInc) & 0x1FFF;
    const int64_t y = pipe_.down >> 16, y0 = std::clamp<int64_t>(y, 0, h - 1), y1 = std::clamp<int64_t>(y + 1, 0, h - 1);
    const bool replicate = control & kReplicate;
    const unsigned fy = replicate ? 0 : coefficient(pipe_.down);
    auto taps = [&](int64_t at, int64_t step, int64_t last) {
        const int64_t x = at >> 16, x0 = std::clamp<int64_t>(x, 0, last) * step, x1 = std::clamp<int64_t>(x + 1, 0, last) * step;
        const unsigned fx = replicate ? 0 : coefficient(at);
        const Texel a = texelAt(base, pitch, x0, y0);
        if (!fx && !fy) return a;
        const Texel b = texelAt(base, pitch, x1, y0), c = texelAt(base, pitch, x0, y1), d = texelAt(base, pitch, x1, y1);
        Texel t = mixedTexels(mixedTexels(a, c, fy), mixedTexels(b, d, fy), fx);
        if (control & kNearestVisible) t.keyed = a.keyed;
        return t;
    };
    Texel t = taps(pipe_.across, 1, w - 1);
    if ((reg(kPixWidth) >> 28) == kYuyv) {  // u and v have their own accumulator, a pair a step
        const Texel uv = taps(pipe_.chromaAcross, 2, (w - 1) / 2);
        t.c[1] = uv.c[1];
        t.c[2] = uv.c[2];
    }
    return t;
}

// --- textures ---

// draws: false where the filter leaves the pixel to another pass
Mach64::Texel Mach64::textured(bool& draws, int& alpha) const {
    const uint32_t control = reg(kScale3d), sizes = reg(kTextureSize);
    const int largest = int(std::min(sizes >> 4 & 15, kLargestMap)), wide = int(sizes & 15), tall = int(sizes >> 8 & 15);
    const Interpolator &s = pipe_.pixel[Pipe::kS], &t = pipe_.pixel[Pipe::kT];
    auto one = [&](int down, int64_t dx, int64_t dy) {
        const int64_t x = (s.at >> (16 + kLargestMap - unsigned(largest - down))) + dx;
        const int64_t y = (t.at >> (16 + kLargestMap - unsigned(largest - down))) + dy;
        const int w = std::max(wide - down, 0), h = std::max(tall - down, 0);
        return texelAt(reg(kTexture0 + 4 * unsigned(largest - down)) & 0xFFFFFF, 1u << w, x & ((int64_t(1) << w) - 1),
                       y & ((int64_t(1) << h) - 1));
    };
    auto four = [&](int down) {
        const unsigned low = kLargestMap - unsigned(largest - down);
        const unsigned fx = coefficient(s.at >> low), fy = coefficient(t.at >> low);
        const Texel a = one(down, 0, 0);
        Texel r = mixedTexels(mixedTexels(a, one(down, 0, 1), fy), mixedTexels(one(down, 1, 0), one(down, 1, 1), fy), fx);
        if (control & kNearestVisible) r.keyed = a.keyed;
        return r;
    };
    // how far below the largest map the wanted one is, in 32nds: the log of the longest step
    const uint64_t step = uint64_t(std::max({std::llabs(s.dx), std::llabs(t.dx), std::llabs(s.dy), std::llabs(t.dy)}));
    int wanted = -int(32 * kLargestMap);
    if (step) {
        int top = 0;
        while (step >> (top + 1)) ++top;
        wanted = (top - 16) * 32 + int(top >= 5 ? step >> (top - 5) & 31 : step << (5 - top) & 31);
    }
    wanted -= 32 * (int(kLargestMap) - largest);
    const unsigned minify = control >> 26 & 3;
    if (wanted <= 0) {
        if (control & kBilinear) return four(0);
        if (minify == kWithinNearest || minify == kWithinNext) draws = false;
        return one(0, 0, 0);
    }
    if (control & kOneMap) return minify == kWithinNearest ? four(0) : one(0, 0, 0);
    wanted = std::min(wanted, 32 * largest);
    const int nearest = std::min((wanted + 16) >> 5, largest);
    switch (minify) {
        case kNearestMap: return one(nearest, 0, 0);
        case kTwoMaps: {
            const int upper = std::min(wanted >> 5, largest);
            return mixedTexels(one(upper, 0, 0), one(std::min(upper + 1, largest), 0, 0), unsigned(wanted) & 31);
        }
        case kWithinNearest: return four(nearest);
        default: {
            const int away = wanted - 32 * nearest;
            alpha = std::min(std::abs(away) * 8, 255);
            return four(std::clamp(nearest + (away < 0 ? -1 : 1), 0, largest));
        }
    }
}

// --- z: sixteen bits, tested then written ---

bool Mach64::depthPasses(int x, int y) {
    const uint32_t control = reg(kZCntl);
    if (!(control & kDepthOn)) return true;
    const uint32_t where = reg(kZOffPitch);
    const Surface z{(where & 0xFFFFF) * 8, (where >> 22) * 8, 16, false};
    int64_t mine = pipe_.pixel[Pipe::kZ].at >> 12;
    if (control & kDepthFromSource) mine += nextSource() & 0xFFFF;
    mine = std::clamp<int64_t>(mine, 0, 0xFFFF);
    if (!tested(control >> 4 & 7, int(mine), int(fetch(z, x, y)))) return false;
    if (control & kDepthWritten) store(z, x, y, uint32_t(mine), ~0u);
    return true;
}

// --- one pixel through the pipe; false when it is not drawn ---

bool Mach64::pipePixel(int x, int y, uint32_t& v) {
    const uint32_t control = reg(kScale3d);
    const unsigned function = control >> 6 & 3, light = control >> 22 & 3, fogOrBlend = control >> 11 & 3;
    Texel shade;
    for (unsigned i = 0; i < 3; ++i) shade.c[i] = clamped(int(pipe_.pixel[i].at >> 16));
    shade.a = clamped(int(pipe_.pixel[Pipe::kA].at >> 16));
    Texel t = shade;
    int texelAlpha = 255, mapAlpha = -1;
    if (function == kNone) unbuilt("the mach64 3d pipe with no operation");
    if (function == kScaling || function == kTexture) {
        const unsigned code = reg(kPixWidth) >> 28;
        bool draws = true;
        if (control & kFromHost) t = expanded(code, hostData_);
        else t = function == kScaling ? scaled() : textured(draws, mapAlpha);
        if (!draws || t.keyed) return false;
        if (code == kYuyv || code == kAyuv) {
            const int flip = control & kSignedColour ? 0x80 : 0;
            const uint32_t rgb = mach64::toRgb({t.c[0], t.c[1] ^ flip, t.c[2] ^ flip}, !(reg(kPixWidth) & kNeutralRed));
            t.c[0] = int(rgb >> 16 & 0xFF);
            t.c[1] = int(rgb >> 8 & 0xFF);
            t.c[2] = int(rgb & 0xFF);
        }
        // --- the source alpha, then the light ---
        int as = shade.a;
        if (control & kTexelAlpha) {
            texelAlpha = t.a;
            if (!(control & kMaskAlpha)) as = t.a;
            else if (control & kMaskBlends) as = t.a & 1 ? 255 : shade.a;
        }
        if (mapAlpha >= 0) as = mapAlpha;
        if (function == kTexture) {
            if (control & kColourOverride) std::copy(std::begin(shade.c), std::end(shade.c), std::begin(t.c));
            const int cover = control & kMaskAlpha ? as : texelAlpha;
            for (unsigned i = 0; i < 3; ++i) {
                if (light == 1) t.c[i] = times(t.c[i], shade.c[i]);
                else if (light == 2) t.c[i] = clamped(times(t.c[i], cover) + times(shade.c[i], 255 - cover));
            }
            if (light == 2 && fogOrBlend == kAlphaBlend) as = shade.a;
        }
        t.a = as;
    } else if (control & kFromHost) {
        t = expanded(reg(kPixWidth) >> 28, hostData_);
    }
    const uint32_t alphaTest = chip_ == Chip::RagePro ? reg(kAlphaTest) : 0;
    if (alphaTest >> 7 & 1 && (control & kTexelAlpha)) t.a = texelAlpha & 0x80 ? shade.a : 0;
    if ((alphaTest & 1) && !tested(alphaTest >> 4 & 7, alphaTest >> 12 & 1 ? t.a : texelAlpha, int(alphaTest >> 16 & 0xFF)))
        return false;
    // --- with the destination, or the fog's colour in its place ---
    const Surface d = destination();
    const unsigned code = reg(kPixWidth) & 15;
    Texel under;
    if (fogOrBlend == kAlphaBlend) under = expanded(code == kCi8 ? unsigned(k332) : code, fetch(d, x, y));
    else if (fogOrBlend == kFog) under = expanded(code == kCi8 ? unsigned(k332) : code, reg(kFrontColour));
    if (fogOrBlend == kAlphaBlend || fogOrBlend == kFog) {
        auto factor = [&](unsigned which, int other) {
            switch (which) {
                case 0: return 0;
                case 1: return 255;
                case 2: return other;
                case 3: return 255 - other;
                case 4: return t.a;
                case 5: return 255 - t.a;
                default: unbuilt("a reserved mach64 blend"); return 255;
            }
        };
        for (unsigned i = 0; i < 3; ++i) {
            const int s = t.c[i], b = under.c[i];
            const int fs = factor(control >> 16 & 7, b), fd = factor(control >> 19 & 7, s);
            const bool minus = (control & kSignedDestination) && b > 127;
            t.c[i] = clamped(times(s, fs) + (minus ? -times(256 - b, fd) : times(b, fd)));
        }
    }
    if (chip_ == Chip::RagePro) {
        switch (alphaTest >> 8 & 7) {
            case 0: t.a = 0; break;
            case 1: t.a = 255; break;
            case 5: t.a = 255 - t.a; break;
            case 6: t.a = expanded(code, fetch(d, x, y)).a; break;
            case 7: t.a = 255 - expanded(code, fetch(d, x, y)).a; break;
            default: break;
        }
    }
    ++pipePixels_;
    v = packed(x, y, t);
    return true;
}

// --- to the destination's bits: dithered, rounded or cut ---

uint32_t Mach64::packed(int x, int y, const Texel& t) {
    const uint32_t control = reg(kScale3d);
    const unsigned code = reg(kPixWidth) & 15;
    auto narrow = [&](unsigned i, unsigned bits) -> uint32_t {
        const unsigned lost = 8 - bits;
        int v = t.c[i];
        if ((control & (kDither | kRedLimit)) == (kDither | kRedLimit) && i == 0 && bits == 3) v = v * 7 >> 3;
        if (control & kDither) {
            if (control & kTableDither) {
                v += kDitherTable[y & 3][x & 3] << lost >> 4;
            } else {
                v += pipe_.carried[i];
                pipe_.carried[i] = std::min(v, 255) & ((1 << lost) - 1);
            }
        } else if (control & kRound) {
            v += 1 << lost >> 1;
        }
        return uint32_t(std::min(v, 255)) >> lost;
    };
    switch (code) {
        case kCi8: case k332: return narrow(0, 3) << 5 | narrow(1, 3) << 2 | narrow(2, 2);
        case k1555: return uint32_t(t.a >> 7) << 15 | narrow(0, 5) << 10 | narrow(1, 5) << 5 | narrow(2, 5);
        case k565: return narrow(0, 5) << 11 | narrow(1, 6) << 5 | narrow(2, 5);
        case k8888:
            return uint32_t(t.a) << 24 | uint32_t(t.c[0]) << 16 | uint32_t(t.c[1]) << 8 | uint32_t(t.c[2]);
        default: unbuilt("a mach64 3d destination width"); return 0;
    }
}

}  // namespace happymac
