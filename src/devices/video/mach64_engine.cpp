// mach64_engine.cpp - ati's 88800gx: the drawing engine
// references: mach64 Programmer's Guide PRG888GX0-01 ch. 2, 4 ("PRG"); RAGE PRO and Derivatives Programmer's
//             Guide ch. 6 ("RPG"); mach64 Register Reference Guide RRG-S00700-05 ("RRG")

#include <algorithm>
#include <cstring>

#include "happymac/devices/video/mach64.hpp"

namespace happymac {

namespace {
// DP_PIX_WIDTH's codes; from the eighth the 3d rage's (RRG-G 4-91)
constexpr unsigned kWidths[16] = {1, 4, 8, 16, 16, 24, 32, 8, 8, 0, 0, 16, 0, 0, 32, 16};
// --- DST_CNTL ---
constexpr uint32_t kXForward = 1u << 0, kYForward = 1u << 1, kYMajor = 1u << 2, kXTile = 1u << 3, kYTile = 1u << 4,
                   kLastPixel = 1u << 5, kPolygon = 1u << 6, kRotate24 = 1u << 7, kZeroNegative = 1u << 11,
                   kRightEdgeOff = 1u << 12, kTrailForward = 1u << 13, kFillForward = 1u << 14,
                   kTrailZeroNegative = 1u << 15;
constexpr uint32_t kTrapezoid = 1u << 15;  // in the length registers
// --- SRC_CNTL ---
constexpr uint32_t kPatternBlit = 1u << 0, kRotatedBlit = 1u << 1, kLinearBlit = 1u << 2, kByteAlign = 1u << 3,
                   kLineXForward = 1u << 4;
// --- PAT_CNTL ---
constexpr uint32_t kMono8x8 = 1u << 0, kColour4x2 = 1u << 1, kColour8x1 = 1u << 2;
enum Source : unsigned { kBack = 0, kFront = 1, kHost = 2, kBlit = 3, kPattern = 4, kPipe = 5 };
enum MonoSource : unsigned { kAlways = 0, kMonoPattern = 1, kMonoHost = 2, kMonoBlit = 3 };
constexpr uint32_t kPipeFromHost = 1u << 31;  // in SCALE_3D_CNTL
constexpr unsigned kMixSource = 7, kMixAverage = 0x17;
constexpr uint32_t kInitiateOff = 1u << 31;

int signedField(uint32_t v, unsigned bits) { return int32_t(v << (32 - bits)) >> (32 - bits); }
uint32_t swapHalves(uint32_t v) { return (v >> 8 & 0x00FF00FF) | (v & 0x00FF00FF) << 8; }
}  // namespace

// --- registers: composites land in the ones they name (RRG ch. 3) ---

void Mach64::engineWrite(unsigned r, uint32_t v) {
    // a drawing short of host data ends at once when the queue moves on (RPG 6.2.2.3)
    if (op_.active) {
        hostLeft_ = 0;
        op_.active = false;
        finish();
    }
    if (r == kDstYX3d && gt()) r = kDstYX;  // its second address on the 3d rage (RRG-G 4-58)
    switch (r) {
        case kDstYX:
            at(kDstY) = v & 0x7FFF;
            at(kDstX) = v >> 16 & 0x1FFF;
            return;
        case kDstWidth:
            at(kDstWidth) = at(kBresLength) = v & 0x1FFF;
            if (gt() && (v & kTrapezoid)) startTrapezoid();
            else if (!(v & kInitiateOff)) startRectangle();
            return;
        case kDstHeight: at(kDstHeight) = v & 0x7FFF; return;
        case kDstHeightWidth:
            at(kDstHeight) = v & 0x7FFF;
            at(kDstWidth) = at(kBresLength) = v >> 16 & 0x1FFF;
            startRectangle();
            return;
        case kDstXWidth:
            at(kDstX) = v & 0x1FFF;
            at(kDstWidth) = at(kBresLength) = v >> 16 & 0x1FFF;
            startRectangle();
            return;
        case kLeadLength:
            if (!gt()) {
                at(r) = v;
                return;
            }
            [[fallthrough]];
        case kBresLength:
            if (gt() && !((v & kTrapezoid) && !(v & kInitiateOff))) at(kDstHeight) = v >> 16 & 0x1FFF;
            if (gt() && (v & kTrapezoid)) {
                at(kBresLength) = at(kDstWidth) = v & 0x7FFF;
                startTrapezoid();
                return;
            }
            at(kBresLength) = at(kDstWidth) = v & 0x7FFF;
            if (!(v & kInitiateOff)) startLineDraw();
            return;
        case kSrcYX:
            at(kSrcY) = v & 0x7FFF;
            at(kSrcX) = v >> 16 & 0x1FFF;
            return;
        case kSrcHeight1Width1:
            at(kSrcHeight1) = v & 0x7FFF;
            at(kSrcWidth1) = v >> 16 & 0x1FFF;
            return;
        case kSrcYXStart:
            at(kSrcYStart) = v & 0x7FFF;
            at(kSrcXStart) = v >> 16 & 0x1FFF;
            return;
        case kSrcHeight2Width2:
            at(kSrcHeight2) = v & 0x7FFF;
            at(kSrcWidth2) = v >> 16 & 0x1FFF;
            return;
        case kScLeftRight:
            at(kScLeft) = v & 0x1FFF;
            at(kScRight) = v >> 16 & 0x1FFF;
            return;
        case kScTopBottom:
            at(kScTop) = v & 0x7FFF;
            at(kScBottom) = v >> 16 & 0x7FFF;
            return;
        case kTrajectory:
            at(r) = v;
            at(kDstCntl) = v & 0xFFFF;
            at(kSrcCntl) = v >> 16 & 0x1F;
            at(kPatternCntl) = v >> 24 & 7;
            at(kHostCntl) = v >> 28 & 3;
            return;
        case kContextLoad: loadContexts(v); return;
        // one register with two names each (RRG-G 6-2)
        case kScaleXInc: case kRed: at(kScaleXInc) = at(kRed) = v; return;
        case kScaleYInc: case kGreen: at(kScaleYInc) = at(kGreen) = v; return;
        case kScalePitch: case kSYInc: at(kScalePitch) = at(kSYInc) = v; return;
        case kFifoStat: case kGuiStat: return;
        default: at(r) = v; return;
    }
}

// --- contexts: 64 longs counted down from the top of memory (PRG 2-47) ---

void Mach64::loadContexts(uint32_t v) {
    static constexpr uint16_t kLayout[29] = {
        kContextMask, 0, kDstOffPitch, kDstYX, kDstHeight, kBresErr, kBresInc, kBresDec, kSrcOffPitch, kSrcYX,
        kSrcHeight1Width1, kSrcYXStart, kSrcHeight2Width2, kPattern0, kPattern1, kScLeftRight, kScTopBottom,
        kBackColour, kFrontColour, kWriteMask, kChainMask, kPixWidth, kMix, kSource, kCompareColour, kCompareMask,
        kCompareCntl, kTrajectory, kContextLoad,
    };
    static constexpr unsigned kChainLimit = 4096;  // an endless chain is a guest's own hang
    for (unsigned n = 0;; ++n) {
        at(kContextLoad) = v;
        const unsigned command = v >> 16 & 3;
        if ((v & kInitiateOff) || !command) return;
        if (n == kChainLimit) return unbuilt("a mach64 context chain without an end");
        const size_t top = usableVram(), below = (size_t(v & 0x7FFF) + 1) * 256;
        if (below > top) return;
        const uint8_t* p = &vram_[top - below];
        auto entry = [p](unsigned i) {
            return uint32_t(p[4 * i]) | uint32_t(p[4 * i + 1]) << 8 | uint32_t(p[4 * i + 2]) << 16 |
                   uint32_t(p[4 * i + 3]) << 24;
        };
        const uint32_t mask = entry(0);
        at(kContextMask) = mask;
        for (unsigned i = 2; i < 28; ++i) {
            if (!(mask >> i & 1)) continue;
            if (i == 4) {
                at(kDstHeight) = entry(i) & 0x7FFF;
                at(kDstWidth) = at(kBresLength) = entry(i) >> 16 & 0x7FFF;
            } else {
                engineWrite(kLayout[i], entry(i));
            }
        }
        charge(32);
        v = entry(28);
        if (command == 2) startRectangle();
        else if (command == 3) startLineDraw();
    }
}

// --- time: the engine's memory cycles ---

void Mach64::charge(uint64_t clocks) {
    if (!scheduler_) return;
    busyUntil_ = std::max(busyUntil_, scheduler_->now()) + Tick(double(clocks) * engineClock_);
}
unsigned Mach64::fifoFilled() const { return unsigned(fifo_.size()); }

// --- memory ---

unsigned Mach64::pixelBits(unsigned code) const { return kWidths[code & (gt() ? 15 : 7)]; }

Mach64::Surface Mach64::destination() const {
    const uint32_t v = reg(kDstOffPitch), p = reg(kPixWidth);
    return {(v & 0xFFFFF) * 8, (v >> 22) * 8, pixelBits(p), (p >> 24 & 1) != 0};
}
Mach64::Surface Mach64::source() const {
    const uint32_t v = reg(kSrcOffPitch), p = reg(kPixWidth);
    return {(v & 0xFFFFF) * 8, (v >> 22) * 8, pixelBits(p >> 8), (p >> 24 & 1) != 0};
}

uint32_t Mach64::fetch(const Surface& s, int64_t x, int64_t y) const {
    const int64_t bit = (y * int64_t(s.pitch) + x) * s.bits;
    const uint64_t a = uint64_t(int64_t(s.base) + (bit >> 3));
    const size_t n = vram_.size();
    if (s.bits < 8) {
        const unsigned at = unsigned(bit & 7);
        return vram_[a % n] >> (s.lowFirst ? at : 8 - s.bits - at) & ((1u << s.bits) - 1);
    }
    uint32_t v = 0;
    for (unsigned i = 0; i < s.bits / 8; ++i) v |= uint32_t(vram_[(a + i) % n]) << (8 * i);
    return v;
}

// mask: the write mask, which lies on memory's longs
void Mach64::store(const Surface& s, int64_t x, int64_t y, uint32_t v, uint32_t mask) {
    const int64_t bit = (y * int64_t(s.pitch) + x) * s.bits;
    const uint64_t a = uint64_t(int64_t(s.base) + (bit >> 3));
    const size_t n = vram_.size();
    if (s.bits < 8) {
        const unsigned at = unsigned(bit & 7), shift = s.lowFirst ? at : 8 - s.bits - at;
        const uint8_t m = uint8_t(((1u << s.bits) - 1) << shift) & uint8_t(mask >> (8 * (a & 3)));
        uint8_t& b = vram_[a % n];
        b = uint8_t((b & ~m) | ((v << shift) & m));
        return;
    }
    for (unsigned i = 0; i < s.bits / 8; ++i) {
        const uint8_t m = uint8_t(mask >> (8 * ((a + i) & 3)));
        uint8_t& b = vram_[(a + i) % n];
        b = uint8_t((b & ~m) | (uint8_t(v >> (8 * i)) & m));
    }
}

// --- starting ---

void Mach64::startRectangle() {
    const uint32_t c = reg(kDstCntl);
    Drawing d;
    d.active = true;
    d.xForward = c & kXForward;
    d.yForward = c & kYForward;
    d.width = int(reg(kDstWidth));
    d.height = int(reg(kDstHeight));
    d.startX = signedField(reg(kDstX), 13);
    d.startY = signedField(reg(kDstY), 15);
    op_ = d;
    hostLeft_ = 0;
    scissorFlags_ = 0;
    op_.sourceX = signedField(reg(kSrcX), 13);
    op_.sourceY = signedField(reg(kSrcY), 15);
    op_.sourceLeftX = int(reg(kSrcWidth1));
    op_.sourceLeftY = int(reg(kSrcHeight1));
    if (!op_.width || !op_.height) {
        op_.active = false;
        return;
    }
    // the colour goes to the sgram's own register, for a block write to come: no pixel changes
    if (gt() && (reg(kSrcCntl) & kSgramMode) == kSgramColour) {
        op_.active = false;
        charge(1);
        finish();
        return;
    }
    beginPipe();
    if (!op_.pipe && drawFast()) {
        op_.active = false;
        finish();
        return;
    }
    draw();
}

void Mach64::startLineDraw() {
    Drawing d;
    d.active = d.line = true;
    d.startX = d.atX = signedField(reg(kDstX), 13);
    d.startY = d.atY = signedField(reg(kDstY), 15);
    d.left = int(reg(kBresLength));
    d.error = signedField(reg(kBresErr), 18);
    op_ = d;
    hostLeft_ = 0;
    scissorFlags_ = 0;
    op_.sourceX = signedField(reg(kSrcX), 13);
    op_.sourceY = signedField(reg(kSrcY), 15);
    op_.sourceLeftX = int(reg(kSrcWidth1));
    op_.sourceLeftY = int(reg(kSrcHeight1));
    if (!op_.left) {
        op_.active = false;
        return;
    }
    beginPipe();
    draw();
}

// the leading edge is the line engine's, the trailing one a second's (RRG-G 4-41)
void Mach64::startTrapezoid() {
    Drawing d;
    ++trapezoids_;
    d.active = d.trapezoid = true;
    d.startX = d.atX = signedField(reg(kDstX), 13);
    d.startY = d.atY = signedField(reg(kDstY), 15);
    d.left = int(reg(kBresLength));
    d.error = signedField(reg(kBresErr), 18);
    d.trailX = signedField(reg(kDstHeight), 13);
    d.trailError = signedField(reg(kTrailErr), 18);
    d.xForward = reg(kDstCntl) & kFillForward;
    d.yForward = reg(kDstCntl) & kYForward;
    op_ = d;
    hostLeft_ = 0;
    scissorFlags_ = 0;
    op_.sourceX = signedField(reg(kSrcX), 13);
    op_.sourceY = signedField(reg(kSrcY), 15);
    op_.sourceLeftX = int(reg(kSrcWidth1));
    op_.sourceLeftY = int(reg(kSrcHeight1));
    if (!op_.left) {
        op_.active = false;
        return;
    }
    beginPipe();
    draw();
}

// spans from the leading edge's pixel up to the trailing edge's, that one left out: ATI's
// driver moves both a pixel left to fill leftwards. false when short of host data
bool Mach64::drawTrapezoid() {
    const uint32_t c = reg(kDstCntl);
    auto walk = [](int& error, int inc, bool zeroNegative, auto&& step) {
        // an edge moves while its error is positive; a guest's zero step must still end
        for (unsigned n = 0; n < 8192 && (error > 0 || (error == 0 && !zeroNegative)); ++n) {
            step();
            error += inc;
        }
    };
    while (op_.left) {
        if (!op_.inSpan) {
            walk(op_.error, signedField(reg(kBresDec), 18), c & kZeroNegative, [&] {
                op_.atX += c & kXForward ? 1 : -1;
                for (auto& i : pipe_.edge) i.stepX(true);
            });
            walk(op_.trailError, signedField(reg(kTrailDec), 18), c & kTrailZeroNegative,
                 [&] { op_.trailX += c & kTrailForward ? 1 : -1; });
            op_.spanX = op_.atX;
            op_.inSpan = true;
            pipeStartSpan();
        }
        while (op_.xForward ? op_.spanX < op_.trailX : op_.spanX > op_.trailX) {
            if (!drawPixel(op_.spanX, op_.atY)) return false;
            pipeStepX(op_.xForward == bool(c & kXForward));
            op_.spanX += op_.xForward ? 1 : -1;
            ++op_.pixels;
        }
        op_.inSpan = false;
        op_.atY += op_.yForward ? 1 : -1;
        pipeNextRow();
        sourceNextRow();
        op_.error += signedField(reg(kBresInc), 18);
        op_.trailError += signedField(reg(kTrailInc), 18);
        --op_.left;
    }
    return true;
}

// where the drawing leaves the destination (RPG 6.2.4)
void Mach64::finish() {
    const uint32_t c = reg(kDstCntl);
    if (op_.pipe) endPipe();
    if (op_.line || op_.trapezoid) {
        at(kDstX) = uint32_t(op_.atX) & 0x1FFF;
        at(kDstY) = uint32_t(op_.atY) & 0x7FFF;
        at(kBresErr) = uint32_t(op_.error) & 0x3FFFF;
        if (op_.trapezoid) {
            at(kDstHeight) = uint32_t(op_.trailX) & 0x1FFF;
            at(kTrailErr) = uint32_t(op_.trailError) & 0x3FFFF;
        }
    } else {
        if (c & kXTile) at(kDstX) = uint32_t(op_.startX + (op_.xForward ? op_.width : -op_.width)) & 0x1FFF;
        if (c & kYTile) at(kDstY) = uint32_t(op_.startY + (op_.yForward ? op_.height : -op_.height)) & 0x7FFF;
    }
}

// --- whole rows at once, where that is the same drawing ---

bool Mach64::drawFast() {
    const uint32_t c = reg(kDstCntl), s = reg(kSource);
    const Surface d = destination();
    if (d.bits < 8 || (c & (kPolygon | kRotate24)) || (s >> 16 & 3) != kAlways || (reg(kMix) >> 16 & 31) != kMixSource ||
        (reg(kCompareCntl) & 7) || reg(kWriteMask) != ~0u)
        return false;
    const unsigned from = s >> 8 & 7;
    const unsigned bytes = d.bits / 8;
    // the pixels inside the scissors
    int left = op_.xForward ? op_.startX : op_.startX - op_.width + 1, right = left + op_.width - 1;
    int top = op_.yForward ? op_.startY : op_.startY - op_.height + 1, bottom = top + op_.height - 1;
    const int fullLeft = left, fullTop = top;
    const int scLeft = signedField(reg(kScLeft), 13), scRight = signedField(reg(kScRight), 13);
    const int scTop = signedField(reg(kScTop), 15), scBottom = signedField(reg(kScBottom), 15);
    const uint32_t flags = (left < scLeft ? 0x10u : 0) | (right > scRight ? 0x20u : 0) | (top < scTop ? 0x40u : 0) |
                           (bottom > scBottom ? 0x80u : 0);
    left = std::max(left, scLeft);
    right = std::min(right, scRight);
    top = std::max(top, scTop);
    bottom = std::min(bottom, scBottom);
    const int64_t size = int64_t(vram_.size());
    auto offset = [](const Surface& f, int x, int y) {
        return int64_t(f.base) + (int64_t(y) * int64_t(f.pitch) + x) * int64_t(f.bits / 8);
    };
    const bool any = left <= right && top <= bottom;
    if (any && (offset(d, left, top) < 0 || offset(d, right, bottom) + bytes > size)) return false;
    const size_t count = any ? size_t(right - left + 1) : 0;
    const uint64_t rowClocks = 8 + (uint64_t(op_.width) * bytes + 7) / 8 * 2;
    if (from == kFront || from == kBack) {
        const uint32_t v = reg(from == kFront ? kFrontColour : kBackColour);
        for (int y = top; any && y <= bottom; ++y) {
            uint8_t* p = &vram_[size_t(offset(d, left, y))];
            if (bytes == 1) std::memset(p, int(v & 0xFF), count);
            else
                for (size_t i = 0; i < count; ++i)
                    for (unsigned b = 0; b < bytes; ++b) p[i * bytes + b] = uint8_t(v >> (8 * b));
        }
        // a block write fills four longs' worth a cycle (GEN_TEST_CNTL bit 9)
        const bool block = (reg(kGenTestCntl) & 0x200) || (gt() && (reg(kSrcCntl) & kSgramMode) == kSgramBlock);
        charge(uint64_t(op_.height) * (block ? 8 + (uint64_t(op_.width) * bytes + 31) / 32 * 2 : rowClocks));
    } else if (from == kBlit) {
        const Surface f = source();
        if (f.bits != d.bits || (reg(kSrcCntl) & (kPatternBlit | kRotatedBlit | kLinearBlit)) ||
            int(reg(kSrcWidth1)) != op_.width)
            return false;
        const int sx = (op_.xForward ? op_.sourceX : op_.sourceX - op_.width + 1) + (left - fullLeft);
        const int sy = (op_.yForward ? op_.sourceY : op_.sourceY - op_.height + 1) + (top - fullTop);
        const int rows = bottom - top;
        if (any && (offset(f, sx, sy) < 0 || offset(f, sx + int(count) - 1, sy + rows) + bytes > size)) return false;
        for (int i = 0; any && i <= rows; ++i) {
            const int k = op_.yForward ? i : rows - i;
            const int64_t to = offset(d, left, top + k), in = offset(f, sx, sy + k), n = int64_t(count * bytes);
            if (to != in && to < in + n && in < to + n && (to > in) == op_.xForward) return false;
        }
        for (int i = 0; any && i <= rows; ++i) {
            const int k = op_.yForward ? i : rows - i;
            std::memmove(&vram_[size_t(offset(d, left, top + k))], &vram_[size_t(offset(f, sx, sy + k))],
                         count * bytes);
        }
        charge(uint64_t(op_.height) * 2 * rowClocks);
    } else {
        return false;
    }
    scissorFlags_ = flags;
    return true;
}

// --- pixel by pixel, until done or short of host data ---

void Mach64::draw() {
    const uint32_t c = reg(kDstCntl), s = reg(kSource);
    const unsigned mono = s >> 16 & 3;
    op_.needHost = mono == kMonoHost || (s >> 8 & 7) == kHost || (s & 7) == kHost ||
                   (op_.pipe && (reg(kScale3d) & kPipeFromHost));
    if (op_.trapezoid) {
        if (!drawTrapezoid()) return;
        charge(uint64_t(reg(kBresLength)) * 8 + op_.pixels * 3);
    } else if (op_.line) {
        const bool xUp = c & kXForward, yUp = c & kYForward, yMajor = c & kYMajor, polygon = c & kPolygon;
        bool rowDrawn = false;
        while (op_.left) {
            const bool last = op_.left == 1;
            // a polygon's edge: one pixel a line, none for the last row's end
            const bool wanted = (!last || (c & kLastPixel)) && !(polygon && !yMajor && rowDrawn);
            if (wanted && !drawPixel(op_.atX, op_.atY)) return;
            rowDrawn = true;
            ++op_.pixels;
            if (last) break;
            --op_.left;
            const bool axial = op_.error < 0 || (op_.error == 0 && (c & kZeroNegative));
            if (yMajor || !axial) {
                op_.atY += yUp ? 1 : -1;
                rowDrawn = false;
                if (op_.pipe) pipeNextRow();
            }
            if (!yMajor || !axial) {
                op_.atX += xUp ? 1 : -1;
                if (op_.pipe)
                    for (auto& i : pipe_.edge) i.stepX(true);
            }
            if (op_.pipe) pipeStartSpan();
            op_.error += axial ? signedField(reg(kBresInc), 18) : signedField(reg(kBresDec), 18);
        }
        charge(8 + op_.pixels * 4);
    } else {
        const unsigned bits = std::max(8u, destination().bits);
        while (op_.y < op_.height) {
            while (op_.x < op_.width) {
                if (!drawPixel(op_.startX + (op_.xForward ? op_.x : -op_.x),
                               op_.startY + (op_.yForward ? op_.y : -op_.y)))
                    return;
                if (op_.pipe) pipeStepX(true);
                ++op_.x;
            }
            op_.x = 0;
            ++op_.y;
            op_.polygonInside = false;
            if (op_.pipe) {
                pipeNextRow();
                pipeStartSpan();
            }
            sourceNextRow();
            if (reg(kHostCntl) & 1) hostLeft_ &= ~7u;
        }
        charge(uint64_t(op_.height) * (8 + (uint64_t(op_.width) * bits / 8 + 7) / 8 * 3));
    }
    op_.active = false;
    hostLeft_ = 0;
    finish();
}

// where a byte falls in the six-long cycle of packed 24-bit pixels (PRG 4-7)
unsigned Mach64::rotation(int x) const {
    const int longs = (x >> 2) - (op_.startX >> 2) + int(reg(kDstCntl) >> 8 & 7);
    return unsigned(((longs % 6) + 6) % 6 * 4 + (x & 3));
}

// false when it needs host data that has not come
bool Mach64::drawPixel(int x, int y) {
    const uint32_t c = reg(kDstCntl), s = reg(kSource), order = reg(kPixWidth) >> 24 & 1;
    const unsigned mono = s >> 16 & 3, front = s >> 8 & 7, back = s & 7;
    const bool rotated = c & kRotate24;
    uint32_t host = 0, blit = 0;
    if (op_.needHost && !nextHost(host)) return false;
    const bool polygon = (c & kPolygon) && !op_.line;
    if (polygon || mono == kMonoBlit || front == kBlit || back == kBlit) blit = nextSource();
    if (polygon) {
        const bool edge = blit & 1, was = op_.polygonInside;
        if (edge) op_.polygonInside = !was;
        const bool draws = edge ? !was || !(c & kRightEdgeOff) : was;
        if (!draws) return true;
    }
    const int left = signedField(reg(kScLeft), 13), right = signedField(reg(kScRight), 13);
    const int top = signedField(reg(kScTop), 15), bottom = signedField(reg(kScBottom), 15);
    // a polygon's edge left of the scissor lies on it
    if (op_.line && (c & kPolygon) && x < left) x = left;
    const uint32_t outside = (x < left ? 0x10u : 0) | (x > right ? 0x20u : 0) | (y < top ? 0x40u : 0) |
                             (y > bottom ? 0x80u : 0);
    if (outside) {
        scissorFlags_ |= outside;
        return true;
    }
    const uint32_t pattern = reg(kPatternCntl);
    bool on = true;
    if (mono == kMonoPattern) {
        const unsigned px = (rotated ? rotation(x) / 3 : unsigned(x)) & 7, py = unsigned(y) & 7;
        const uint32_t word = reg(py < 4 ? kPattern0 : kPattern1) >> (8 * (py & 3));
        on = pattern & kMono8x8 ? word >> (order ? px : 7 - px) & 1 : true;
    } else if (mono == kMonoHost) {
        on = host & 1;
    } else if (mono == kMonoBlit) {
        on = blit & 1;
    }
    auto colour = [&](unsigned r) {
        return rotated ? reg(r) >> (8 * (rotation(x) % 3)) & 0xFF : reg(r);
    };
    uint32_t v = 0;
    switch (on ? front : back) {
        case kBack: v = colour(kBackColour); break;
        case kFront: v = colour(kFrontColour); break;
        case kHost: v = host; break;
        case kBlit: v = blit; break;
        case kPattern: {
            const unsigned byte = pattern & kColour8x1 ? unsigned(x) & 7
                                                       : (unsigned(x) & 3) | (unsigned(y) & 1) << 2;
            if (!(pattern & (kColour4x2 | kColour8x1)) || destination().bits != 8)
                unbuilt("a mach64 colour pattern the engine has no size for");
            v = reg(byte < 4 ? kPattern0 : kPattern1) >> (8 * (byte & 3)) & 0xFF;
            break;
        }
        case kPipe:
            if (op_.pipe) {
                if (!pipePixel(x, y, v)) return true;
                break;
            }
            [[fallthrough]];
        default: unbuilt("a reserved mach64 colour source"); break;
    }
    if (op_.pipe && !depthPasses(x, y)) return true;
    put(x, y, v, (on ? reg(kMix) >> 16 : reg(kMix)) & 31);
    return true;
}

uint32_t Mach64::mixed(unsigned mix, uint32_t s, uint32_t d) {
    switch (mix) {
        case 0x0: return ~d;
        case 0x1: return 0;
        case 0x2: return ~0u;
        case 0x3: return d;
        case 0x4: return ~s;
        case 0x5: return d ^ s;
        case 0x6: return ~d ^ s;
        case 0x7: return s;
        case 0x8: return ~d | ~s;
        case 0x9: return d | ~s;
        case 0xA: return ~d | s;
        case 0xB: return d | s;
        case 0xC: return d & s;
        case 0xD: return ~d & s;
        case 0xE: return d & ~s;
        default: return ~d & ~s;
    }
}

// mix, compare, then the write mask (RPG figure 6-1)
void Mach64::put(int x, int y, uint32_t s, unsigned mix) {
    const Surface d = destination();
    const uint32_t field = d.bits >= 32 ? ~0u : (1u << d.bits) - 1;
    const uint32_t old = fetch(d, x, y);
    s &= field;
    uint32_t v;
    if (mix == kMixAverage) {
        // a chain bit marks a component's top, whose carry goes no further
        const uint32_t chain = reg(kChainMask) & 0xFFFF, tops = chain | chain << 16;
        const uint32_t lowest = tops << 1 | 1;
        v = (s & old) + (((s ^ old) & ~lowest) >> 1);
    } else {
        if (mix > 0xF) unbuilt("a reserved mach64 mix");
        v = mixed(mix, s, old);
    }
    v &= field;
    const uint32_t compare = reg(kCompareCntl);
    if ((compare & 7) && !(gt() && (compare >> 24 & 3) == 2)) {  // a texel's is the pipe's
        const uint32_t mask = reg(kCompareMask) & field, seen = (compare & 1u << 24 ? s : old) & mask;
        const bool equal = seen == (reg(kCompareColour) & mask);
        switch (compare & 7) {
            case 1: return;
            case 4: if (!equal) return; break;
            case 5: if (equal) return; break;
            default: unbuilt("a reserved mach64 compare"); break;
        }
    }
    uint32_t mask = reg(kWriteMask);
    if (reg(kDstCntl) & kRotate24) mask = (mask >> (8 * (rotation(x) % 3)) & 0xFF) * 0x01010101u;
    store(d, x, y, v, mask);
}

// --- host data ---

void Mach64::hostWrite(uint32_t v) {
    if (!op_.active || !op_.needHost) return;  // unexpected data is dropped
    const unsigned bits = pixelBits(reg(kPixWidth) >> 16);
    if (reg(kHostCntl) & 2) {
        if (bits == 16) v = swapHalves(v);
        else if (bits == 32) v = swapHalves(v) >> 16 | swapHalves(v) << 16;
    }
    hostData_ = v;
    hostLeft_ = 32;
    draw();
}

// left to right low bytes first, right to left the reverse (RPG 6.2.2.3)
bool Mach64::nextHost(uint32_t& v) {
    if (op_.pipe && (reg(kScale3d) & kPipeFromHost)) {  // unpacked, a pixel a write
        if (!hostLeft_) return false;
        hostLeft_ = 0;
        v = hostData_;
        return true;
    }
    const unsigned bits = pixelBits(reg(kPixWidth) >> 16);
    if (!bits || bits == 24) {
        unbuilt("a reserved mach64 host pixel width");
        return false;
    }
    if (hostLeft_ < bits) return false;
    unsigned k = (32 - hostLeft_) / bits;
    if (!op_.line && !op_.xForward) k = 32 / bits - 1 - k;
    if (bits < 8 && !(reg(kPixWidth) >> 24 & 1)) k ^= 8 / bits - 1;
    v = hostData_ >> (k * bits) & (bits >= 32 ? ~0u : (1u << bits) - 1);
    hostLeft_ -= bits;
    return true;
}

// --- the blit source's four trajectories (RPG 6.2.3.3 to 6.2.3.7) ---

uint32_t Mach64::nextSource() {
    const uint32_t c = reg(kSrcCntl);
    const Surface f = source();
    const bool forward = op_.line ? (c & kLineXForward) != 0 : op_.xForward;
    if (c & kLinearBlit) {
        Surface linear = f;
        linear.pitch = 0;
        const uint32_t v = fetch(linear, int64_t(op_.sourceLinear), 0);
        op_.sourceLinear = uint64_t(int64_t(op_.sourceLinear) + (forward ? 1 : -1));
        return v;
    }
    const uint32_t v = fetch(f, op_.sourceX, op_.sourceY);
    op_.sourceX += forward ? 1 : -1;
    if (--op_.sourceLeftX > 0) return v;
    if (c & kRotatedBlit) {
        op_.sourceX = signedField(reg(kSrcXStart), 13);
        op_.sourceLeftX = int(reg(kSrcWidth2));
        return v;
    }
    op_.sourceX = signedField(reg(kSrcX), 13);
    op_.sourceLeftX = int(reg(kSrcWidth1));
    // unbounded: the end of a source row, not the destination's, moves down
    if (!(c & kPatternBlit) && !op_.line) op_.sourceY += op_.yForward ? 1 : -1;
    return v;
}

void Mach64::sourceNextRow() {
    const uint32_t c = reg(kSrcCntl);
    const Surface f = source();
    if (c & kLinearBlit) {
        if ((c & kByteAlign) && f.bits < 8) {
            const uint64_t per = 8 / f.bits;
            op_.sourceLinear = (op_.sourceLinear + per - 1) / per * per;
        }
        return;
    }
    if (!(c & kPatternBlit)) {
        if ((c & kByteAlign) && f.bits < 8) {
            const int per = int(8 / f.bits);
            op_.sourceX = (op_.sourceX + per - 1) / per * per;
        }
        return;
    }
    // a rotated pattern's rows all begin at the rotated column, as its tile needs
    op_.sourceX = signedField(reg(kSrcX), 13);
    op_.sourceLeftX = int(reg(kSrcWidth1));
    op_.sourceY += op_.yForward ? 1 : -1;
    if (--op_.sourceLeftY > 0) return;
    const bool turned = c & kRotatedBlit;
    op_.sourceY = signedField(reg(turned ? kSrcYStart : kSrcY), 15);
    op_.sourceLeftY = int(reg(turned ? kSrcHeight2 : kSrcHeight1));
}

}  // namespace happymac
