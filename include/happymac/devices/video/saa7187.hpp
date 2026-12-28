// saa7187.hpp - philips' digital video encoder, the 8500's television output
// references: Philips SAA7187 (DENC2-SQ) preliminary specification (21 September 1995)

#pragma once

#include <cstdint>

#include "happymac/devices/system/iic_register_slave.hpp"

namespace happymac {

class Saa7187 : public IicRegisterSlave {
public:
    static constexpr uint8_t kSlaveAddress = 0x44;  // $88, SA low
    static constexpr uint8_t kStandard = 0x61;      // table 17
    static constexpr uint8_t kDown = 1u << 6;

    Saa7187(Signal& data, Signal& clock) : IicRegisterSlave(data, clock, kSlaveAddress) {}

    // the dacs held at their lowest: no picture and no syncs
    bool down() const { return registers()[kStandard] & kDown; }
};

}  // namespace happymac
