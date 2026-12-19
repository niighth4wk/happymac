// device.hpp - a hardware device on a bus
// references: Guide to the Macintosh Family Hardware ch. 3, 6

#pragma once

#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/types.hpp"

namespace happymac {

// one chip implementation; the machine supplies the wiring
class Device {
public:
    virtual ~Device() = default;

    virtual const std::string& name() const = 0;

    // deviceAddress holds only the lines it receives; may stall
    virtual void access(BusCycle& cycle, Address deviceAddress) = 0;

    // the reset line changed; may itself drive signals
    virtual void reset(bool asserted) { (void)asserted; }

    // an i/o chip with its own timing; the faster processor asks
    virtual bool isIo() const { return false; }

    // plain storage: a read changes nothing and a value changes only when
    // written; idle passes and instruments read only these. A register is
    // never memory, whatever its timing
    virtual bool isMemory() const { return false; }
    // an instrument may read it (no time, no burst); memory, or a path to it
    virtual bool inspectable() const { return isMemory(); }

    // decoded on interrupt acknowledge cycles only (cpu space)
    virtual bool acknowledgeOnly() const { return false; }
};

}  // namespace happymac
