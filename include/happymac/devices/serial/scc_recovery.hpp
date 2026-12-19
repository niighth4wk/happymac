// scc_recovery.hpp - the glue's scc recovery hold-off
// references: GMFH ch. 3 and 10

#pragma once

#include "happymac/machines/machine.hpp"

namespace happymac {

// the glue holds back-to-back scc accesses 2.2 us
// the plus and earlier leave it to software
class SccRecovery {
public:
    static constexpr unsigned kNanoseconds = 2200;

    // clocks an access starting now must wait
    unsigned holdOff(Machine& machine, Hertz cpuClock, unsigned clocksOfAccess) {
        const Tick now = machine.scheduler().now();
        const Tick perClock = machine.clock().ticksPerCycle(cpuClock);
        unsigned hold = 0;
        if (recoveredAt_ > now && perClock != 0)
            hold = unsigned((recoveredAt_ - now + perClock - 1) / perClock);
        recoveredAt_ = now + Tick(hold + clocksOfAccess) * perClock +
                       Tick(machine.clock().masterRate()) * kNanoseconds / 1'000'000'000u;
        return hold;
    }

private:
    Tick recoveredAt_ = 0;
};

}  // namespace happymac
