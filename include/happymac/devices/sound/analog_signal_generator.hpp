// analog_signal_generator.hpp - the asg, disk speed pwm from the sound buffer
// references: Inside Macintosh Vol III ch. 2; Macintosh Plus ROM $4186BA

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace happymac {

// the asg: the disk speed buffer's bytes as a pwm width
// each byte is a 6-bit lfsr state from seed 30
// the width is its number of steps from the seed
// tap bit 0 xor bit 1, shifted right into bit 5
// the width-to-speed slope is measured by the rom
class AnalogSignalGenerator {
public:
    // the rom's seed and the sequence length
    static constexpr uint8_t kSeed = 30;
    // the prototype's rom seeds 11 ($4021A0); same register
    static constexpr uint8_t kTwiggySeed = 11;
    static constexpr unsigned kStates = 63;

    // one step, as the rom performs it
    static constexpr uint8_t step(uint8_t state) {
        const uint8_t shifted = static_cast<uint8_t>(state >> 1);
        const bool feedback = ((state ^ shifted) & 1u) != 0;
        return static_cast<uint8_t>(shifted | (feedback ? (1u << 5) : 0u));
    }

    // steps from the seed; outside the sequence: widest
    static unsigned pulseWidth(uint8_t code, uint8_t seed = kSeed) {
        return tableFor(seed)[code];
    }

    // width in tenths; the rom dithers between codes ($41870C)
    static constexpr unsigned kTenths = 10;

    static unsigned level(const std::vector<uint8_t>& codes,
                          uint8_t seed = kSeed) {
        if (codes.empty()) return kStates * kTenths;
        const std::vector<unsigned>& table = tableFor(seed);
        unsigned total = 0;
        for (uint8_t c : codes) total += table[c];
        return total * kTenths / static_cast<unsigned>(codes.size());
    }

private:
    // one table per seed
    static const std::vector<unsigned>& tableFor(uint8_t seed) {
        static const std::array<std::vector<unsigned>, 64> tables = [] {
            std::array<std::vector<unsigned>, 64> all;
            for (unsigned s = 0; s < 64; ++s) all[s] = buildTable(uint8_t(s));
            return all;
        }();
        return tables[seed & 63u];
    }

    static std::vector<unsigned> buildTable(uint8_t seed) {
        std::vector<unsigned> table(256, kStates);
        uint8_t state = seed;
        for (unsigned i = 0; i < kStates; ++i) {
            if (table[state] == kStates) table[state] = i;
            state = step(state);
        }
        return table;
    }
};

}  // namespace happymac
