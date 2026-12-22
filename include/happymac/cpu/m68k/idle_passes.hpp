// idle_passes.hpp - an idle loop's passes repeated without running them
// references: M68040 User's Manual sec. 3.3 (atcs), 4.1 (caches), 10 (timing)
//
// a pass from a loop's head that made no bus cycle but memory reads, saw no
// event, let no counter choose a cache line and came back to the state it
// began in will repeat exactly until something outside the processor
// changes, and nothing can before the next event: so the host counts those
// passes' instructions and time without running them. a host poll (a cable's
// socket) waits for the passes' end, as if the host answered then. the counters it leaves
// out of the state (replacement counters, tallies, the pipeline's clocks)
// are moved on as the passes would have moved them.
//
// a device read counts as a memory read when the device marks it steady
// (bus.hpp). a pass that differs only in one data register, one less each
// pass, counts down: by a DBcc on its low word, or a SUBQ.L #1 on the whole
// register kept positive (its flags then alike). when no other instruction
// of the pass names that register, the passes are alike until the count
// runs out, and only those before it are counted
//
// with the experimental faster processor a pass's time varies with the pace's
// carried fraction and the full-speed window after i/o, so a pass is proved
// only where its time is known: every instruction near i/o, the pass's own
// (each pass the same, charged in full), or none, with no i/o in it (the
// fraction over n passes worked out at once)

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "happymac/core/scheduler.hpp"
#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/processor_pace.hpp"

namespace happymac {

class IdlePasses {
public:
    // after a step and its time: true when a pass has just repeated itself.
    // the caller counts steps itself and looks again after nextLookIn() more
    bool look(M68000& cpu, Machine& m, const ProcessorPace& pace);
    unsigned nextLookIn() const { return countdown_; }
    // a caller that stops counting keeps what was left of the wait
    void lookIn(unsigned long long steps) {
        countdown_ = steps == 0 ? 1u : unsigned(steps < kLongestWait ? steps : kLongestWait);
    }

    unsigned long long passInstructions() const { return passSteps_; }
    Tick passTicks() const { return passTicks_; }

    // whole passes that end before the next event, by `until`, and within
    // an instruction budget
    uint64_t room(const Scheduler& s, const ProcessorPace& pace, Tick until,
                  unsigned long long instructions) const;
    // n passes counted: the processor's counters, then the machine's time
    void repeat(M68000& cpu, Scheduler& s, ProcessorPace& pace, uint64_t n);

    // instructions counted without being run (diagnostic)
    unsigned long long repeated() const { return repeated_; }
private:
    void begin(M68000& cpu, Machine& m, const ProcessorPace& pace);
    // the pace and the i/o as a pass begins
    void markPace(const Machine& m, const ProcessorPace& pace);
    // how the proved pass is charged, or false when its time is not known
    bool provePace(Machine& m, const ProcessorPace& pace);
    void giveUp();
    // a countdown pass that is otherwise this one; its register or -1
    int countdown(M68000& cpu, Machine& m);

    enum class Phase { Waiting, Seeking, Recording };
    // a head is tried after this many steps; doubled while none is found
    static constexpr unsigned kFirstWait = 4096;
    static constexpr unsigned kLongestWait = 1u << 20;
    // a pass longer than this is not an idle loop's
    static constexpr unsigned kPassLimit = 20000;
    static constexpr unsigned kTries = 3;
    // proving a pass costs about this many instructions' work; proved passes
    // in a row that repeat fewer before looking less
    static constexpr unsigned long long kWorthwhile = 4096;
    static constexpr unsigned kFruitless = 4;

    Machine* machine_ = nullptr;
    Phase phase_ = Phase::Waiting;
    unsigned countdown_ = kFirstWait;
    unsigned wait_ = kFirstWait;
    Address head_ = 0;
    bool headProved_ = false;
    unsigned tries_ = 0;
    unsigned fruitless_ = 0;
    unsigned seekSteps_ = 0;
    // the pass under way
    unsigned steps_ = 0;
    Tick started_ = 0;
    unsigned long long bus_ = 0;
    unsigned long long events_ = 0;
    M68000::IdleCounters counters_{};
    std::vector<uint8_t> image_;
    std::vector<uint8_t> scratch_;
    // the data registers when image_ was taken, and the pass's instructions
    std::array<uint32_t, 8> d_{};
    std::vector<Address> pcs_;
    std::vector<uint8_t> patched_;
    // the last pass proved: its countdown register, or -1, and how many
    // more passes are alike before the DBcc's count runs out
    int counter_ = -1;
    uint64_t counterLeft_ = 0;
    // the countdown's width: a DBcc's low word, or the whole register
    bool counterLong_ = false;
    // the pace as the pass began
    unsigned multiplierAt_ = 1;
    unsigned long long nearAt_ = 0, farAt_ = 0;
    Tick lastIoAt_ = 0;
    // the last pass proved: its time, or (at the fraction) its cycles
    enum class Charge { Fixed, Fraction };
    Charge charge_ = Charge::Fixed;
    bool passNearIo_ = false;
    // the last room ended at a quiet event: the pass runs through it and goes on
    mutable bool quietBound_ = false;
    bool passHasIo_ = false;
    Tick passCycles_ = 0;
    unsigned long long passSteps_ = 0;
    Tick passTicks_ = 0;
    unsigned long long repeated_ = 0;
};

}  // namespace happymac
