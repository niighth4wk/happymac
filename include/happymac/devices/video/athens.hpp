// athens.hpp - athens, the pci power macintosh clock chip: the monitor's dot clock over iic
// references: Power Macintosh 8500/7500 ERS 062-1457 table 26 (its crystal and outputs); the settings
//             in the ROM's Control video driver, which give each monitor's own dot clock

#pragma once

#include <cstdint>

#include "happymac/devices/system/iic_register_slave.hpp"

namespace happymac {

class Athens : public IicRegisterSlave {
public:
    static constexpr uint8_t kSlaveAddress = 0x28;  // the firmware's $50, R/W dropped
    static constexpr double kCrystalHz = 31'334'400.0, kScsiHz = 50e6;
    enum Register : uint8_t { kDivider = 1, kMultiplier = 2, kSelect = 3 };
    // select: 0-1 the output's divider, 4-5 another source when 6 is set
    static constexpr uint8_t kOther = 1 << 6, kOtherCrystal = 1 << 5, kOtherScsi = 1 << 4;

    Athens(Signal& data, Signal& clock) : IicRegisterSlave(data, clock, kSlaveAddress) {}

    // the crystal times N over M, or one of the two fixed clocks; 3 divides by 1, 2 by 2, 1 by 4
    double dotClock() const {
        const auto& r = registers();
        const uint8_t select = r[kSelect];
        double hz = 0;
        if (select & kOther) hz = select & kOtherCrystal ? kCrystalHz : select & kOtherScsi ? kScsiHz : 0;
        else if (r[kDivider]) hz = kCrystalHz * r[kMultiplier] / r[kDivider];
        return hz / double(1u << (3 - (select & 3)));
    }
};

}  // namespace happymac
