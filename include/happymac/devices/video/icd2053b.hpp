// icd2053b.hpp - a serially programmed dot clock, one data line
// references: the HPV Display Card's declaration ROM: its load sequence at $267C and the
//             words of its ten monitors, whose clocks give the formula

#pragma once

#include <cstdint>

namespace happymac {

// a bit a write, low bit first. a control word is 14 bits under the pattern 011110,
// which program data never holds: a zero is stuffed after every three ones
class Icd2053b {
public:
    static constexpr double kReferenceHz = 14'318'180.0;
    static constexpr unsigned kControlBits = 14, kProgramBits = 22;
    static constexpr uint32_t kProtocol = 0x1E, kProtocolShift = 8;
    // control: 0 the program register takes data, 2 the output is the reference
    static constexpr uint32_t kLoading = 1u << 0, kReferenceOut = 1u << 2;

    void reset() {
        recent_ = 0;
        control_ = 0;
        program_ = data_ = 0;
        bits_ = count_ = ones_ = 0;
    }

    // whether the output's frequency may have moved
    bool shift(bool bit) {
        recent_ = (recent_ >> 1) | uint32_t(bit) << (kControlBits - 1);
        if (bits_ < kControlBits) ++bits_;
        take(bit);
        if (bits_ < kControlBits || recent_ >> kProtocolShift != kProtocol) return false;
        control_ = recent_ & 0xFF;
        // the word before this one is complete
        if (!(control_ & kLoading) && count_ >= kProgramBits) program_ = data_;
        bits_ = 0;
        data_ = 0;
        count_ = ones_ = 0;
        return true;
    }

    // 4 index bits, Q, the divider, a duty bit and P
    double frequencyHz() const {
        if (control_ & kReferenceOut) return kReferenceHz;
        const unsigned q = program_ >> 4 & 0x7F, divide = program_ >> 11 & 7, p = program_ >> 15 & 0x7F;
        return q ? kReferenceHz * (p + 4) / (double(q) * double(1u << divide)) : 0;
    }
    uint32_t program() const { return program_; }

private:
    void take(bool bit) {
        if (ones_ == 3) {
            ones_ = 0;
            if (!bit) return;  // the stuffed zero
        }
        ones_ = bit ? ones_ + 1 : 0;
        if (count_ < kProgramBits) data_ |= uint32_t(bit) << count_;
        ++count_;
    }

    uint32_t recent_ = 0, control_ = 0, program_ = 0, data_ = 0;
    unsigned bits_ = 0, count_ = 0, ones_ = 0;
};

}  // namespace happymac
