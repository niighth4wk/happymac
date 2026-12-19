// dfac.hpp - the dfac, the lc's and classic ii's analog sound ic
// references: Macintosh Classic II Developer Note; Macintosh LC Developer Note; Egret firmware $18AE; Apple's IOPrimitiveEqu.a and SndPrimitives.a (DFAC equates, VIA2DFACSend)

#pragma once

#include <cstdint>

namespace happymac {

// an 8-bit control register shifted in lsb (s0) first
// PB6 data, rising PB7 shifts, PA4 latches
// the fields are read; the routing they select is not modelled
class Dfac {
public:
    // s0-s1 the input; s2-s3 agc; s4 aux bypass; s5-s7 playthrough volume
    static constexpr uint8_t kSelectMask = 0x03;
    static constexpr uint8_t kSelectNone = 0x00;
    static constexpr uint8_t kSelectMicrophone = 0x01;
    static constexpr uint8_t kSelectAuxiliary = 0x02;
    static constexpr uint8_t kAgcMask = 0x0C;
    static constexpr uint8_t kBypassBit = 0x10;
    static constexpr unsigned kPlaythroughShift = 5;

    // a rising clock edge: the first bit sent ends in s0
    void clock(bool data) {
        shift_ = static_cast<uint8_t>((shift_ >> 1) | (data ? 0x80u : 0u));
    }
    // the strobe latches the last eight bits
    void latch() {
        control_ = shift_;
        ++latches_;
    }
    uint8_t control() const { return control_; }
    uint8_t input() const { return control_ & kSelectMask; }
    uint8_t agc() const { return control_ & kAgcMask; }
    bool bypass() const { return (control_ & kBypassBit) != 0; }
    unsigned playthroughVolume() const { return control_ >> kPlaythroughShift; }
    unsigned long long latches() const { return latches_; }

private:
    uint8_t shift_ = 0;
    uint8_t control_ = 0;
    unsigned long long latches_ = 0;
};

}  // namespace happymac
