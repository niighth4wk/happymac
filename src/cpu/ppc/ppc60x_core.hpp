// ppc60x_core.hpp - the 603 and 604: reset, running, exceptions and special registers
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD, "603UM"), ch. 2,
// 4, 6 and appendix C; PowerPC 604 RISC Microprocessor User's Manual ("604UM"), ch. 2, 4; PowerPC Microprocessor Family: The Programming Environments (32-bit)

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>

#include "ppc60x_internal.hpp"

namespace happymac {

using namespace ppc;

namespace {
// hid0 (603UM table 2-2)
constexpr uint32_t kHid0Doze = 1u << 23, kHid0Nap = 1u << 22, kHid0Sleep = 1u << 21;
constexpr uint32_t kHid0Icfi = 1u << 11, kHid0Dcfi = 1u << 10;
// srr1 after TEA (603UM table 4-10)
constexpr uint32_t kSrr1Tea = 1u << 18;
// mmcr0: counting off, what else may stop it or interrupt, and the events counted here (604UM tables 2-4 to 2-6)
constexpr uint32_t kMmcrFreeze = 1u << 31, kMmcrEnable = 1u << 26, kMmcrDiscount = 1u << 25, kMmcrOnTimeBase = 1u << 22;
constexpr uint32_t kMmcrFirstSignals = 1u << 15, kMmcrSecondSignals = 1u << 14, kMmcrSecondWaits = 1u << 13;
constexpr uint32_t kMmcrConditions = 0x7E000000u | kMmcrOnTimeBase | 0x0000E000u;
constexpr uint32_t kDabrAny = 3;  // a load or a store (604UM 2.1.2.2)
constexpr uint32_t kEventCycles = 1, kEventInstructions = 2, kEventMask = 31;  // five bits select (604UM 9.1.2.1)
}  // namespace

template <class Model>
Ppc60x<Model>::Ppc60x() { hardReset(); }

// --- reset (603UM table 4-8; what it calls unknown starts at 0 here) ---

template <class Model>
void Ppc60x<Model>::hardReset() {
    r_.fill(0);
    hidden_.fill(0);
    f_.fill(0);
    fpscr_ = floatEnabled_ = 0;
    cr_ = xer_ = lr_ = ctr_ = 0;
    msr_ = msr60x::kHardReset;
    srr0_ = srr1_ = dsisr_ = dar_ = sdr1_ = ear_ = hid0_ = iabr_ = 0;
    dmiss_ = dcmp_ = hash1_ = hash2_ = imiss_ = icmp_ = rpa_ = 0;
    dabr_ = pir_ = mmcr0_ = mmcr1_ = sia_ = sda_ = 0;
    if constexpr (k750) {
        l2_.reset();
        l2BusyUntil_ = 0;
        l2Wait_ = ictc_ = 0;
        thrm_.fill(0);
    }
    pmc_.fill(0);
    pmcFrom_.fill(0);
    notes_ = {};
    monitored_ = monitorSignalled_ = monitorRequest_ = accessesWatched_ = false;
    predictor_ = {};
    sprg_.fill(0);
    ibat_.fill(0);
    dbat_.fill(0);
    sr_.fill(0);
    itlb_ = Tlb{};
    dtlb_ = Tlb{};
    invalidateCode();
    dcache_.invalidate();
    ++idleChanges_;
    reserved_ = externalInterrupt_ = decrementerRequest_ = sleeping_ = false;
    forgetTranslations();
    t_ = Timing{};
    pipeKnown_ = timingStale_ = inBlock_ = false;
    timeBaseOffset_ = 0;
    decrementerOffset_ = 0xFFFFFFFFu;
    findDecrementerRequest();
    pc_ = kResetFetch;
    state_ = State::Running;
    stopReason_.clear();
}

template <class Model>
void Ppc60x<Model>::softReset() {
    if (state_ != State::Running) return;
    sleeping_ = false;
    try {
        raise(Ppc60xVector::SystemReset, pc_, 0);
    } catch (const Abort&) {
        // raise leaves pc at the vector
    }
}

// --- the time base and decrementer (603UM 2.1.1) ---

template <class Model>
void Ppc60x<Model>::setClocksPerTimeBase(uint32_t clocks) {
    const uint64_t tb = timeBase();
    const uint32_t dec = decrementer();
    clocksPerTick_ = std::max(1u, clocks);
    nodesStale_ = true;
    setTimeBase(tb);
    decrementerOffset_ = dec + uint32_t(t_.clock / clocksPerTick_);
    findDecrementerRequest();
}

template <class Model>
void Ppc60x<Model>::setDecrementer(uint32_t v) {
    // software taking bit 0 from 0 to 1 requests too (PEM 2.3.14.1)
    if (!(decrementer() >> 31) && (v >> 31)) decrementerRequest_ = true;
    decrementerOffset_ = v + uint32_t(t_.clock / clocksPerTick_);
    findDecrementerRequest();
}

// the clock at which the count passes from 0 to -1
template <class Model>
void Ppc60x<Model>::findDecrementerRequest() {
    decrementerClock_ = (t_.clock / clocksPerTick_ + uint64_t(decrementer()) + 1) * clocksPerTick_;
}

template <class Model>
uint64_t Ppc60x<Model>::decrementerAt() const { return decrementerRequest_ ? t_.clock : decrementerClock_; }

// --- running ---

template <class Model>
uint64_t Ppc60x<Model>::run(uint64_t count, uint64_t untilCycles) {
    stepsBefore_ += stepsThisRun_;
    stepsThisRun_ = 0;
    if (codeOn_) lookAtCode();
    if (idleOn_) idleRunBegins();
    while (stepsThisRun_ < count && state_ == State::Running) {
        if (estimated_ && direct_ != mayBeDirect()) direct_ ? leaveDirect() : enterDirect();
        if (sleeping_) {
            // the clocks go on; only an interrupt ends it (603UM 9.2.1)
            const uint64_t wake = std::min(std::max(untilCycles, t_.clock + 1), std::max(decrementerAt(), t_.clock));
            stepClock_ = t_.clock;
            if (wake > t_.clock) settle(wake);
            if (t_.clock >= decrementerClock_) {
                decrementerRequest_ = true;
                findDecrementerRequest();
            }
            if (!externalInterrupt_ && !decrementerRequest_) {
                stepClock_ = t_.clock;
                break;
            }
            sleeping_ = false;
            if constexpr (k604) setMsr(msr_ & ~msr60x::kPOW);  // cleared as nap ends (604UM 4.5.16)
        }
        boardTouched_ = false;
        if (blocksOn_ && !hooked() && !monitored_ && !monitorRequest_ && !(iabr_ & kIabrEnable)) {
            const Ran ran = direct_ ? runEstimated(count, untilCycles) : runBlock(count, untilCycles);
            if (ran == Ran::Ended) break;
            if (ran == Ran::Words) continue;
        }
        quickExit_ = 0;
        step();
        ++stepsThisRun_;
        if (boardTouched_ || t_.clock >= untilCycles) break;
        if (idleOn_ && !direct_ && --idle_.countdown == 0) idleLook(count, untilCycles);
    }
    return stepsThisRun_;
}

template <class Model>
void Ppc60x<Model>::step() {
    if (state_ != State::Running) return;
    if (kSearches && monitored_) countedStep();
    else stepOnce();
    if (k750 && l2Wait_) waitForL2();
}

template <class Model>
void Ppc60x<Model>::stepOnce() {
    stepClock_ = t_.clock;
    if (t_.clock >= decrementerClock_) {
        decrementerRequest_ = true;
        findDecrementerRequest();
    }
    try {
        // the external interrupt above the decrementer, both held off by msr[ee] (603UM table 4-3)
        if ((msr_ & msr60x::kEE) && (externalInterrupt_ || decrementerRequest_ || monitorRequest_)) {
            if (externalInterrupt_) return enter(Ppc60xVector::External, pc_, 0);
            if (monitorRequest_) {
                monitorRequest_ = false;
                return enter(Ppc60xVector::PerformanceMonitor, pc_, 0);
            }
            decrementerRequest_ = false;  // taking it cancels the request
            return enter(Ppc60xVector::Decrementer, pc_, 0);
        }
        ++instructions_;
        if ((iabr_ & kIabrEnable) && (iabr_ & ~3u) == pc_ &&
            // the 604 also compares msr[ir] (604UM table 2-2)
            (!kSearches || (iabr_ & 1u) == ((msr_ & msr60x::kIR) ? 1u : 0u)))
            raise(Ppc60xVector::InstructionBreakpoint, pc_, 0);
        uint32_t w = 0;
        const Op& op = fetchOp(w);
        if (left_) {  // the fetch missed the tlb
            left_ = false;
            return;
        }
        if (hooked()) trace_(pc_, w);
        word_ = w;
        nextPc_ = pc_ + 4;
        if (faster_ || direct_) settle(t_.clock + 1);
        else if (op.unit != Unit::Branch) timeWord(op, w, op.flags & kMultiply ? multiplyClocks(w) : op.latency ? 0u : xer_ & 0x7Fu);
        op.run(*this, w);
        if (left_) {
            left_ = false;
            return;
        }
        const bool branch = op.unit == Unit::Branch;
        const bool taken = branch && nextPc_ != pc_ + 4;
        if (branch && !faster_ && !direct_) timeWord(op, w, branchKey(w, taken));
        if (floatEnabled_) {
            const uint32_t bits = floatEnabled_;
            floatEnabled_ = 0;
            raise(Ppc60xVector::Program, (bits & kNextAddress) ? nextPc_ : pc_, bits);
        }
        pc_ = nextPc_;
        if (msr_ & (msr60x::kSE | msr60x::kBE)) {
            // not after rfi, nor on the 603 after isync (603UM 4.5.11, 604UM 4.5.11)
            const bool excepted = opcode(w) == 19 && (xo10(w) == 50 || (!k604 && xo10(w) == 150));
            if (((msr_ & msr60x::kSE) && !excepted) || ((msr_ & msr60x::kBE) && branch))
                raise(Ppc60xVector::Trace, pc_, k604 ? traceBits(w, taken) : 0u);
        }
    } catch (const Abort&) {
        // an exception has set pc, or the core has stopped
    }
}

template <class Model>
void Ppc60x<Model>::setFaster(bool on) {
    faster_ = on;
    if (direct_) dropEstimates();
    forgetPipes();  // a run's clocks are other ones now
    ++idleChanges_;
    settle(t_.clock);
}

template <class Model>
uint64_t Ppc60x<Model>::replacementHash() const {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](const auto& orders) {
        for (uint8_t o : orders) h = (h ^ o) * 1099511628211ull;
    };
    mix(icache_.oldest);
    mix(dcache_.oldest);
    mix(itlb_.oldest);
    mix(dtlb_.oldest);
    return h;
}

template <class Model>
uint64_t Ppc60x<Model>::stateHash() const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    mix(r_.data(), sizeof r_);
    mix(hidden_.data(), sizeof hidden_);
    mix(f_.data(), sizeof f_);
    const uint32_t words[] = {pc_, cr_, xer_, lr_, ctr_, msr_, fpscr_, srr0_, srr1_, dsisr_, dar_, sdr1_,
                              hid0_, dmiss_, imiss_, rpa_, decrementer(), uint32_t(reserved_), uint32_t(decrementerRequest_)};
    mix(words, sizeof words);
    mix(sprg_.data(), sizeof sprg_);
    mix(ibat_.data(), sizeof ibat_);
    mix(dbat_.data(), sizeof dbat_);
    mix(sr_.data(), sizeof sr_);
    if constexpr (k604) {
        const uint32_t more[] = {iabr_, dabr_, pir_, mmcr0_, performanceCount(0), performanceCount(1), sia_, sda_, ear_};
        mix(more, sizeof more);
    }
    if constexpr (k750) {
        const uint32_t more[] = {iabr_, dabr_, mmcr0_, mmcr1_, performanceCount(0), performanceCount(1), performanceCount(2),
                                 performanceCount(3), sia_, ear_, l2_.control(), ictc_, thrm_[0], thrm_[1], thrm_[2]};
        mix(more, sizeof more);
        const uint64_t beyond = l2_.state();
        mix(&beyond, sizeof beyond);
    }
    const uint64_t counts[] = {instructions_, t_.clock, timeBase()};
    mix(counts, sizeof counts);
    return h;
}

// --- the machine state ---

template <class Model>
void Ppc60x<Model>::setMsr(uint32_t v) {
    // r0-r3 change places with their other copy (603UM table 2-1)
    if (!kSearches && ((v ^ msr_) & msr60x::kTGPR))
        for (unsigned i = 0; i < 4; ++i) std::swap(r_[i], hidden_[i]);
    const uint32_t changed = v ^ msr_;
    msr_ = v;
    // a kept translation holds only for the state it was made in
    if (changed & (msr60x::kIR | msr60x::kDR | msr60x::kPR | msr60x::kLE)) translateAnew();
}

template <class Model>
void Ppc60x<Model>::forgetTranslations() {
    translationsBase_ += 16;  // the mode has the low four bits
    if (translationsBase_ == 0) {  // round again: the old numbers may still be about
        translationsBase_ = 16;
        pages_.fill(Page{});
        fetchPages_.fill(Page{});
        fetched_.fill(Fetched{});
        loadReaches_.fill(Reach{});
        storeReaches_.fill(Reach{});
    }
    translateAnew();
}

// msr[pow], on the 603 with a mode in hid0 (603UM 9.2.1); the 604 has only nap (604UM 4.5.16)
template <class Model>
void Ppc60x<Model>::enterPowerMode() {
    if ((msr_ & msr60x::kPOW) && (k604 || hid0_ & (kHid0Doze | kHid0Nap | kHid0Sleep))) {
        sleeping_ = true;
        touchBoard();
    }
}

// --- exceptions (603UM 4.2.2, table 4-7) ---

template <class Model>
void Ppc60x<Model>::enter(Ppc60xVector v, uint32_t srr0, uint32_t srr1Bits) {
    if (inBlock_) leaveBlock();
    srr0_ = srr0;
    raised_ = true;
    srr1_ = srr1Bits | (msr_ & msr60x::kSaved);
    uint32_t m = msr_ & msr60x::kKeptByException;
    if (v == Ppc60xVector::MachineCheck) m &= ~msr60x::kME;
    if (m & msr60x::kILE) m |= msr60x::kLE;
    if (v == Ppc60xVector::InstructionTlbMiss || v == Ppc60xVector::DataLoadTlbMiss ||
        v == Ppc60xVector::DataStoreTlbMiss)
        m |= msr60x::kTGPR;
    setMsr(m);
    pc_ = ((m & msr60x::kIP) ? 0xFFF00000u : 0u) | uint32_t(v);
    fetchLine_ = nullptr;
    // the handler is fetched once everything before it has retired
    settle(t_.clock + 1);
    if (exceptionTrace_) exceptionTrace_(uint32_t(v), srr0, dar_);
}

template <class Model>
void Ppc60x<Model>::notBuilt(const std::string& what) {
    if (inBlock_) leaveBlock();
    state_ = State::NotBuilt;
    char where[64];
    std::snprintf(where, sizeof where, " at $%08X (word $%08X)", pc_, word_);
    stopReason_ = what + where;
    throw Abort{};
}

// TEA: a machine check, or with ME clear a checkstop (603UM 4.5.2)
template <class Model>
void Ppc60x<Model>::transferError() {
    if (msr_ & msr60x::kME) raise(Ppc60xVector::MachineCheck, pc_, kSrr1Tea);
    state_ = State::Checkstop;
    char where[64];
    std::snprintf(where, sizeof where, "TEA with MSR[ME] clear at $%08X", pc_);
    stopReason_ = where;
    throw Abort{};
}

// dsisr from the instruction's fields (603UM table 4-13)
template <class Model>
void Ppc60x<Model>::alignment(uint32_t ea) {
    const uint32_t w = word_;
    uint32_t d = ((w >> 21) & 31u) << 5 | ((w >> 16) & 31u);
    if (opcode(w) == 31) d |= ((w >> 1) & 3u) << 15 | ((w >> 6) & 1u) << 14 | ((w >> 7) & 15u) << 10;
    else d |= ((w >> 26) & 1u) << 14 | ((w >> 27) & 15u) << 10;
    dsisr_ = d;
    dar_ = ea;
    raise(Ppc60xVector::Alignment, pc_, 0);
}

template <class Model>
void Ppc60x<Model>::noteDataStorage(uint32_t ea, uint32_t bits, bool write) {
    dsisr_ = bits | (write ? 1u << 25 : 0u);
    dar_ = ea;
}

template <class Model>
void Ppc60x<Model>::dataStorage(uint32_t ea, uint32_t bits, bool write) {
    noteDataStorage(ea, bits, write);
    raise(Ppc60xVector::DataStorage, pc_, 0);
}

// --- special-purpose registers (603UM figure 2-1) ---

template <class Model>
uint32_t Ppc60x<Model>::spr(unsigned n) const {
    if (n >= kSprSprg0 && n < kSprSprg0 + 4) return sprg_[n - kSprSprg0];
    if (n >= kSprIbat0u && n < kSprIbat0u + 8) return ibat_[n - kSprIbat0u];
    if (n >= kSprDbat0u && n < kSprDbat0u + 8) return dbat_[n - kSprDbat0u];
    switch (n) {
    case kSprXer: return xer_;
    case kSprLr: return lr_;
    case kSprCtr: return ctr_;
    case kSprDsisr: return dsisr_;
    case kSprDar: return dar_;
    case kSprDec: return decrementer();
    case kSprSdr1: return sdr1_;
    case kSprSrr0: return srr0_;
    case kSprSrr1: return srr1_;
    case kSprEar: return ear_;
    case kSprTbl: return uint32_t(timeBase());
    case kSprTbu: return uint32_t(timeBase() >> 32);
    case kSprPvr: return version_;
    case kSprDmiss: return dmiss_;
    case kSprDcmp: return dcmp_;
    case kSprHash1: return hash1_;
    case kSprHash2: return hash2_;
    case kSprImiss: return imiss_;
    case kSprIcmp: return icmp_;
    case kSprRpa: return rpa_;
    case kSprHid0: return hid0_;
    case kSprHid1: return hid1_;
    case kSprIabr: return iabr_;
    default: break;
    }
    if constexpr (k750) return sprOf750(n);
    if constexpr (k604) {
        switch (n) {
        case kSprMmcr0: return mmcr0_;
        case kSprMmcr1: return mmcr1_;
        case kSprPmc1: case kSprPmc2: case kSprPmc3: case kSprPmc4: return performanceCount(unsigned(counterOf(n)));
        case kSprSia: return sia_;
        case kSprSda: return sda_;
        case kSprDabr: return dabr_;
        case kSprPir: return pir_;
        default: break;
        }
    }
    return 0;
}

// the registers mfspr reaches; the time base is mftb's (603UM figure 2-1, 604UM figure 2-1)
template <class Model>
bool Ppc60x<Model>::readable(unsigned n) {
    if ((n >= 272 && n < 276) || (n >= 528 && n < 544)) return true;
    if constexpr (k750) {
        if ((n >= kSprUmmcr0 && n <= kSprUsda) || (n >= kSprMmcr0 && n <= kSprSda) || n == kSprDabr || n == kSprL2cr ||
            (n >= kSprIctc && n <= kSprThrm3) || n == kSprHid1)
            return true;
        if (n >= 976 && n <= 982) return false;
    }
    if (k604 ? (n >= 952 && n <= 955) || n == 959 || n == 1013 || n == 1023 : n >= 976 && n <= 982) return true;
    if ((k603e || k604e) && n == kSprHid1) return true;
    if (k604e && n >= kSprMmcr1 && n <= kSprPmc4) return true;
    switch (n) {
    case 1: case 8: case 9: case 18: case 19: case 22: case 25: case 26: case 27: case 282: case 287:
    case 1008: case 1010: return true;
    default: return false;
    }
}

template <class Model>
bool Ppc60x<Model>::writable(unsigned n) {
    if (n == kSprTbl || n == kSprTbu) return true;
    // the miss addresses and hashes are read-only (603UM 5.5.2.1.1, 5.5.2.1.3); so is the version
    if (n == kSprDmiss || n == kSprImiss || n == kSprHash1 || n == kSprHash2 || n == kSprPvr || n == kSprHid1) return false;
    if (k750 && n >= kSprUmmcr0 && n <= kSprUsda) return false;
    return readable(n);
}

template <class Model>
void Ppc60x<Model>::moveFromSpr(uint32_t w) {
    const unsigned n = sprField(w);
    if (sprSupervisor(n)) supervisor();
    if (!readable(n)) illegal();
    if (n == kSprDec || (kSearches && counterOf(n) >= 0) || (k750 && n >= kSprL2cr)) ++idleChanges_;
    r_[rD(w)] = spr(n);
}

template <class Model>
void Ppc60x<Model>::moveToSpr(uint32_t w) {
    const unsigned n = sprField(w);
    if (sprSupervisor(n)) supervisor();
    if (!writable(n)) {
        if (readable(n)) return;
        illegal();
    }
    setSpr(n, r_[rD(w)]);
}

template <class Model>
void Ppc60x<Model>::setSpr(unsigned n, uint32_t v) {
    if (n == kSprDec || n == kSprTbl || n == kSprTbu || n == kSprHid0) ++idleChanges_;
    if (n >= kSprSprg0 && n < kSprSprg0 + 4) {
        sprg_[n - kSprSprg0] = v;
        return;
    }
    if (n >= kSprIbat0u && n < kSprIbat0u + 8) {
        ibat_[n - kSprIbat0u] = v;
        forgetTranslations();
        return;
    }
    if (n >= kSprDbat0u && n < kSprDbat0u + 8) {
        dbat_[n - kSprDbat0u] = v;
        forgetTranslations();
        return;
    }
    switch (n) {
    case kSprXer: xer_ = v & Model::kXerImplemented; return;
    case kSprLr: lr_ = v; return;
    case kSprCtr: ctr_ = v; return;
    case kSprDsisr: dsisr_ = v; return;
    case kSprDar: dar_ = v; return;
    case kSprDec: setDecrementer(v); return;
    case kSprSdr1: sdr1_ = v; return;
    case kSprSrr0: srr0_ = v; return;
    case kSprSrr1: srr1_ = v; return;
    case kSprEar: ear_ = v; return;
    case kSprTbl: setTimeBase((timeBase() & ~0xFFFFFFFFull) | v); return;
    case kSprTbu: setTimeBase((timeBase() & 0xFFFFFFFFull) | uint64_t(v) << 32); return;
    case kSprDcmp: dcmp_ = v; return;
    case kSprIcmp: icmp_ = v; return;
    case kSprRpa: rpa_ = v; return;
    case kSprIabr: iabr_ = v; return;
    case kSprHid0: setHid0(v); return;
    default: break;
    }
    if constexpr (k750) {
        switch (n) {
        case kSprL2cr:
            ++idleChanges_;
            // the tags are cleared one by one, some 32K clocks of it (750UM 9.1.5)
            if (v & BacksideCache::kInvalidate) l2BusyUntil_ = t_.clock + 32768;
            l2_.setControl(v);
            quickStop_ = true;
            return;
        case kSprIctc: ictc_ = v & 0x1FFu; return;
        case kSprThrm1: case kSprThrm1 + 1: thrm_[n - kSprThrm1] = v & 0x3F800007u; return;
        case kSprThrm3: thrm_[2] = v & 0x3FFFu; return;
        case kSprSda: return;  // taken and not kept (750UM 2.1.2.4.9)
        default: break;
        }
    }
    if constexpr (kSearches) {
        switch (n) {
        case kSprMmcr0: case kSprMmcr1: case kSprPmc1: case kSprPmc2: case kSprPmc3: case kSprPmc4:
            setPerformanceMonitor(n, v);
            return;
        case kSprSia: sia_ = v; return;
        case kSprSda: sda_ = v; return;
        case kSprDabr: dabr_ = v; watchAccesses(); return;
        case kSprPir: pir_ = v & 15u; return;
        default: return;
        }
    }
}

template <class Model>
void Ppc60x<Model>::setHid0(uint32_t v) {
    forgetTranslations();  // what a kept access may skip depends on the caches' bits too
    if ((v ^ hid0_) & (kHid0History | kHid0Btic | kHid0NoTargets)) nodesStale_ = true;  // their code has these in it
    if constexpr (k750) {
        // as the 604's; the target cache is empty while it is off (750UM table 2-4)
        if ((v & kHid0Icfi) && (v & kIce)) invalidateCode();
        if ((v & kHid0Dcfi) && (v & kDce)) dcache_.invalidate();
        v &= ~(kHid0Icfi | kHid0Dcfi);
        if ((v ^ hid0_) & ~v & kHid0Btic) {
            const auto history = predictor_.history;
            predictor_ = {};
            predictor_.history = history;
            ++contents_;
        }
    } else if constexpr (k604) {
        // each bit clears itself, and only an enabled cache is invalidated (604UM table 2-3)
        if ((v & kHid0Icfi) && (v & kIce)) invalidateCode();
        if ((v & kHid0Dcfi) && (v & kDce)) dcache_.invalidate();
        v &= ~(kHid0Icfi | kHid0Dcfi);
        // serial execution times every word otherwise
        if ((v ^ hid0_) & kHid0Parallel) {
            findPipe();
            forgetPipes();
        }
        // off, the target address cache is empty (604eUM table 2-3)
        if (k604e && (v & kHid0NoTargets)) {
            const auto history = predictor_.history;
            predictor_ = {};
            predictor_.history = history;
            ++contents_;
        }
    } else {
        // flash invalidation as each bit is set (603UM 3.1.3.1, 3.2.3.1)
        if (v & ~hid0_ & kHid0Icfi) invalidateCode();
        if (v & ~hid0_ & kHid0Dcfi) dcache_.invalidate();
    }
    hid0_ = v;
}

// --- the 604's performance monitor (604UM 2.1.2.4, ch. 9) ---

template <class Model>
int Ppc60x<Model>::counterOf(unsigned spr) {
    switch (spr) {
    case kSprPmc1: return 0;
    case kSprPmc2: return 1;
    case kSprPmc3: return kCounters > 2 ? 2 : -1;
    case kSprPmc4: return kCounters > 2 ? 3 : -1;
    default: return -1;
    }
}

template <class Model>
uint32_t Ppc60x<Model>::eventOf(unsigned counter) const {
    switch (counter) {
    case 0: return (mmcr0_ >> 6) & kEventMask;
    case 1: return mmcr0_ & kEventMask;
    case 2: return mmcr1_ >> 27;           // bits 0-4 (604eUM table 9-7)
    default: return (mmcr1_ >> 22) & 31u;  // bits 5-9
    }
}

// clocks and instructions alone follow the clock; anything else is counted a word at a time
template <class Model>
uint32_t Ppc60x<Model>::performanceCount(unsigned n) const {
    if ((mmcr0_ & kMmcrFreeze) || monitored_) return pmc_[n];
    const uint32_t event = eventOf(n);
    if (event == kEventCycles) return pmc_[n] + uint32_t(t_.clock - pmcFrom_[n]);
    if (event == kEventInstructions) return pmc_[n] + uint32_t(instructions_ - pmcFrom_[n]);
    return pmc_[n];
}

template <class Model>
void Ppc60x<Model>::watchAccesses() { accessesWatched_ = monitored_ || (dabr_ & kDabrAny) != 0; }

template <class Model>
void Ppc60x<Model>::countedStep() {
    const Notes was = notes_;
    const uint32_t pc = pc_, msr = msr_;
    const uint64_t begun = instructions_, time = timeBase();
    word_ = 0;
    raised_ = false;
    stepOnce();
    if (instructions_ == begun || !word_ || !monitored_) return;
    // an exception that points past the word came after it: sc, a trace
    countEvents(opFor(word_), word_, pc, msr, time, was, !raised_ || srr0_ != pc);
}

template <class Model>
void Ppc60x<Model>::setPerformanceMonitor(unsigned n, uint32_t v) {
    ++idleChanges_;
    for (unsigned i = 0; i < kCounters; ++i) pmc_[i] = performanceCount(i);
    if (n == kSprMmcr0) {
        mmcr0_ = v;
        monitorSignalled_ = false;
    } else if (n == kSprMmcr1) {
        mmcr1_ = v & 0xFFC00000u;
    } else if (const int i = counterOf(n); i >= 0) {
        pmc_[unsigned(i)] = v;
    }
    monitored_ = (mmcr0_ & kMmcrConditions) != 0;
    for (unsigned i = 0; i < kCounters; ++i) {
        const uint32_t event = eventOf(i);
        if (event > kEventInstructions) monitored_ = true;
        pmcFrom_[i] = event == kEventCycles ? t_.clock : instructions_;
    }
    if (mmcr0_ & kMmcrFreeze) monitored_ = false;
    watchAccesses();
}

// one instruction's events, by the numbers of 604UM tables 2-5 and 2-6
template <class Model>
void Ppc60x<Model>::countEvents(const Op& op, uint32_t w, uint32_t pc, uint32_t msr, uint64_t timeBaseWas,
                                const Notes& was, bool completed) {
    const unsigned major = opcode(w), xo = major == 31 || major == 19 ? xo10(w) : 0;
    const bool load = op.unit == Unit::Load, x31 = major == 31, moveTo = x31 && xo == 467;
    // the time base bit chosen, 63, 55, 51 or 47 (604UM table 2-4)
    static constexpr unsigned kTimeBaseBits[] = {0, 8, 12, 16};
    const unsigned bit = kTimeBaseBits[(mmcr0_ >> 23) & 3u];
    auto rises = [&](uint64_t tb) { return (tb + (uint64_t(1) << bit)) >> (bit + 1); };
    const uint64_t now = timeBase();
    const uint32_t edges = now > timeBaseWas ? uint32_t(rises(now) - rises(timeBaseWas)) : 0;
    const uint32_t clocks = uint32_t(t_.clock - stepClock_);
    const uint32_t missed = notes_.missed - was.missed, missClocks = notes_.missClocks - was.missClocks;
    const bool single = op.unit == Unit::Integer, second = single && unitUsed_ == 1;
    const bool several = op.unit == Unit::System;  // the multiple-cycle integer unit
    const bool branches = op.unit == Unit::Branch || op.unit == Unit::Condition;
    bool stores = (major >= 36 && major < 40) || major == 44 || major == 45 || major == 47 || (major >= 52 && major < 56);
    if (x31) {
        switch (xo) {
        case 150: case 151: case 183: case 215: case 247: case 407: case 438: case 439: case 661: case 662: case 663:
        case 695: case 725: case 727: case 759: case 918: case 983: stores = true; break;
        default: break;
        }
    }
    const bool late = missed && missClocks > ((mmcr0_ >> 16) & 63u) * (k604e || k750 ? 4u : 1u);  // (604eUM table 9-6)
    auto amount = [&](unsigned counter, uint32_t event) -> uint32_t {
        if constexpr (k750) return amountOf750(counter, event, op, w, was, completed, clocks, edges, late);
        switch (event) {
        case kEventCycles: return clocks;
        case kEventInstructions: return completed;
        case 3: return edges;
        case 4: return 1;
        default: break;
        }
        // the 604e's third and fourth: what the model can tell (604eUM tables 9-4, 9-5)
        if (counter == 2) {
            switch (event) {
            case 11: return completed && major == 17;
            case 13: return branches && lateBy_ == 2;
            case 17: return notes_.itlbMisses - was.itlbMisses;
            case 18: return notes_.dtlbMisses - was.dtlbMisses;
            case 30: return completed && op.unit == Unit::Condition;
            default: return 0;
            }
        }
        if (counter == 3) {
            switch (event) {
            case 9: return load && stores;
            case 11: return notes_.targetHits - was.targetHits;
            case 13: return branches && lateBy_ == 1;
            default: return 0;
            }
        }
        if (counter == 0) {
            switch (event) {
            case 5: return notes_.fetchMisses - was.fetchMisses;
            case 6: return notes_.dtlbMisses - was.dtlbMisses;
            case 7: return notes_.mispredicted - was.mispredicted;
            case 8: return x31 && xo == 20;
            // 9 and 10 need another processor's cache to answer (604UM 9.1.2.2.2)
            case 11: return moveTo;
            case 12: return completed && x31 && xo == 598;
            case 13: return completed && x31 && xo == 854;
            case 14: return completed && (single || several);
            case 15: return completed && op.unit == Unit::Float;
            case 16: return completed && load;
            case 17: return completed && second;
            case 18: return completed && op.unit == Unit::Float;
            case 19: return load;
            case 20: return second;
            case 21: return op.unit == Unit::Float;
            case 22: return notes_.snoops - was.snoops;
            case 23: return late && load && !stores;
            case 24: return late && load && stores;
            default: return 0;
            }
        }
        switch (event) {
        case 5: return load && !stores ? missClocks : 0;
        case 6: return notes_.dataMisses - was.dataMisses;
        case 7: return notes_.itlbMisses - was.itlbMisses;
        case 8: return completed && op.unit == Unit::Branch;
        case 9: return notes_.stored - was.stored;
        case 10: return x31 && xo == 339;
        case 11: return completed && x31 && xo == 982;
        case 12:  // what empties the pipeline (604UM table 9-3)
            return major == 17 || (major == 19 && xo == 150) || (moveTo && sprField(w) == kSprXer) ||
                   (op.unit == Unit::Float && !completed) ||
                   (op.unit == Unit::Branch && (msr & msr60x::kBE)) || (x31 && xo == 533 && !(xer_ & 0x7Fu));
        case 13: return completed && branches;
        case 14: return completed && single && !second;
        case 15: return completed && several;
        case 16: return branches;
        case 17: return single && !second;
        case 18: return completed && load && !stores;
        case 19: return several;
        case 20: return notes_.snoopHits - was.snoopHits;
        default: return 0;
        }
    };
    const uint32_t first = (mmcr0_ >> 6) & kEventMask;
    const bool user = (msr & msr60x::kPR) != 0, marked = (msr & msr60x::kPM) != 0;
    const bool counts = !(mmcr0_ & (user ? 1u << 29 : 1u << 30)) && !(mmcr0_ & (marked ? 1u << 28 : 1u << 27));
    const bool waits = (mmcr0_ & kMmcrSecondWaits) != 0, stopped = monitorSignalled_ && (mmcr0_ & kMmcrDiscount);
    if (counts) {
        const bool go = !waits || monitorSignalled_ || (pmc_[0] >> 31);
        if (!stopped) pmc_[0] += amount(0, first);
        for (unsigned i = 1; i < kCounters; ++i)
            if (go && (!stopped || waits)) pmc_[i] += amount(i, eventOf(i));
    }
    if (!(mmcr0_ & kMmcrEnable)) return;
    // the samples follow until an interrupt is signalled (604UM 9.1); a threshold event's are its own
    if ((k750 ? first != 10 : first != 23 && first != 24) || amount(0, first)) sia_ = pc, sda_ = operand_;
    if (((mmcr0_ & kMmcrOnTimeBase) && edges) || ((mmcr0_ & kMmcrFirstSignals) && (pmc_[0] >> 31)) ||
        ((mmcr0_ & kMmcrSecondSignals) && std::any_of(pmc_.begin() + 1, pmc_.end(), [](uint32_t v) { return v >> 31; }))) {
        mmcr0_ &= ~kMmcrEnable;
        monitorSignalled_ = monitorRequest_ = true;
    }
}

// --- the 750's own registers and events (750UM 2.1.2.4 to 2.1.5) ---

template <class Model>
uint32_t Ppc60x<Model>::sprOf750([[maybe_unused]] unsigned n) const {
    if constexpr (k750) {
        // a user's copies are 16 below
        if (n >= kSprUmmcr0 && n <= kSprUsda) n += 16;
        switch (n) {
        case kSprMmcr0: return mmcr0_;
        case kSprMmcr1: return mmcr1_;
        case kSprPmc1: case kSprPmc2: case kSprPmc3: case kSprPmc4: return performanceCount(unsigned(counterOf(n)));
        case kSprSia: return sia_;
        case kSprDabr: return dabr_;
        case kSprL2cr: return l2_.control() | (t_.clock < l2BusyUntil_ ? BacksideCache::kInvalidating : 0u);
        case kSprIctc: return ictc_;
        case kSprThrm3: return thrm_[2];
        case kSprThrm1: case kSprThrm1 + 1: {
            // a comparison is ready once enabled: above the threshold, or below it (750UM 10.3)
            constexpr uint32_t kCelsius = 40, kAbove = 1u << 31, kReady = 1u << 30, kValid = 1u;
            const uint32_t v = thrm_[n - kSprThrm1];
            if (!(v & kValid) || !(thrm_[2] & 1u)) return v;
            return v | kReady | (kCelsius > (v >> 23 & 127u) ? kAbove : 0u);
        }
        default: return 0;
        }
    }
    return 0;
}

// 750UM tables 2-10 to 2-13; an event the model has no part for counts nothing
template <class Model>
uint32_t Ppc60x<Model>::amountOf750(unsigned counter, uint32_t event, const Op& op, uint32_t w, const Notes& was, bool completed,
                                    uint32_t clocks, uint32_t edges, bool late) const {
    const unsigned xo = opcode(w) == 31 ? xo10(w) : 0;
    const bool load = op.unit == Unit::Load, stores = load && (op.flags & kAlone), branch = op.unit == Unit::Branch;
    switch (event) {
    case 1: return clocks;
    case 2: return completed && !branch;
    case 3: return edges;
    case 4: return !branch;
    default: break;
    }
    switch (counter) {
    case 0:
        switch (event) {
        case 5: return completed && xo == 854;
        case 7: return notes_.l2Hits - was.l2Hits;
        case 10: return late && !stores;
        default: return 0;
        }
    case 1:
        switch (event) {
        case 5: case 15: return notes_.fetchMisses - was.fetchMisses;
        case 6: return notes_.itlbMisses - was.itlbMisses;
        case 7: return notes_.l2FetchMisses - was.l2FetchMisses;
        case 10: return completed && xo == 20;
        case 11: return completed && load;
        case 12: return notes_.snoops - was.snoops;
        case 13: return notes_.castOuts - was.castOuts;
        case 14: return completed && op.unit == Unit::System;
        default: return 0;
        }
    case 2:
        switch (event) {
        case 5: return notes_.dataMisses - was.dataMisses;
        case 6: return notes_.dtlbMisses - was.dtlbMisses;
        case 7: return notes_.l2DataMisses - was.l2DataMisses;
        case 10: return completed && xo == 150;
        case 11: return completed && op.unit == Unit::Float;
        default: return 0;
        }
    default:
        switch (event) {
        case 5: return notes_.l2Castouts - was.l2Castouts;
        case 8: return notes_.mispredicted - was.mispredicted;
        case 10: return notes_.stored - was.stored;
        case 11: return completed && xo == 598;
        case 13: return completed && op.unit == Unit::Integer;
        default: return 0;
        }
    }
}

// the word waited for the sram: the pipeline stands still that long
template <class Model>
void Ppc60x<Model>::waitForL2() {
    const uint32_t clocks = l2Wait_;
    l2Wait_ = 0;
    stall(clocks);
}

// srr1 after a traced instruction (604UM table 4-10)
template <class Model>
uint32_t Ppc60x<Model>::traceBits(uint32_t w, bool taken) const {
    uint32_t bits = 1u << 30;
    const unsigned major = opcode(w), xo = xo10(w);
    if (major == 31) {
        switch (xo) {
        case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375: case 535: case 567:
        case 599: case 631: case 534: case 790: case 20: case 597: case 533: case 310: bits |= 1u << 28; break;
        case 151: case 183: case 215: case 247: case 407: case 439: case 663: case 695: case 727: case 759:
        case 662: case 918: case 983: case 150: case 725: case 661: case 438: bits |= 1u << 27; break;
        case 210: case 242: bits |= 1u << 20; break;
        case 467: {
            const unsigned n = sprField(w);
            if (n == kSprSdr1 || n == kSprEar || n == kSprHid0 || n == kSprPir || (n >= kSprIbat0u && n < kSprDbat0u + 8))
                bits |= 1u << 20;
            break;
        }
        default: break;
        }
        if (xo == 533 || xo == 661) bits |= 1u << 21;
    } else if (major >= 32 && major <= 55) {
        const bool stores = (major >= 36 && major <= 39) || major == 44 || major == 45 || major == 47 || major >= 52;
        bits |= stores ? 1u << 27 : 1u << 28;
    }
    return taken ? bits | 1u << 19 : bits;
}

// --- timing ---

template <class Model>
void Ppc60x<Model>::settleTiming(uint64_t at) {
    t_.clock = std::max(t_.clock, at);
    const uint64_t c = t_.clock;
    if constexpr (k604) t_.used = 0;
    if (!k750 || t_.fetched < c) {
        t_.fetched = std::max(t_.fetched, c);
        t_.inFetch = 0;
    }
    if (t_.dispatched < c) {
        t_.dispatched = c;
        t_.inDispatch = 0;
    }
    if (t_.retired < c) {
        t_.retired = c;
        t_.inRetire = 0;
    }
}

// the pipeline stands still for the clocks an access waited on the bus
template <class Model>
void Ppc60x<Model>::stall(uint64_t clocks) {
    if (clocks) settle(t_.clock + clocks);
}

}  // namespace happymac
