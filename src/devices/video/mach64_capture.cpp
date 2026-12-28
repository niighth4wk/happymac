// mach64_capture.cpp - the 3D RAGE's video port: a decoder's fields stored in the overlay's buffers
// references: ATI mach64 Register Reference Guide, ATI-264VT and 3D RAGE, RRG-G02700 ("RRG-G"), 4-26, 5-14 to 5-30

#include <algorithm>

#include "happymac/devices/video/mach64.hpp"

namespace happymac {

namespace {
constexpr unsigned block1(unsigned dword) { return Mach64::kBlock1 + 4 * dword; }
// the RAGE II+DVD's window: first and last lines, first byte and byte count (8.1's digitizer)
constexpr unsigned kWindowLines = block1(0x10), kWindowBytes = block1(0x11), kOffset0 = block1(0x20), kPitch0 = block1(0x23),
                   kOffset1 = block1(0x26), kPitch1 = block1(0x29), kOddOffset0 = block1(0x2B), kOddOffset1 = block1(0x2C);
constexpr unsigned kSharedPitch = block1(0x0F);  // the overlay's too
// --- VIDEO_CONFIG ---
constexpr uint32_t kFromDecoder = 1u << 1, kFieldFlip = 1u << 6;
constexpr unsigned kVideoFormat = block1(0x12), kVyuy = 11;
// the colours' offset of 128 taken off: Mac OS sets it with the overlay's signed input, and QuickTime reads the store so
constexpr uint32_t kSignedColour = 1u << 4;
// --- CAPTURE_CONFIG ---
constexpr uint32_t kDeinterlaced = 1u << 4, kDoubleBuffer = 1u << 5, kWriteBuffer = 1u << 6, kScalerDouble = 1u << 18,
                   kScalerNext = 1u << 19, kScalerBuffer = 1u << 20;
enum Mode : unsigned { kOff = 0, kAutomatic = 1, kByHost = 2 };
// --- TRIG_CNTL: two bits for each field ---
constexpr uint32_t kCaptureOn = 1u << 31, kBusyWriting = 1u << 7;
enum Trigger : uint8_t { kComplete = 0, kPending = 1, kInProgress = 2 };
constexpr double kFieldHz[2] = {50.0, 60000.0 / 1001};
}  // namespace

void Mach64::attachVideoPort(VideoPort* port) {
    videoPort_ = port;
    followFields();
}

bool Mach64::capturing() const { return (reg(kTrigger) & kCaptureOn) && (reg(kVideoConfig) & kFromDecoder); }

// the signal's fields come whether they are kept or not, counted from power-on
void Mach64::followFields() {
    if (!videoPort_ || !scheduler_) return;
    const uint64_t mine = ++fieldGeneration_;
    const double period = double(rate_) / kFieldHz[videoPort_->sixtyHz()];
    const Tick now = scheduler_->now();
    const uint64_t next = uint64_t(double(now) / period) + 1;
    scheduler_->schedule(std::max(Tick(double(next) * period), now + 1), [this, mine, odd = bool(next & 1), period] {
        if (mine != fieldGeneration_) return;
        if (videoPort_->sending(odd)) beginField(odd, period);
        followFields();
    }, "mach64 video field");
}

void Mach64::beginField(bool odd, double period) {
    const bool parity = odd != bool(reg(kVideoConfig) & kFieldFlip);
    const unsigned mode = reg(kCaptureConfig) >> (parity ? 2 : 0) & 3;
    const bool kept = capturing() && (mode == kAutomatic || (mode == kByHost && trigger_[parity] == kPending));
    if (kept) trigger_[parity] = kInProgress;
    // the end of the field's picture, 240 of 262.5 lines or 288 of 312.5
    const uint64_t mine = captureGeneration_;
    scheduler_->scheduleAfter(Tick(period * 0.92), [this, mine, odd, parity, kept] {
        if (kept && mine == captureGeneration_) keepField(odd, parity);
        at(kIntCntl) |= parity ? kOddFieldInt : kEvenFieldInt;
        updateInterrupt();
    }, "mach64 video field's end");
}

void Mach64::keepField(bool odd, bool parity) {
    storeField(odd, parity);
    trigger_[parity] = kComplete;
    triggerBuffer_[parity] = writeBuffer_;
    const uint32_t config = reg(kCaptureConfig);
    // a frame is both fields where both are kept
    const bool whole = !(config & kDeinterlaced) || !(config & 3) || !(config >> 2 & 3) || parity;
    if (!whole || !(config & kDoubleBuffer)) return;
    if (config & kScalerDouble) scalerBuffer_ = writeBuffer_;
    writeBuffer_ = !writeBuffer_;
}

void Mach64::storeField(bool odd, bool parity) {
    const uint32_t config = reg(kCaptureConfig), port = reg(kVideoConfig);
    const bool frame = config & kDeinterlaced;
    const unsigned second = writeBuffer_ ? 1 : 0;
    const uint32_t offset = frame || !parity ? reg(second ? kOffset1 : kOffset0) : reg(second ? kOddOffset1 : kOddOffset0);
    const size_t row = size_t(reg(chip_ != Chip::Vt ? kSharedPitch : second ? kPitch1 : kPitch0) & 0xFFF) * 2, size = vram_.size();
    const unsigned top = reg(kWindowLines) & 0x3FF, last = reg(kWindowLines) >> 16 & 0x3FF;
    const unsigned left = (reg(kWindowBytes) & 0x7FF) / 2, width = (reg(kWindowBytes) >> 16 & 0x7FF) / 2 & ~1u;
    // whole pixels and lines are dropped, never blended
    const unsigned across = 1u << std::min(port >> 12 & 3, 2u), down = 1u << std::min(port >> 14 & 3, 2u);
    const unsigned pixels = videoPort_->pixels(odd);
    const bool vyuy = (reg(kVideoFormat) & 15) == kVyuy;
    const int bias = gt() && (reg(kVideoFormat) & kSignedColour) ? 0 : 128;
    VideoLine line;
    for (unsigned y = 0; top + y <= last; ++y) {
        if ((top + y) * down >= videoPort_->lines(odd)) break;
        videoPort_->line(odd, (top + y) * down, line);
        size_t to = (offset & 0xFFFFF8) + row * (frame ? 2 * y + parity : y);
        for (unsigned x = 0; x + 1 < width; x += 2, to += 4) {
            const unsigned from = (left + x) * across;
            if (from + across >= pixels) break;
            const uint8_t cb = uint8_t(line.u[from & ~1u] + bias), cr = uint8_t(line.v[from & ~1u] + bias);
            const uint8_t y0 = line.y[from], y1 = line.y[from + across];
            // in the order VIDEO_IN names, which SCALER_IN shares
            const uint8_t lumaFirst[4] = {y0, cb, y1, cr}, chromaFirst[4] = {cb, y0, cr, y1};
            for (unsigned i = 0; i < 4; ++i) vram_[(to + i) % size] = (vyuy ? lumaFirst : chromaFirst)[i];
        }
    }
    ++fieldsStored_;
}

// --- its registers, where they are not plain storage ---
uint32_t Mach64::captureRead(unsigned r) const {
    const uint32_t v = reg(r);
    if (r == kCaptureConfig)
        return (v & ~(kWriteBuffer | kScalerBuffer)) | (writeBuffer_ ? kWriteBuffer : 0) | (scalerSecond() ? kScalerBuffer : 0);
    if (r == kTrigger)
        return (v & kCaptureOn) | trigger_[0] | uint32_t(trigger_[1]) << 2 | uint32_t(triggerBuffer_[0]) << 4 |
               uint32_t(triggerBuffer_[1]) << 5 | (trigger_[0] == kInProgress || trigger_[1] == kInProgress ? kBusyWriting : 0);
    return v;
}

void Mach64::captureWritten(unsigned r, uint32_t data, uint32_t lanes) {
    if (r == kCaptureConfig && (lanes & 0xFF)) {
        writeBuffer_ = data & kWriteBuffer;
        scalerBuffer_ = !writeBuffer_;
    }
    if (r == kTrigger) {
        if (!(reg(r) & kCaptureOn)) {
            trigger_ = {};
            ++captureGeneration_;
        }
        for (unsigned odd = 0; odd < 2; ++odd)
            if ((data & lanes) >> (2 * odd) & 1) trigger_[odd] = kPending;
    }
}

bool Mach64::scalerSecond() const {
    const uint32_t config = reg(kCaptureConfig);
    return config & kScalerDouble ? scalerBuffer_ : bool(config & kScalerNext);
}

}  // namespace happymac
