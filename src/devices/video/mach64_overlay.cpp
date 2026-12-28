// mach64_overlay.cpp - the 3D RAGE II's video overlay: a scaled picture laid over the screen by colour keys
// references: ATI mach64 Register Reference Guide, ATI-264VT and 3D RAGE, RRG-G02700 ("RRG-G"), 5-1 to 5-30;
//             RAGE PRO and Derivatives Programmer's Guide ("RPG") 8.4, 8.5, 8.8

#include <algorithm>

#include "happymac/devices/video/mach64.hpp"
#include "mach64_colour.hpp"

namespace happymac {

namespace {
constexpr unsigned block1(unsigned dword) { return Mach64::kBlock1 + 4 * dword; }
constexpr unsigned kStart = block1(0x00), kEnd = block1(0x01), kVideoKey = block1(0x02), kVideoKeyMask = block1(0x03),
                   kGraphicsKey = block1(0x04), kGraphicsKeyMask = block1(0x05), kKeyControl = block1(0x06),
                   kIncrements = block1(0x08), kScaleControl = block1(0x09), kSourceSize = block1(0x0A),
                   kVideoFormat = block1(0x12), kOffset0 = block1(0x20),
                   kPitch0 = block1(0x23), kOffset1 = block1(0x26), kPitch1 = block1(0x29);
// after the VT the scaler has its own buffers, and one pitch serves it and the capture (ATI's Mac OS driver)
constexpr unsigned kScalerOffset0 = block1(0x0D), kScalerOffset1 = block1(0x0E), kScalerPitch = block1(0x0F);
// --- OVERLAY_SCALE_CNTL ---
constexpr uint32_t kExpand = 1u << 0, kWarmRed = 1u << 1, kNoBlendAcross = 1u << 2, kNoBlendDown = 1u << 3,
                   kSignedColour = 1u << 4,
                   kOverlayOn = 1u << 30, kScalerOn = 1u << 31;
enum Format : unsigned { kRgb555 = 3, kRgb565 = 4, kRgb8888 = 6, kVyuy = 11, kYvyu = 12 };
using mach64::blend;
using mach64::toRgb;
}  // namespace

// the window's pixels, where the keys let the video through
void Mach64::overlay(std::vector<uint32_t>& rgb, unsigned w, unsigned h) const {
    const uint32_t control = reg(kScaleControl);
    if ((control & (kOverlayOn | kScalerOn)) != (kOverlayOn | kScalerOn)) return;
    const unsigned left = reg(kStart) >> 16 & 0x7FF, top = reg(kStart) & 0x7FF;
    const unsigned right = std::min(reg(kEnd) >> 16 & 0x7FF, w - 1), bottom = std::min(reg(kEnd) & 0x7FF, h - 1);
    const unsigned format = reg(kVideoFormat) >> 16 & 15;
    const bool yuv = format == kVyuy || format == kYvyu;
    if (!yuv && format != kRgb555 && format != kRgb565 && format != kRgb8888) {
        unbuilt("a mach64 overlay pixel format");
        return;
    }
    const bool second = scalerSecond();
    const bool old = chip_ == Chip::Vt;
    const unsigned offset = second ? old ? kOffset1 : kScalerOffset1 : old ? kOffset0 : kScalerOffset0;
    const size_t base = reg(offset) & 0xFFFFF8, size = vram_.size();
    const size_t row = size_t(reg(old ? second ? kPitch1 : kPitch0 : kScalerPitch) & 0xFFF) * (format == kRgb8888 ? 4 : 2);
    const unsigned sourceWidth = reg(kSourceSize) >> 16 & 0x3FF, sourceHeight = reg(kSourceSize) & 0x3FF;
    if (!sourceWidth || !sourceHeight) return;
    const uint32_t down = reg(kIncrements) & 0xFFFF, across = reg(kIncrements) >> 16;
    auto byte = [&](unsigned x, unsigned y, unsigned b) { return int(vram_[(base + y * row + x + b) % size]); };
    const int flip = gt() && (control & kSignedColour) ? 0x80 : 0;
    // the last line and pixel repeat past the source's end
    auto luma = [&](unsigned x, unsigned y) {
        x = std::min(x, sourceWidth - 1);
        return byte(2 * x, y, format == kVyuy ? 0 : 1);
    };
    // a pair's u or v, the ones between halfway to the next (RPG 8.8.2)
    auto chroma = [&](unsigned x, unsigned y, unsigned which) {
        x = std::min(x, sourceWidth - 1);
        const unsigned pair = x / 2, next = std::min(pair + 1, (sourceWidth - 1) / 2);
        const unsigned at = which * 2 + (format == kVyuy ? 1 : 0);
        const int here = byte(4 * pair, y, at) ^ flip;
        return x & 1 ? (here + (byte(4 * next, y, at) ^ flip)) >> 1 : here;
    };
    const bool acrossBlends = yuv && !(control & kNoBlendAcross), downBlends = yuv && !(control & kNoBlendDown);
    auto video = [&](unsigned x, unsigned y) -> uint32_t {
        const uint32_t ax = x * across, ay = y * down;
        const unsigned sx = std::min(ax >> 12, sourceWidth - 1), sy = std::min(ay >> 12, sourceHeight - 1);
        if (!yuv) {
            const unsigned lanes = format == kRgb8888 ? 4 : 2;
            const unsigned lo = unsigned(byte(lanes * sx, sy, 0)) | unsigned(byte(lanes * sx, sy, 1)) << 8;
            if (format == kRgb8888) return uint32_t(byte(lanes * sx, sy, 2)) << 16 | lo;
            const unsigned r = format == kRgb565 ? lo >> 11 : lo >> 10 & 31, b = lo & 31;
            const unsigned g = format == kRgb565 ? lo >> 5 & 63 : (lo >> 5 & 31) << 1;
            const bool full = control & kExpand;
            return uint32_t(r << 3 | (full ? r >> 2 : 0)) << 16 | uint32_t(g << 2 | (full ? g >> 4 : 0)) << 8 |
                   uint32_t(b << 3 | (full ? b >> 2 : 0));
        }
        // the high five fraction bits; none once whole lines or pixels are skipped (RPG 8.4.4)
        const unsigned h5 = acrossBlends && across < 0x2000 ? ax >> 7 & 31 : 0;
        const unsigned v5 = downBlends && down < 0x2000 ? ay >> 7 & 31 : 0;
        const unsigned below = std::min(sy + 1, sourceHeight - 1);
        auto taps = [&](auto&& sample) {
            const int here = blend(sample(sx, sy), sample(sx, below), v5);
            return h5 ? blend(here, blend(sample(sx + 1, sy), sample(sx + 1, below), v5), h5) : here;
        };
        return toRgb({taps(luma), taps([&](unsigned a, unsigned b) { return chroma(a, b, 0); }),
                      taps([&](unsigned a, unsigned b) { return chroma(a, b, 1); })},
                     control & kWarmRed);
    };
    // --- the keys (RRG-G 5-3) ---
    const uint32_t key = reg(kKeyControl);
    auto compared = [](unsigned function, uint32_t colour, uint32_t wanted, uint32_t mask) {
        switch (function) {
            case 1: return true;
            case 4: return (colour & mask) != (wanted & mask);
            case 5: return (colour & mask) == (wanted & mask);
            default: return false;
        }
    };
    const unsigned mix = key >> 8 & 15, screenBits = bitsPerPixel();
    const Surface screen{(reg(kCrtcOffPitch) & 0xFFFFF) * 8, (reg(kCrtcOffPitch) >> 22) * 8, screenBits, false};
    for (unsigned y = top; y <= bottom; ++y)
        for (unsigned x = left; x <= right; ++x) {
            const uint32_t v = video(x - left, y - top);
            const bool g = compared(key >> 4 & 7, fetch(screen, x, y), reg(kGraphicsKey), reg(kGraphicsKeyMask));
            const bool c = compared(key & 7, v, reg(kVideoKey), reg(kVideoKeyMask));
            bool shows = false;
            switch (mix) {
                case 0x0: shows = g; break;
                // the VT's "always graphics"; ATI's driver for the RAGE II has both keys here, $155 on and $110 off
                case 0x1: shows = chip_ != Chip::Vt && g && c; break;
                case 0x2: shows = true; break;
                case 0x3: shows = !g; break;
                case 0x4: shows = !c; break;
                case 0x5: shows = c != g; break;
                case 0x6: shows = !g != c; break;
                case 0x7: shows = c; break;
                case 0x8: shows = !g || !c; break;
                case 0x9: shows = g || !c; break;
                case 0xA: shows = !g || c; break;
                case 0xB: shows = g || c; break;
                case 0xC: shows = g && c; break;
                case 0xD: shows = !g && c; break;
                case 0xE: shows = g && !c; break;
                default: shows = !g && !c; break;
            }
            if (shows) rgb[size_t(y) * w + x] = v;
        }
}

}  // namespace happymac
