// via_bus_sync.hpp - a 6522 access waits for the e clock
// references: WDC W65C22 data sheet; MC68000 User's Manual 3.7; GMFH ch. 4

#pragma once

#include "happymac/machines/machine.hpp"

namespace happymac {

// an access waits for the next e edge, then a whole period
// the phase is a free-running grid from time zero
class ViaBusSync {
public:
    // e clock, cpu clock and the access's own clocks
    unsigned holdOff(Machine& machine, Hertz cpuClock, Hertz eClock,
                     unsigned clocksOfAccess) const {
        const Tick now = machine.scheduler().now();
        const Tick perClock = machine.clock().ticksPerCycle(cpuClock);
        const Tick period = machine.clock().ticksPerCycle(eClock);
        if (perClock == 0 || period == 0) return 0;
        const Tick intoPeriod = now % period;
        const Tick toEdge = intoPeriod == 0 ? 0 : period - intoPeriod;
        const unsigned syncClocks = unsigned((toEdge + perClock - 1) / perClock);
        const unsigned periodClocks = unsigned((period + perClock - 1) / perClock);
        return syncClocks + (periodClocks > clocksOfAccess ? periodClocks - clocksOfAccess : 0u);
    }
};

}  // namespace happymac
