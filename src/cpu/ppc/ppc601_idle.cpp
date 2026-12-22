// ppc601_idle.cpp - an idle loop's passes repeated without running them
// references: PowerPC 601 RISC Microprocessor User's Manual, ch. 4 (the cache), 6 (the utlb), 7 (timing)

// a pass that touched nothing outside the 601 and came back to its start repeats exactly

#include "happymac/cpu/ppc/ppc601.hpp"

#include <algorithm>
#include <cstring>

namespace happymac {

namespace {

// values' bytes, one after another, into a buffer sized once
struct ImageWriter {
    std::vector<uint8_t>& image;
    size_t at = 0;
    template <class T>
    void operator()(const T& value) {
        if (at + sizeof value > image.size()) image.resize(std::max<size_t>(image.size() * 2, at + sizeof value));
        std::memcpy(image.data() + at, &value, sizeof value);
        at += sizeof value;
    }
};

// below this no pipeline clock can delay anything
uint64_t floorOf(uint64_t ie, uint64_t next) {
    const uint64_t low = std::min(ie, next);
    return low > 2 ? low - 2 : 0;
}

}  // namespace

// --- the state a pass must come back to ---

// no dec or rtc: they move only between batches
void Ppc601::idleImage(std::vector<uint8_t>& buffer) const {
    if (buffer.empty()) buffer.resize(4096);  // then the image's own size, which never changes
    ImageWriter append{buffer};
    append(r_);  // first: a counter pass compares the gprs apart
    append(f_);
    const uint32_t words[] = {fpscr_, pc_,   nextPc_, word_,  cr_,   xer_,   lr_,   ctr_,        mq_,
                              msr_,   srr0_, srr1_,   dsisr_, dar_,  sdr1_,  ear_,  hid0_,       hid1_,
                              hid2_,  hid5_, hid15_,  accessWim_, lastPhysical_, reservationAddress_,
                              reservationPhysical_, uint32_t(state_)};
    append(words);
    append(sprg_);
    append(bat_);
    append(sr_);
    const uint8_t flags[] = {uint8_t(reserved_), uint8_t(decrementerRequest_), uint8_t(externalInterrupt_)};
    append(flags);
    append(lru_);
    append(utlbReplace_);
    // the pipeline, relative to its clock
    const Timing& t = timing_;
    const uint64_t low = floorOf(t.ie, t.next);
    auto relative = [&](uint64_t clock) { append(int64_t(clock - t.clock)); };
    auto late = [&](uint64_t clock) { append(int64_t(std::max(clock, low) - t.clock)); };
    relative(t.ie);
    relative(t.next);
    // the faster processor's settled clocks are all at the floor, and stay there
    append(uint8_t(fasterSettled()));
    if (fasterSettled()) {
        const uint8_t kinds[] = {uint8_t(t.kind), uint8_t(t.before)};
        append(kinds);
        buffer.resize(append.at);
        return;
    }
    for (uint64_t c : {t.iwa, t.lastBe, t.unresolved, t.fpu, t.fpscr, t.id1, t.id2, t.id3}) late(c);
    for (uint64_t c : t.gpr) late(c);
    for (uint64_t c : t.fpr) late(c);
    for (uint64_t c : t.crForBranch) late(c);
    for (uint64_t c : t.crForIu) late(c);
    for (uint64_t c : t.fpDone) late(c);
    const uint8_t kinds[] = {uint8_t(t.fpNext), uint8_t(t.kind), uint8_t(t.before), uint8_t(t.linked),
                             uint8_t(t.backward), t.branchForm, t.bo, t.bi};
    append(kinds);
    buffer.resize(append.at);
}

// the faster processor moves only clock, ie and next (and the branch unit's fields not at
// all): a pipeline clock once at or below the floor stays below it, so a settled pipeline
// is settled until the exact 601 runs again
bool Ppc601::fasterSettled() const {
    if (!faster_) return false;
    if (fasterSettled_) return true;
    const Timing& t = timing_;
    const uint64_t low = floorOf(t.ie, t.next);
    bool above = false;
    auto check = [&](uint64_t c) { above = above || c > low; };
    for (uint64_t c : {t.iwa, t.lastBe, t.unresolved, t.fpu, t.fpscr, t.id1, t.id2, t.id3}) check(c);
    for (uint64_t c : t.gpr) check(c);
    for (uint64_t c : t.fpr) check(c);
    for (uint64_t c : t.crForBranch) check(c);
    for (uint64_t c : t.crForIu) check(c);
    for (uint64_t c : t.fpDone) check(c);
    fasterSettled_ = !above;
    return fasterSettled_;
}

// --- finding and proving a pass ---

void Ppc601::idleBegin() {
    idle_.phase = IdlePhase::Recording;
    idle_.proven = false;
    idle_.steps = 0;
    idle_.startClock = timing_.clock;
    idle_.startInstructions = instructions_;
    idle_.cacheChanges = cacheChanges_;
    idle_.tlbWrites = tlbWrites_;
    idle_.cacheWritten = false;
    idle_.counter = false;
    idleImage(idle_.image);
    idleNewPass();
}

// a new pass from the head: its trace and its writes start empty
void Ppc601::idleNewPass() {
    if (idle_.trace.capacity() < kIdleCounterSteps) idle_.trace.reserve(kIdleCounterSteps);
    idle_.trace.clear();
    idle_.tracing = idle_.traced = true;
    idle_.writes = 0;
}

// a store changed a modified sector's bytes: one word may count, more may not
void Ppc601::idleNoteWrite(uint32_t physical, unsigned bytes, const uint8_t* before) {
    if (idle_.writes == 0) {
        idle_.writes = 1;
        idle_.writtenAt = physical;
        idle_.writtenBytes = uint8_t(bytes);
        uint32_t v = 0;
        for (unsigned i = 0; i < bytes && i < 4; ++i) v = v << 8 | before[i];
        idle_.writtenFrom = v;
    } else if (physical != idle_.writtenAt || bytes != idle_.writtenBytes) {
        idle_.cacheWritten = true;
    }
}

void Ppc601::idleGiveUp() {
    idle_.phase = IdlePhase::Waiting;
    idle_.tracing = false;
    idle_.proven = false;
    idle_.countdown = idle_.wait;
    idle_.stride = 1;
    idle_.wait = std::min(idle_.wait * 2u, kIdleLongestWait);
}

void Ppc601::idleRunBegins() {
    // seek the head again; a pass cut every batch is not idle
    if (idle_.phase == IdlePhase::Waiting) return;
    idle_.countdown = idle_.stride = 1;
    if (idle_.phase != IdlePhase::Recording) return;
    if (!idle_.proven && ++idle_.tries >= kIdleTries) {
        idleGiveUp();
        return;
    }
    idle_.phase = IdlePhase::Seeking;
    idle_.tracing = idle_.traced = false;  // the pass's instructions until the head go untraced
    idle_.steps = 0;
}

void Ppc601::idleLook(uint64_t count, uint64_t untilCycles) {
    const unsigned ran = idle_.stride;
    idle_.countdown = idle_.stride = 1;
    if (trace_ || exceptionTrace_) {  // an instrument sees every instruction
        idleGiveUp();
        return;
    }
    if (idle_.phase == IdlePhase::Waiting) {
        // the instruction about to run is the head to try
        idle_.head = pc_;
        idle_.tries = 0;
        idle_.fruitless = 0;
        idleBegin();
        return;
    }
    idle_.steps += ran;
    if (idle_.steps > kIdlePassLimit) {
        idleGiveUp();
        return;
    }
    if (pc_ != idle_.head) return;
    if (idle_.phase == IdlePhase::Seeking && !idle_.proven) {
        idleBegin();
        return;
    }
    // whole passes whose last instruction still ends before the batch's end, within the budget
    auto fits = [&](uint64_t clocks, uint64_t steps) -> uint64_t {
        if (untilCycles <= timing_.clock || count <= stepsThisRun_ + 1) return 0;
        const uint64_t byClocks = (untilCycles - timing_.clock - 1) / clocks;
        const uint64_t stepsLeft = count - stepsThisRun_ - 1;
        // min(byClocks, stepsLeft / steps), the second division only when it decides
        uint64_t product = 0;
        return !__builtin_mul_overflow(byClocks, steps, &product) && product <= stepsLeft ? byClocks
                                                                                         : stepsLeft / steps;
    };
    const uint64_t room = idle_.proven ? fits(idle_.passClocks, idle_.passSteps) : 0;
    if (idle_.proven && room == 0) {
        // no room for a pass: the state is checked where one fits
        idle_.phase = IdlePhase::Recording;
        idle_.steps = 0;
        if (idle_.passSteps > 1) idle_.countdown = idle_.stride = unsigned(idle_.passSteps);
        return;
    }
    idleImage(idle_.scratch);
    const bool same = idle_.scratch == idle_.image && !idle_.cacheWritten && idle_.cacheChanges == cacheChanges_ &&
                      idle_.tlbWrites == tlbWrites_ && idle_.writes == 0;
    // or the same but for one counted word, and the registers carrying it
    const bool counted = !same && (idle_.proven ? idle_.counter && idleCounterHolds() : idleCounterPass());
    const bool wasProven = idle_.proven;
    if (!idle_.proven) {
        if (!(same || counted) || timing_.clock <= idle_.startClock) {
            // the first pass may settle something; the head gets a few
            if (++idle_.tries >= kIdleTries) {
                idleGiveUp();
                return;
            }
            idleBegin();
            return;
        }
        idle_.proven = true;
        idle_.counter = counted;
        idle_.tracing = false;
        idle_.passClocks = timing_.clock - idle_.startClock;
        idle_.passSteps = idle_.steps;
        idle_.passInstructions = instructions_ - idle_.startInstructions;
    } else if (!same && !counted) {
        idle_.tries = 0;
        idleBegin();  // left the proven state; this may be a new one
        return;
    }
    idle_.phase = IdlePhase::Recording;
    idle_.tries = 0;
    idle_.steps = 0;
    // nothing above moved the clock or the steps: a proven pass's room is still the room
    const uint64_t n = wasProven ? room : fits(idle_.passClocks, idle_.passSteps);
    if (n) {
        idleRepeat(n);
        idle_.fruitless = 0;
        idle_.wait = kIdleFirstWait;
    } else {
        // too short a window to repeat any, too often: look less
        if (++idle_.fruitless >= kIdleFruitless) {
            idleGiveUp();
            return;
        }
    }
    // the next head is a pass away
    if (idle_.passSteps > 1) idle_.countdown = idle_.stride = unsigned(idle_.passSteps);
}

// --- a counter pass ---

namespace {
// the instructions a counter pass may hold (601UM ch. 10)
constexpr uint32_t kOpAddi = 14, kOpAddis = 15, kOpBc = 16, kOpB = 18, kOpBranchToRegister = 19, kOpOri = 24,
                   kOpLwz = 32, kOpStw = 36;
constexpr uint32_t kXoBclr = 16, kXoBcctr = 528;
constexpr uint32_t kNop = 0x60000000;  // ori r0,r0,0
uint32_t readWord(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
}  // namespace

uint8_t* Ppc601::idleWord(uint32_t at) const {
    if (faster_) return const_cast<Ppc601*>(this)->fastBytes(at, true);
    const CacheLine* line = findLine(at);
    if (!line) return nullptr;
    return const_cast<uint8_t*>(line->data.data()) + (at & uint32_t(line->data.size() - 1));
}

// the one word this pass changed goes only through adds, copies and back to
// itself, and nothing branches on it or addresses with it: every pass is this one
bool Ppc601::idleCounterPass() {
    if (idle_.writes != 1 || idle_.writtenBytes != 4 || (idle_.writtenAt & 3u) || !idle_.traced ||
        idle_.trace.empty() || idle_.cacheWritten || idle_.cacheChanges != cacheChanges_ ||
        idle_.tlbWrites != tlbWrites_)
        return false;
    const uint32_t at = idle_.writtenAt;
    const uint8_t* word = idleWord(at);
    if (!word) return false;
    const uint32_t step = readWord(word) - idle_.writtenFrom;
    if (step == 0) return false;
    // the registers that changed (by as much, checked last)
    uint32_t changed = 0;
    for (unsigned r = 0; r < 32; ++r)
        if (r_[r] != imageGpr(r)) changed |= 1u << r;
    // the values that come from the word or from those registers, through the pass
    uint32_t carried = changed;
    bool storedCarried = false;
    auto isCarried = [&](uint32_t r) { return (carried >> r & 1u) != 0; };
    auto carry = [&](uint32_t r, bool on) { carried = on ? carried | 1u << r : carried & ~(1u << r); };
    for (const Idle::Traced& t : idle_.trace) {
        const uint32_t w = t.word, op = w >> 26, d = (w >> 21) & 31u, a = (w >> 16) & 31u;
        switch (op) {
        case kOpLwz:
        case kOpStw: {
            if ((a && isCarried(a)) || t.accesses != 1) return false;
            const bool word = t.physical == at && t.bytes == 4;
            if (!word && t.physical < at + 4 && at < t.physical + t.bytes) return false;
            if (op == kOpLwz) carry(d, word);
            else if (word) storedCarried = isCarried(d);
            else if (isCarried(d)) return false;  // carried into other memory
            break;
        }
        case kOpAddi:
        case kOpAddis: carry(d, a && isCarried(a)); break;
        case kOpOri:  // ori rA,rS: rS is the first field
            if (w == kNop) break;
            if (isCarried(d)) return false;
            carry(a, false);
            break;
        case kOpB:
        case kOpBc: break;
        case kOpBranchToRegister: {
            const uint32_t xo = (w >> 1) & 1023u;
            if (xo != kXoBclr && xo != kXoBcctr) return false;
            break;
        }
        default: return false;
        }
    }
    // and the rest came back to where the pass began
    if (!storedCarried || carried != changed || !idleShifted(changed, step)) return false;
    idle_.counterAt = at;
    idle_.counterBase = idle_.writtenFrom;
    idle_.counterStep = step;
    idle_.counterRegisters = changed;
    return true;
}

// at a head since: the word and its registers moved on alike, nothing else changed;
// the proof holds whatever they hold, so the passes go on from here as from the first
bool Ppc601::idleCounterHolds() const {
    if (idle_.cacheWritten || idle_.cacheChanges != cacheChanges_ || idle_.tlbWrites != tlbWrites_ ||
        (idle_.writes && (idle_.writtenAt != idle_.counterAt || idle_.writtenBytes != 4)))
        return false;
    const uint8_t* word = idleWord(idle_.counterAt);
    if (!word) return false;
    const uint32_t now = readWord(word);
    return idleShifted(idle_.counterRegisters, now - idle_.counterBase);
}

// the image just taken against the head's: the same, but the gprs in mask moved by `by`
bool Ppc601::idleShifted(uint32_t mask, uint32_t by) const {
    const std::vector<uint8_t>& now = idle_.scratch;
    const std::vector<uint8_t>& was = idle_.image;
    constexpr size_t kGprBytes = sizeof r_;
    if (now.size() != was.size() || now.size() < kGprBytes ||
        std::memcmp(now.data() + kGprBytes, was.data() + kGprBytes, now.size() - kGprBytes))
        return false;
    for (unsigned r = 0; r < 32; ++r)
        if (r_[r] != imageGpr(r) + ((mask >> r & 1u) ? by : 0u)) return false;
    return true;
}

// a gpr as the head's image holds it
uint32_t Ppc601::imageGpr(unsigned r) const {
    uint32_t v = 0;
    std::memcpy(&v, idle_.image.data() + r * sizeof v, sizeof v);
    return v;
}

// n passes like the proven one: every clock the pipeline still waits on moves n passes on
void Ppc601::idleRepeat(uint64_t n) {
    Timing& t = timing_;
    const uint64_t low = floorOf(t.ie, t.next);
    const uint64_t by = n * idle_.passClocks;
    auto shift = [&](uint64_t& c) {
        if (c > low) c += by;
    };
    shift(t.ie);
    shift(t.next);
    if (fasterSettled()) goto shifted;  // none above the floor to move
    for (uint64_t* c : {&t.iwa, &t.lastBe, &t.unresolved, &t.fpu, &t.fpscr, &t.id1, &t.id2, &t.id3})
        shift(*c);
    for (uint64_t& c : t.gpr) shift(c);
    for (uint64_t& c : t.fpr) shift(c);
    for (uint64_t& c : t.crForBranch) shift(c);
    for (uint64_t& c : t.crForIu) shift(c);
    for (uint64_t& c : t.fpDone) shift(c);
shifted:
    t.clock += by;
    if (idle_.counter) {
        // the word, held modified in the cache, and its registers, n steps on (mod 2^32)
        const uint32_t add = uint32_t(n) * idle_.counterStep;
        for (unsigned r = 0; r < 32; ++r)
            if (idle_.counterRegisters >> r & 1u) r_[r] += add;
        uint8_t* p = idleWord(idle_.counterAt);
        notePageWrite(idle_.counterAt);
        const uint32_t v = readWord(p) + add;
        for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * (3 - i)));
    }
    instructions_ += n * idle_.passInstructions;
    stepsThisRun_ += n * idle_.passSteps;
    stepClock_ = t.clock;
    idle_.repeated += n * idle_.passSteps;
}

}  // namespace happymac
