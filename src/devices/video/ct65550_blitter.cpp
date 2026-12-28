// ct65550_blitter.cpp - the 65550's bitblt engine
// references: Chips 65550 Data Sheet rev 1.5 ch. 12 and app. E ("DS")

#include <algorithm>

#include "happymac/devices/video/ct65550.hpp"

namespace happymac {

namespace {
// bits of BR04
constexpr uint32_t kSolid = 1u << 19, kMonoPattern = 1u << 18, kPatternMask = 1u << 17, kCompareEqual = 1u << 16,
                   kCompareOld = 1u << 15, kCompare = 1u << 14, kSourceMask = 1u << 13, kMonoSource = 1u << 12,
                   kFromHost = 1u << 10, kBottomUp = 1u << 9, kRightToLeft = 1u << 8;
constexpr uint32_t kOwnSourceColours = 1u << 27;  // BR03

// a windows raster operation's bit is indexed by pattern, source and destination
bool usesPattern(uint8_t rop) { return ((rop >> 4) ^ rop) & 0x0F; }
bool usesSource(uint8_t rop) { return ((rop >> 2) ^ rop) & 0x33; }
bool usesDestination(uint8_t rop) { return ((rop >> 1) ^ rop) & 0x55; }
uint8_t combined(uint8_t rop, uint8_t p, uint8_t s, uint8_t d) {
    unsigned out = 0;
    for (unsigned i = 0; i < 8; ++i)
        if (rop >> i & 1) out |= (i & 4 ? p : ~p) & (i & 2 ? s : ~s) & (i & 1 ? d : ~d);
    return uint8_t(out);
}
}  // namespace

// a mono line's bits, clipped ones too, up to its alignment
size_t Ct65550::monoStride() const {
    const unsigned pixel = std::min((xr_[0x20] >> 4 & 3) + 1u, 3u);
    const uint32_t m = blit_[kMonoControl];
    const size_t bits = (blit_[kSize] & 0x1FFF) / pixel + (m & 63) + (m >> 8 & 63);
    static constexpr uint8_t kAlign[8] = {1, 1, 1, 8, 16, 32, 64, 1};
    const size_t align = kAlign[m >> 24 & 7];
    return (bits + align - 1) / align * align;
}

size_t Ct65550::hostBytesWanted() const {
    const size_t rows = blit_[kSize] >> 16, width = blit_[kSize] & 0x1FFF;
    size_t bytes;
    if (blit_[kControl] & kMonoSource) bytes = ((blit_[kMonoControl] >> 16 & 63) + monoStride() * rows + 7) / 8;
    else bytes = (blit_[kSource] & 7) + (blit_[kOffsets] & 0x1FFF) * (rows - 1) + width;
    return (bytes + 7) & ~size_t(7);  // whole quadwords
}

void Ct65550::startBlit() {
    host_.clear();
    const uint32_t control = blit_[kControl];
    if (!(blit_[kSize] & 0x1FFF)) return;
    if ((control & kFromHost) && usesSource(uint8_t(control))) {
        wanted_ = hostBytesWanted();
        waiting_ = true;
        return;
    }
    runBlit(nullptr, 0);
}

void Ct65550::hostData(uint32_t v, unsigned bytes) {
    if (!waiting_) return;
    for (unsigned i = 0; i < bytes; ++i) host_.push_back(uint8_t(v >> (8 * i)));
    if (host_.size() < wanted_) return;
    waiting_ = false;
    runBlit(host_.data(), host_.size());
    host_.clear();
}

void Ct65550::runBlit(const uint8_t* host, size_t hostBytes) {
    const uint32_t control = blit_[kControl], mono = blit_[kMonoControl];
    const uint8_t rop = uint8_t(control);
    const unsigned pixel = std::min((xr_[0x20] >> 4 & 3) + 1u, 3u);
    const unsigned rows = blit_[kSize] >> 16, across = (blit_[kSize] & 0x1FFF) / pixel;
    const size_t mask = vram_.size() - 1;
    const bool monoSource = control & kMonoSource, monoPattern = control & kMonoPattern;
    const bool back = control & kRightToLeft, up = control & kBottomUp;
    const bool own = mono & kOwnSourceColours;
    const uint32_t sourceBack = blit_[own ? kSourceBack : kBackColour], sourceFront = blit_[own ? kSourceFront : kFrontColour];
    const bool pattern = usesPattern(rop), source = usesSource(rop) || (monoSource && (control & kSourceMask));
    const bool compare = control & kCompare;
    const int64_t pitch = blit_[kOffsets] >> 16, sourcePitch = blit_[kOffsets] & 0x1FFF;
    const size_t patternRow = pixel == 3 ? 32 : 8 * pixel, stride = monoSource ? monoStride() : 0;
    const auto sourceByte = [&](size_t i) -> uint8_t { return host ? (i < hostBytes ? host[i] : 0) : vram_[i & mask]; };

    for (unsigned y = 0; y < rows; ++y) {
        const int64_t line = blit_[kDestination] + (up ? -pitch : pitch) * int64_t(y);
        const int64_t from = (host ? blit_[kSource] & 7 : blit_[kSource]) + (up ? -sourcePitch : sourcePitch) * int64_t(y);
        const unsigned py = ((control >> 20 & 7) + (up ? 8 - (y & 7) : y)) & 7;
        const size_t bits = (host ? 0 : size_t(blit_[kSource]) * 8) + (mono >> 16 & 63) + stride * y + (mono & 63);
        for (unsigned n = 0; n < across; ++n) {
            // from the right the address is the line's last byte
            const int64_t step = back ? -int64_t(n + 1) * pixel + 1 : int64_t(n) * pixel;
            const size_t to = size_t(line + step), sat = size_t(from + step);
            bool write = true;
            uint32_t s = 0, p = 0;
            if (source) {
                if (monoSource) {
                    const size_t at = bits + n;
                    const bool on = sourceByte(at / 8) >> (7 - at % 8) & 1;
                    s = on ? sourceFront : sourceBack;
                    if (!on && (control & kSourceMask)) write = false;
                } else {
                    for (unsigned i = 0; i < pixel; ++i) s |= uint32_t(sourceByte(sat + i)) << (8 * i);
                }
            }
            if (pattern || (monoPattern && (control & kPatternMask))) {
                // the pattern sits still across the screen: its column is the address's
                const unsigned px = unsigned((to & mask) / pixel) & 7;
                if (monoPattern) {
                    const bool on = !(control & kSolid) && (vram_[(blit_[kPattern] + py) & mask] >> (7 - px) & 1);
                    p = on ? blit_[kFrontColour] : blit_[kBackColour];
                    if (!on && (control & kPatternMask)) write = false;
                } else {
                    const size_t at = blit_[kPattern] + py * patternRow + px * pixel;
                    for (unsigned i = 0; i < pixel; ++i) p |= uint32_t(vram_[(at + i) & mask]) << (8 * i);
                }
            }
            if (!write) continue;
            uint8_t result[3];
            bool same = true;
            for (unsigned i = 0; i < pixel; ++i) {
                const uint8_t old = vram_[(to + i) & mask];
                const uint8_t pb = uint8_t(p >> (8 * i)), sb = uint8_t(s >> (8 * i));
                result[i] = rop == 0xCC ? sb : rop == 0xF0 ? pb : combined(rop, pb, sb, old);
                same &= (control & kCompareOld ? old : result[i]) == uint8_t(sourceBack >> (8 * i));
            }
            if (compare && same != bool(control & kCompareEqual)) continue;
            for (unsigned i = 0; i < pixel; ++i) vram_[(to + i) & mask] = result[i];
        }
    }
    // a quadword a memory clock for each stream; the data sheet gives no rate
    const double mclk = xr_[0xCE] & 0x80 ? kReferenceHz / (xr_[0xCE] & 1 ? 1 : 4) * 4 * ((xr_[0xCC] & 0x7F) + 2) /
                                               ((xr_[0xCD] & 0x7F) + 2) / (1u << std::min(xr_[0xCE] >> 4 & 7, 5))
                                         : 25'175'000.0;
    const unsigned streams = 1 + (source && !host) + (usesDestination(rop) || compare);
    const double clocks = double(rows) * ((size_t(across) * pixel + 7) / 8 + 1) * streams;
    if (rate_ > 0) busyUntil_ = now() + Tick(clocks / mclk * rate_);
}

}  // namespace happymac
