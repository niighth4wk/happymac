// idle_passes.cpp - an idle loop's passes repeated without running them
// references: M68040 User's Manual sec. 3.3 (atcs), 4.1 (caches), 10 (timing)

#include "happymac/cpu/m68k/idle_passes.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

#include "happymac/cpu/m68k/m68000_disasm.hpp"

namespace happymac {

namespace {

// --- images ---

// an object's bytes, appended; where they begin
template <class T>
size_t appendBytes(std::vector<uint8_t>& image, const T& object) {
    const size_t base = image.size();
    const auto* bytes = reinterpret_cast<const uint8_t*>(&object);
    image.insert(image.end(), bytes, bytes + sizeof object);
    return base;
}

// one member's bytes zeroed in an object's image
template <class T, class M>
void blank(std::vector<uint8_t>& image, size_t base, const T& object, const M& member) {
    const size_t at = base + size_t(reinterpret_cast<const uint8_t*>(&member) -
                                    reinterpret_cast<const uint8_t*>(&object));
    std::fill_n(image.begin() + std::ptrdiff_t(at), sizeof member, uint8_t(0));
}

template <class V>
void appendValue(std::vector<uint8_t>& image, V value) {
    appendBytes(image, value);
}

// whether `text` names `reg` ("D0") as a whole word
bool names(const std::string& text, const std::string& reg) {
    for (size_t at = text.find(reg); at != std::string::npos; at = text.find(reg, at + 1)) {
        const bool before = at == 0 || !std::isalnum(static_cast<unsigned char>(text[at - 1]));
        const size_t end = at + reg.size();
        const bool after = end >= text.size() || !std::isalnum(static_cast<unsigned char>(text[end]));
        if (before && after) return true;
    }
    return false;
}

// a two-bit replacement counter after n more passes like the last
unsigned stepCounter(unsigned now, unsigned before, uint64_t n) {
    return (now + unsigned(n & 3u) * ((now - before) & 3u)) & 3u;
}

}  // namespace

// --- the processor ---

M68000::IdleCounters M68000::idleCounters() const {
    IdleCounters c;
    c.execEnd = pipeline040_.execEnd;
    c.fpuFree = pipeline040_.fpuFree;
    c.icacheCounter = icache40_.counter;
    c.dcacheCounter = dcache40_.counter;
    c.icacheHits = icacheHits_;
    c.icacheMisses = icacheMisses_;
    c.dcacheHits = dcacheHits_;
    c.dcacheMisses = dcacheMisses_;
    c.untimed030 = untimed030_;
    c.untimed040 = untimed040_;
    c.exceptions = exceptions_;
    c.counterVictims = counterVictims040_;
    if (mmu040_) c.mmu = mmu040_->idleCounters();
    return c;
}

void M68000::idleImage(std::vector<uint8_t>& image) const {
    image.clear();
    const size_t base = appendBytes(image, *this);
    // counters, and what only makes lookups faster
    blank(image, base, *this, pipeline040_);
    blank(image, base, *this, icache40_.counter);
    blank(image, base, *this, icache40_.hint);
    blank(image, base, *this, dcache40_.counter);
    blank(image, base, *this, dcache40_.hint);
    blank(image, base, *this, icacheHits_);
    blank(image, base, *this, icacheMisses_);
    blank(image, base, *this, dcacheHits_);
    blank(image, base, *this, dcacheMisses_);
    blank(image, base, *this, untimed030_);
    blank(image, base, *this, untimed040_);
    blank(image, base, *this, exceptions_);
    // the fetch memo only repeats what translate and findLine would do
    blank(image, base, *this, fetchLines040_);
    blank(image, base, *this, icacheGeneration040_);
    // the rerun snapshot: retaken as each instruction begins (68020 on)
    if (mc68020Family()) blank(image, base, *this, preInstruction_);
    // the pipeline as the next instruction sees it: relative to the last
    const Pipeline040& p = pipeline040_;
    appendValue(image, p.calcEnd - p.execEnd);
    appendValue(image, p.baseStart - p.execEnd);
    // an fpu free by then no longer delays anything
    appendValue(image, p.fpuFree > p.execEnd ? p.fpuFree - p.execEnd : uint64_t(0));
    // tallies kept in maps: a pass must not add to them
    unsigned long long tally = 0;
    for (const auto& [where, count] : unexecutedCp_) tally += count;
    for (const auto& [word, count] : unimplemented_) tally += count;
    appendValue(image, tally);
    if (mmu040_) mmu040_->idleImage(image);
    if (fpu_) appendBytes(image, *fpu_);
}

void M68000::repeatIdlePasses(const IdleCounters& before, uint64_t n) {
    Pipeline040& p = pipeline040_;
    const uint64_t clocks = p.execEnd - before.execEnd;
    p.calcEnd += n * clocks;
    p.baseStart += n * clocks;
    // an fpu that the pass kept busy moves with it
    if (p.fpuFree != before.fpuFree) p.fpuFree += n * clocks;
    p.execEnd += n * clocks;
    icache40_.counter = stepCounter(icache40_.counter, before.icacheCounter, n);
    dcache40_.counter = stepCounter(dcache40_.counter, before.dcacheCounter, n);
    icacheHits_ += n * (icacheHits_ - before.icacheHits);
    icacheMisses_ += n * (icacheMisses_ - before.icacheMisses);
    dcacheHits_ += n * (dcacheHits_ - before.dcacheHits);
    dcacheMisses_ += n * (dcacheMisses_ - before.dcacheMisses);
    untimed030_ += n * (untimed030_ - before.untimed030);
    untimed040_ += n * (untimed040_ - before.untimed040);
    // the tally wraps as running the passes would wrap it
    for (size_t v = 0; v < exceptions_.size(); ++v)
        exceptions_[v] += uint32_t(n) * (exceptions_[v] - before.exceptions[v]);
    if (mmu040_) mmu040_->repeatIdlePasses(before.mmu, n);
}

// --- the mmu ---

void Mc68040Mmu::idleImage(std::vector<uint8_t>& image) const {
    const size_t base = appendBytes(image, *this);
    blank(image, base, *this, imemo_);
    blank(image, base, *this, dmemo_);
    blank(image, base, *this, iatc_.counter);
    blank(image, base, *this, iatc_.hint);
    blank(image, base, *this, datc_.counter);
    blank(image, base, *this, datc_.hint);
}

void Mc68040Mmu::repeatIdlePasses(const IdleCounters& before, uint64_t n) {
    iatc_.counter = stepCounter(iatc_.counter, before.instruction, n);
    datc_.counter = stepCounter(datc_.counter, before.data, n);
}

// --- finding and proving a pass ---

bool IdlePasses::look(M68000& cpu, Machine& m, const ProcessorPace& pace) {
    countdown_ = 1;
    machine_ = &m;
    const auto& st = cpu.state();
    if (!cpu.mc68040() || st.stopped || st.halted || cpu.heldInReset()) {
        headProved_ = false;
        giveUp();
        return false;
    }
    Scheduler& s = m.scheduler();
    switch (phase_) {
    case Phase::Waiting:
        // the instruction about to run is the head to try
        head_ = st.pc;
        headProved_ = false;
        tries_ = 0;
        begin(cpu, m, pace);
        return false;
    case Phase::Seeking:
        if (st.pc == head_) {
            tries_ = 0;
            begin(cpu, m, pace);
        } else if (++seekSteps_ > kPassLimit) {
            headProved_ = false;
            giveUp();
        }
        return false;
    case Phase::Recording:
        break;
    }
    ++steps_;
    if (m.busEffects() != bus_ || s.eventsRun() != events_ || steps_ > kPassLimit) {
        giveUp();
        return false;
    }
    if (st.pc != head_) {
        pcs_.push_back(st.pc);
        return false;
    }
    cpu.idleImage(scratch_);
    counter_ = -1;
    if (((scratch_ != image_ || cpu.idleCounters().counterVictims != counters_.counterVictims) &&
         (counter_ = countdown(cpu, m)) < 0) ||
        !provePace(m, pace)) {
        // the first pass may settle something; the head gets a few
        if (++tries_ >= kTries) {
            headProved_ = false;
            giveUp();
            return false;
        }
        image_.swap(scratch_);
        d_ = st.d;
        pcs_.assign(1, head_);
        steps_ = 0;
        started_ = s.now();
        counters_ = cpu.idleCounters();
        markPace(m, pace);
        return false;
    }
    passSteps_ = steps_;
    passTicks_ = s.now() - started_;
    headProved_ = true;
    tries_ = 0;
    return true;
}

void IdlePasses::markPace(const Machine& m, const ProcessorPace& pace) {
    multiplierAt_ = pace.multiplier();
    nearAt_ = pace.nearIo();
    farAt_ = pace.farCycles();
    lastIoAt_ = m.lastIoAccess();
}

bool IdlePasses::provePace(Machine& m, const ProcessorPace& pace) {
    if (pace.multiplier() != multiplierAt_) return false;
    passHasIo_ = m.lastIoAccess() != lastIoAt_;
    if (multiplierAt_ == 1) {
        charge_ = Charge::Fixed;
        passNearIo_ = false;
        return true;
    }
    const unsigned long long near = pace.nearIo() - nearAt_;
    const bool io = m.lastIoAccess() != lastIoAt_;
    // all in full: each pass's i/o opens the window the next one runs in, so no
    // instruction is further from the last i/o than a pass
    if (io && near == steps_ && m.scheduler().now() - started_ < pace.ioWindow()) {
        charge_ = Charge::Fixed;
        passNearIo_ = true;
        return true;
    }
    // all at the fraction, and no i/o to open the window again
    if (!io && near == 0) {
        charge_ = Charge::Fraction;
        passNearIo_ = false;
        passCycles_ = Tick(pace.farCycles() - farAt_);
        return passCycles_ != 0;
    }
    return false;
}

void IdlePasses::begin(M68000& cpu, Machine& m, const ProcessorPace& pace) {
    phase_ = Phase::Recording;
    countdown_ = 1;
    steps_ = 0;
    started_ = m.scheduler().now();
    bus_ = m.busEffects();
    events_ = m.scheduler().eventsRun();
    counters_ = cpu.idleCounters();
    cpu.idleImage(image_);
    d_ = cpu.state().d;
    pcs_.assign(1, cpu.state().pc);
    markPace(m, pace);
}

int IdlePasses::countdown(M68000& cpu, Machine& m) {
    auto& st = cpu.state();
    // one data register changed, one less
    int r = -1;
    for (int i = 0; i < 8; ++i)
        if (st.d[size_t(i)] != d_[size_t(i)]) {
            if (r >= 0) return -1;
            r = i;
        }
    if (r < 0) return -1;
    const uint32_t was = d_[size_t(r)], now = st.d[size_t(r)];
    // a DBcc's low word, not yet run out
    const bool word = !((was ^ now) & 0xFFFF0000u) && ((was - now) & 0xFFFFu) == 1u &&
                      (now & 0xFFFFu) != 0xFFFFu;
    // a SUBQ.L #1 that will still branch back: its flags alike (n, z, v, c clear)
    const bool whole = was - now == 1u && now >= 2u && now <= 0x7FFFFFFFu;
    if (!word && !whole) return -1;
    // otherwise the same pass
    st.d[size_t(r)] = was;
    cpu.idleImage(patched_);
    st.d[size_t(r)] = now;
    if (patched_ != image_ || cpu.idleCounters().counterVictims != counters_.counterVictims)
        return -1;
    // one DBcc or SUBQ.L #1 counts with it and no other instruction names it
    bool unread = true;
    auto readWord = [&](Address logical) -> uint16_t {
        Address physical = logical;
        if (const Mc68040Mmu* mmu = cpu.mmu040()) {
            const auto table = [&](Address a) {
                BusData v = 0;
                if (!m.inspect(a, 4, v)) unread = false;
                return uint32_t(v);
            };
            if (!mmu->peek(logical, (st.sr & 0x2000u) != 0u, Mc68040Mmu::Unit::Instruction,
                           table, physical))
                unread = false;
        }
        BusData v = 0;
        if (!m.inspect(physical, 2, v)) unread = false;
        return uint16_t(v);
    };
    std::vector<Address> pcs = pcs_;
    std::sort(pcs.begin(), pcs.end());
    pcs.erase(std::unique(pcs.begin(), pcs.end()), pcs.end());
    const std::string reg = "D" + std::to_string(r);
    unsigned dbcc = 0, subq = 0;
    for (const Address pc : pcs) {
        const std::string t = disassemble(pc, readWord).text;
        if (!unread) return -1;
        if (t.rfind("MOVEM", 0) == 0 || t.rfind("LINE", 0) == 0 || t.rfind("DC.", 0) == 0) return -1;
        if (!names(t, reg)) continue;
        if (t == "SUBQ.L #$1," + reg) {
            ++subq;
            continue;
        }
        const size_t space = t.find(' ');
        if (t.rfind("DB", 0) != 0 || space == std::string::npos ||
            t.compare(space + 1, reg.size() + 1, reg + ",") != 0)
            return -1;
        ++dbcc;
    }
    if (dbcc + subq != 1 || (dbcc != 0 && !word) || (subq != 0 && !whole)) return -1;
    counterLong_ = subq != 0;
    counterLeft_ = counterLong_ ? now - 1u : now & 0xFFFFu;
    return r;
}

void IdlePasses::giveUp() {
    // a proved head gets one more try once something has broken its pass
    if (headProved_) {
        headProved_ = false;
        phase_ = Phase::Seeking;
        seekSteps_ = 0;
        countdown_ = 1;
        return;
    }
    phase_ = Phase::Waiting;
    countdown_ = wait_;
    wait_ = std::min(wait_ * 2u, kLongestWait);
}

uint64_t IdlePasses::room(const Scheduler& s, const ProcessorPace& pace, Tick until,
                          unsigned long long instructions) const {
    const Tick now = s.now();
    // a host poll waits for the passes' end, as if the host answered then
    const Tick next = s.nextMachineEventTime(&quietBound_);
    if (passTicks_ == 0 || passSteps_ == 0 || next <= now + 1u || until <= now) return 0;
    // the last pass repeated must end before the next event is due
    Tick span = next - now - 1u;
    if (until - now < span) span = until - now;
    const Tick byTime = charge_ == Charge::Fraction ? pace.farUnitsWithin(span, passCycles_)
                                                    : span / passTicks_;
    uint64_t byBudget = instructions / passSteps_;
    // a countdown: only the passes before it runs out
    if (counter_ >= 0 && counterLeft_ < byBudget) byBudget = counterLeft_;
    return byTime < Tick(byBudget) ? uint64_t(byTime) : byBudget;
}

void IdlePasses::repeat(M68000& cpu, Scheduler& s, ProcessorPace& pace, uint64_t n) {
    if (n != 0) {
        cpu.repeatIdlePasses(counters_, n);
        if (counter_ >= 0) {
            uint32_t& d = cpu.state().d[size_t(counter_)];
            d = counterLong_ ? d - uint32_t(n)
                             : (d & 0xFFFF0000u) | ((d - uint32_t(n)) & 0xFFFFu);
        }
        // nothing but host polls is due before this: time only moves
        Tick spent = Tick(n) * passTicks_;
        if (charge_ == Charge::Fraction) spent = pace.chargeFar(Tick(n) * passCycles_);
        else if (passNearIo_) pace.countNearIo(n * passSteps_);
        const Tick end = s.now() + spent;
        // each pass's i/o, last at the same place in the last pass
        if (passHasIo_) machine_->moveLastIoAccess(spent);
        s.deferHostPolls(end);
        s.runUntil(end);
        repeated_ += n * passSteps_;
    }
    if (n * passSteps_ >= kWorthwhile) {
        fruitless_ = 0;
        wait_ = kFirstWait;
    } else if (!quietBound_ && ++fruitless_ >= kFruitless) {
        // events come too often for a pass to fit between them: look less
        fruitless_ = 0;
        headProved_ = false;
        giveUp();
        return;
    }
    // the next pass begins here
    if (counter_ >= 0) {
        cpu.idleImage(image_);
        d_ = cpu.state().d;
    }
    pcs_.assign(1, head_);
    steps_ = 0;
    started_ = s.now();
    bus_ = machine_->busEffects();
    events_ = s.eventsRun();
    counters_ = cpu.idleCounters();
    markPace(*machine_, pace);
}

}  // namespace happymac
