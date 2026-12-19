// dafb.cpp - dafb, the quadra 700/900 frame buffer controller
// references: Quadra 700 Developer Note; DAFB II specification 343S0128-A;
//             Quadra 700 ROM video driver and mode tables

#include "happymac/devices/video/dafb.hpp"

#include <algorithm>
#include <cmath>

namespace happymac {

void Dafb::access(BusCycle& c, Address offset) {
    if (c.kind == AccessKind::InterruptAck) return;
    const unsigned at = unsigned(offset) & (kBlockBytes - 1u) & ~3u;
    if (c.kind == AccessKind::Write) {
        const uint32_t v = uint32_t(c.data);
        if (hook_) hook_(at, true, v);
        c.termination = Termination::Dtack;
        if (at == kInterruptClear) {
            // writing $10C clears the bit
            status_ &= ~kVerticalInterrupt;
            updateInterrupt();
            return;
        }
        registers_[at / 4] = v;
        if (serialClock_ && at >= kClockSynthesizer && at < kClockSynthesizer + 0x100u) {
            serialClock_->write(at - kClockSynthesizer, v);
            scheduleInterrupt();
            return;
        }
        if (antelope_ && at == kClutConfig) {
            antelopeConfig_[registers_[kClutAddress / 4] & 0xFFu] = v;
            return;
        }
        if (at == kClutAddress) {
            clutIndex_ = v & 0xFFu;
            clutPhase_ = 0;
            return;
        }
        if (at == kClutData) {
            const unsigned shift = 16u - 8u * clutPhase_;
            clut_[clutIndex_] = (clut_[clutIndex_] & ~(0xFFu << shift)) | ((v & 0xFFu) << shift);
            if (++clutPhase_ == 3u) { clutPhase_ = 0; clutIndex_ = (clutIndex_ + 1u) & 0xFFu; }
            return;
        }
        if (at == kReset) {
            if (v & 1u) ++generation_;  // held: no more interrupts
            else restartTiming();
        } else if (at == kInterruptEnable) {
            updateInterrupt();
        } else if (at == kInterruptLine || at == kHorizontalTotal ||
                   at == kVerticalTotal || at == kClockConfig ||
                   (at >= kClockSynthesizer && at < kClockSynthesizer + 0x100u)) {
            scheduleInterrupt();
        }
        return;
    }
    const uint32_t v = readRegister(at);
    if (hook_) hook_(at, false, v);
    // a narrower read takes its own lanes of the long register: the byte at
    // +2 holds bits 15-8, where scsi manager 4.3 tests dreq (bit 9)
    const unsigned lane = unsigned(offset) & 3u;
    const unsigned size = std::min(c.size, 4u - lane);
    const unsigned shift = 8u * (4u - lane - size);
    const uint32_t mask = size >= 4u ? 0xFFFFFFFFu : (1u << (8u * size)) - 1u;
    c.completeRead(static_cast<BusData>((v >> shift) & mask));
    // a read clears nothing; every value moves only on an event or a write
    c.steady = true;
}

uint32_t Dafb::readRegister(unsigned at) const {
    if (at == kSense) {
        // a line reads low if driven or tied to one driven
        const uint32_t released = registers_[kSense / 4] & 7u;
        const uint32_t levels = monitor_->levels(uint8_t(released));
        return uint32_t(~levels & 7u);
    }
    if (at == kInterruptStatus) return status_;
    if (antelope_ && at == kClutConfig) return antelopeConfig_[registers_[kClutAddress / 4] & 0xFFu];
    if (at == kScsiControl) {
        uint32_t v = registers_[at / 4] & ~kScsiRequestBit;
        if (scsiRequest_ && scsiRequest_()) v |= kScsiRequestBit;
        return v;
    }
    if (at == kScsiControlExternal && scsiRequestExternal_) {
        uint32_t v = registers_[at / 4] & ~kScsiRequestBit;
        if (scsiRequestExternal_()) v |= kScsiRequestBit;
        return v;
    }
    return registers_[at / 4];
}

double Dafb::dotClockHz() const {
    if (serialClock_) return serialClock_->frequencyHz();
    uint64_t x = 0;
    for (unsigned i = 0; i < 16; ++i)
        x |= uint64_t(registers_[(kClockSynthesizer + 0x10u * i) / 4] & 0xFu) << (4 * i);
    const double n = double(x & 0x3FFu);
    const double m = double((x >> 16) & 0x7Fu);
    const unsigned p = unsigned((x >> 36) & 0xFu);
    if (n == 0 || m == 0) return 0;
    return kSynthesizerReferenceHz * n / m / double(1u << p);
}

unsigned Dafb::pixelsPerClock() const {
    const uint32_t v = registers_[kClockConfig / 4];
    // $1E, $0E, $06, $02, $00, $FF for 1-32 bits
    const uint32_t code = v & 0xFFu;
    const unsigned bitsPerClock = code == 0xFFu ? 32u
                                : (v & 0x10u) ? 1u : (v & 0x08u) ? 2u : (v & 0x04u) ? 4u
                                : (v & 0x02u) ? 8u : 16u;
    const unsigned depth = bitsPerPixel();
    return bitsPerClock >= depth ? bitsPerClock / depth : 1u;
}

bool Dafb::running() const {
    return scheduler_ && clock_ && !(registers_[kReset / 4] & 1u) && lineTicks() != 0 &&
           fieldLines() != 0;
}

Tick Dafb::lineTicks() const {
    const double dot = dotClockHz();
    if (dot <= 0 || !clock_) return 0;
    const double clocks = double((registers_[kHorizontalTotal / 4] & 0xFFFu) + 1u);
    return Tick(std::llround(clocks * double(pixelsPerClock()) / dot *
                             double(clock_->masterRate())));
}

unsigned Dafb::fieldLines() const {
    return (registers_[kVerticalTotal / 4] & 0xFFFu) / 2u;
}

// a field is $14C half lines; odd when interlaced
Tick Dafb::fieldTicks() const {
    return lineTicks() * Tick(registers_[kVerticalTotal / 4] & 0xFFFu) / 2u;
}

int Dafb::currentLine() const {
    if (!running()) return -1;
    const Tick elapsed = scheduler_->now() - timingStart_;
    return int((elapsed % fieldTicks()) / lineTicks());
}

void Dafb::restartTiming() {
    if (!scheduler_) return;
    timingStart_ = scheduler_->now();
    scheduleInterrupt();
}

void Dafb::scheduleInterrupt() {
    ++generation_;
    if (!running()) return;
    const Tick line = lineTicks();
    const unsigned lines = fieldLines();
    const unsigned target = registers_[kInterruptLine / 4] % lines;
    const Tick field = fieldTicks();
    const Tick elapsed = scheduler_->now() - timingStart_;
    const Tick intoField = elapsed % field;
    Tick wait = Tick(target) * line;
    wait = wait > intoField ? wait - intoField : wait + field - intoField;
    const uint64_t g = generation_;
    scheduler_->scheduleAfter(wait, [this, g] { interruptLineReached(g); }, "DAFB vertical");
}

void Dafb::interruptLineReached(uint64_t generation) {
    if (generation != generation_) return;
    status_ |= kVerticalInterrupt;
    ++verticalInterrupts_;
    updateInterrupt();
    scheduleInterrupt();
}

unsigned Dafb::width() const {
    const uint32_t a = registers_[kHorizontalActiveStart / 4] & 0xFFFu;
    const uint32_t b = registers_[kHorizontalActiveEnd / 4] & 0xFFFu;
    // convolved, a pixel takes four dot clocks: three lines and an empty one
    const unsigned dotsPerPixel = convolved() ? 4u : 1u;
    return b > a ? (b - a) * pixelsPerClock() / dotsPerPixel : 0u;
}

unsigned Dafb::height() const {
    const uint32_t a = registers_[kVerticalActiveStart / 4] & 0xFFFu;
    const uint32_t b = registers_[kVerticalActiveEnd / 4] & 0xFFFu;
    const unsigned lines = b > a ? (b - a) / 2u : 0u;
    // interlaced: two fields make the picture
    return interlaced() ? lines * 2u : lines;
}

// interlaced rows alternate fields: $008 is twice quickdraw's row
size_t Dafb::rowAddress(unsigned y) const {
    const size_t stride = size_t(registers_[kRowWords / 4] & 0xFFFu) * 4u;
    if (!interlaced()) return frameOffset() + size_t(y) * stride;
    return frameOffset() + size_t(y / 2u) * stride + size_t(y % 2u) * (stride / 2u);
}

std::vector<uint32_t> Dafb::frame(const uint8_t* vram, size_t vramBytes) const {
    std::vector<uint32_t> out;
    const unsigned w = width(), h = height();
    if (!w || !h || (registers_[kReset / 4] & 1u)) return out;
    out.resize(size_t(w) * h);
    const unsigned depth = bitsPerPixel();
    const auto byteAt = [&](size_t at) { return vram[at % vramBytes]; };
    // one pixel of the row at this address, through the clut
    const auto pixel = [&](size_t row, unsigned x) -> uint32_t {
        if (depth == 32) {
            // direct: x, R, G, B through the clut channels
            const size_t at = row + size_t(x) * 4u;
            return (clut_[byteAt(at + 1)] & 0xFF0000u) | (clut_[byteAt(at + 2)] & 0x00FF00u) |
                   (clut_[byteAt(at + 3)] & 0x0000FFu);
        }
        if (depth == 16) {
            // 1-5-5-5, components widened to 8-bit indices
            const auto widen = [](unsigned c) { return (c << 3) | (c >> 2); };
            const size_t at = row + size_t(x) * 2u;
            const unsigned p = (unsigned(byteAt(at)) << 8) | byteAt(at + 1);
            return (clut_[widen((p >> 10) & 0x1Fu)] & 0xFF0000u) |
                   (clut_[widen((p >> 5) & 0x1Fu)] & 0x00FF00u) |
                   (clut_[widen(p & 0x1Fu)] & 0x0000FFu);
        }
        // packed msb first, each indexing the clut
        const unsigned perByte = 8u / depth;
        const unsigned shift = (perByte - 1u - x % perByte) * depth;
        return clut_[(byteAt(row + x / perByte) >> shift) & ((1u << depth) - 1u)];
    };
    if (!convolved()) {
        for (unsigned y = 0; y < h; ++y) {
            const size_t row = rowAddress(y);
            for (unsigned x = 0; x < w; ++x) out[size_t(y) * w + x] = pixel(row, x);
        }
        return out;
    }
    // convolution: (above + 2 x line + below + 2) / 4 per colour, after the clut
    // (DAFB II spec 6.6.1; the CLUT/DAC's convolution, 6.1.2.2)
    const size_t line = size_t(registers_[kRowWords / 4] & 0xFFFu) * 2u;
    const size_t top = frameOffset() + vramBytes;
    for (unsigned y = 0; y < h; ++y) {
        const size_t here = top + size_t(y) * line;
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t a = pixel(here - line, x), b = pixel(here, x), c = pixel(here + line, x);
            uint32_t v = 0;
            for (unsigned s = 0; s < 24; s += 8)
                v |= ((((a >> s) & 0xFFu) + 2u * ((b >> s) & 0xFFu) + ((c >> s) & 0xFFu) + 2u) / 4u) << s;
            out[size_t(y) * w + x] = v;
        }
    }
    return out;
}

void Dafb::updateInterrupt() {
    if (!interrupt_) return;
    const bool asserted = (status_ & registers_[kInterruptEnable / 4] & kVerticalInterrupt) != 0;
    // /VIDEO.IRQ, active low
    interrupt_->drive(interruptDriver_, !asserted);
}

}  // namespace happymac
