// rage_dac.hpp - the palette dac and clock synthesiser inside ati's 264VT and 3D RAGE chips
// references: ATI mach64 Register Reference Guide, ATI-264VT and 3D RAGE, RRG-G02700 ("RRG"), 4-38 to 4-41, appendix B

#pragma once

#include <array>
#include <cstdint>

namespace happymac {

// DAC_REGS: four bytes, the vga dac's ports in another order; the plls' registers through CLOCK_CNTL
class RageDac {
public:
    enum Port : unsigned { kWriteIndex = 0, kData = 1, kMask = 2, kReadIndex = 3 };
    enum Pll : unsigned { kRefDivider = 2, kGeneral = 3, kMemoryDivider = 4, kVclkControl = 5, kVclkPost = 6, kVclk0 = 7, kExtended = 11 };
    static constexpr unsigned kPllRegisters = 64;
    static constexpr double kCrystalHz = 14'318'180.0;  // "XTALIN is normally 14.318 MHz" (RRG B-6)

    void reset() {
        palette_.fill(0);
        mask_ = 0xFF;
        writeIndex_ = readIndex_ = 0;
        writing_ = reading_ = 0;
        pll_.fill(0);
        // the power-on defaults (RRG B-2, B-3)
        pll_[1] = 0xD4, pll_[kRefDivider] = 0x36, pll_[kGeneral] = 0x4F, pll_[kMemoryDivider] = 0x97;
        pll_[kVclkControl] = 0x04, pll_[kVclkPost] = 0x6A;
        pll_[kVclk0] = 0xBE, pll_[kVclk0 + 1] = 0xD6, pll_[kVclk0 + 2] = 0xEE, pll_[kVclk0 + 3] = 0x88;
        pll_[12] = 0x41;
    }

    // --- the palette: eight bits a colour, or six in the high ones ---
    uint8_t read(unsigned port, bool eightBits) {
        switch (port) {
            case kWriteIndex: return writeIndex_;
            case kMask: return mask_;
            case kReadIndex: return readIndex_;
            default: break;
        }
        const uint8_t v = uint8_t(palette_[readIndex_] >> (16 - 8 * reading_));
        if (++reading_ == 3) reading_ = 0, ++readIndex_;
        return eightBits ? v : uint8_t(v >> 2);
    }
    void write(unsigned port, uint8_t v, bool eightBits) {
        switch (port) {
            case kWriteIndex: writeIndex_ = v, writing_ = 0; return;
            case kMask: mask_ = v; return;
            case kReadIndex: readIndex_ = v, reading_ = 0; return;
            default: break;
        }
        held_ = held_ << 8 | uint32_t(eightBits ? v : uint8_t(v << 2 | (v >> 4 & 3)));
        if (++writing_ < 3) return;
        // the entry changes once blue is written
        palette_[writeIndex_++] = held_ & 0xFFFFFF;
        writing_ = 0;
    }
    uint32_t indexed(uint8_t v) const { return palette_[v & mask_]; }
    // direct colours go through the palette a component at a time
    uint32_t direct(uint8_t r, uint8_t g, uint8_t b) const {
        return (palette_[r] & 0xFF0000) | (palette_[g] & 0x00FF00) | (palette_[b] & 0x0000FF);
    }

    // --- the clocks ---
    uint8_t pll(unsigned r) const { return pll_[r % kPllRegisters]; }
    void setPll(unsigned r, uint8_t v) { pll_[r % kPllRegisters] = v; }
    // twice the crystal times the feedback, over the reference and post dividers (RRG B-6)
    double pixelClockHz(unsigned select) const {
        const uint8_t control = pll_[kVclkControl];
        if ((control & 4) || (control & 3) != 3 || !pll_[kRefDivider]) return 0;
        select &= 3;
        // the RAGE II's register 11 has a bit a clock, 4 to 7, for the divisions by threes: the native driver's
        // 57.27 and 15.69 MHz need 3 and 12. it never asks for code 1 with it
        static constexpr uint8_t kPost[8] = {1, 2, 4, 8, 3, 0, 6, 12};
        const unsigned post = kPost[(pll_[kVclkPost] >> (2 * select) & 3) | (pll_[kExtended] >> (4 + select) & 1) << 2];
        return post ? 2 * kCrystalHz * pll_[kVclk0 + select] / pll_[kRefDivider] / post : 0;
    }

private:
    std::array<uint32_t, 256> palette_{};
    std::array<uint8_t, kPllRegisters> pll_{};
    uint8_t mask_ = 0xFF, writeIndex_ = 0, readIndex_ = 0, writing_ = 0, reading_ = 0;
    uint32_t held_ = 0;
};

}  // namespace happymac
