// unseen_events.hpp - board events the processor cannot see, run ahead of it while its idle passes are counted
// references: MPC603e & EC603e RISC Microprocessors User's Manual ch. 8 (the bus tenures it stays exact for)

#pragma once

#include <algorithm>
#include <cstdint>

#include "happymac/core/scheduler.hpp"

namespace happymac {

// the board may stand ahead of the processor by such events alone, by less than a pass
class UnseenEvents {
public:
    // a batch: its start in time and processor clocks, a clock's ticks, and when the run must end
    struct Batch {
        Tick start = 0;
        uint64_t cycles = 0;
        Tick clock = 1, end = 0;
    };
    // run them up to the clock `until`, `pass` clocks before the run's end; the clock the next event comes at
    uint64_t run(Scheduler& s, const Batch& b, uint64_t until, uint64_t pass) {
        const Tick slack = Tick(pass) * b.clock;
        Tick limit = b.start + Tick(until - b.cycles) * b.clock;
        if (b.end < limit + slack) limit = b.end > slack ? b.end - slack : 0;
        const Tick next = std::min(s.runUnseen(limit), b.end);
        to_ = s.now();
        return b.cycles + clocksTo(b, next);
    }
    // the processor's clocks from the batch's start to an event, rounded up
    static uint64_t clocksTo(const Batch& b, Tick when) {
        if (when <= b.start) return 0;
        // in 64 bits when it fits: a 128-bit division costs more than a batch saves
        const Tick gap = when - b.start;
        const uint64_t ticks = uint64_t(b.clock);
        return gap < Tick(kGapLimit) ? std::min((uint64_t(gap) + ticks - 1) / ticks, kCycleLimit) : kCycleLimit;
    }
    // a tenure then begins at the processor's time, not the board's
    bool ahead(const Scheduler& s) const { return to_ && s.now() == to_; }

private:
    // past these, one more batch costs nothing
    static constexpr uint64_t kGapLimit = uint64_t(1) << 62, kCycleLimit = uint64_t(1) << 40;
    Tick to_ = 0;
};

}  // namespace happymac
