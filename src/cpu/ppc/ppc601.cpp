// ppc601.cpp - the powerpc 601: reset, exceptions, memory access, registers
// references: PowerPC 601 RISC Microprocessor User's Manual (MPC601UM/AD), ch. 2, 5 and 10

#include "happymac/cpu/ppc/ppc601.hpp"

#include <algorithm>
#include <cstdio>

#include "ppc601_internal.hpp"

namespace happymac {

using namespace ppc;

namespace {
// rtcl keeps bits 2-24 (601UM 2.2.5.3.1)
constexpr uint32_t kRtclImplemented = 0x3FFFFF80u;
// the dec's seven low bits are not implemented (601UM 2.3.3.5.1)
constexpr uint32_t kDecImplemented = 0xFFFFFF80u;
// each rtc edge is 128 ns, rtcl bit 24 and the dec's lowest bit (601UM 2.2.5.3.1)
constexpr uint32_t kRtcEdgeNanoseconds = 128;
// rtcl's period: one second (601UM 2.2.5.3.1)
constexpr uint32_t kNanosecondsPerSecond = 1'000'000'000u;
}  // namespace

Ppc601::Ppc601() { hardReset(); }

// --- reset ---

void Ppc601::hardReset() {
    // every register as 601UM table 2-36
    r_.fill(0);
    f_.fill(0);
    fpscr_ = 0;
    cr_ = xer_ = lr_ = ctr_ = mq_ = 0;
    msr_ = msr601::kHardReset;
    srr0_ = srr1_ = dsisr_ = dar_ = sdr1_ = ear_ = 0;
    rtcu_ = rtcl_ = dec_ = 0;
    decrementerRequest_ = false;
    sprg_.fill(0);
    bat_.fill(0);
    hid0_ = kHid0Reset;
    hid1_ = hid2_ = hid5_ = hid15_ = 0;
    sr_.fill(0);
    forgetTranslations();
    purgeQueue();
    noteEveryPageWritten();  // the emulator's own: no block outlives a reset
    utlb_.fill(TlbEntry{});  // the tlbs all 0s (601UM table 2-36)
    purgeItlb();
    utlbReplace_.fill(0);
    reserved_ = false;
    reservationAddress_ = reservationPhysical_ = 0;
    invalidateCache();  // hreset initialises the cache array (601UM table 2-22, emc)
    std::fill(fastPages_.begin(), fastPages_.end(), FastPage{});
    pc_ = kResetFetch;
    state_ = State::Running;
    stopReason_.clear();
    openTiming();
    timing_ = Timing{};
}

// --- running ---

uint64_t Ppc601::run(uint64_t count) {
    if (faster_) fastCheckMap();
    uint64_t ran = 0;
    while (ran < count && state_ == State::Running) {
        step();
        ++ran;
    }
    return ran;
}

uint64_t Ppc601::run(uint64_t count, uint64_t untilCycles) {
    stepsThisRun_ = 0;
    // the map of memory changes only between batches: a batch ends at the board
    if (faster_) fastCheckMap();
    if (idleOn_) idleRunBegins();
    jitCount_ = count;
    jitUntil_ = untilCycles;
    while (stepsThisRun_ < count && state_ == State::Running) {
        if (blocksOn_ && !faster_) {
            boardTouched_ = false;
            const Ran ran = runBlocks(count, untilCycles);
            if (ran == Ran::Ended) break;
            if (ran == Ran::Words) continue;
        } else if (jitOn_) {
            const uint32_t ran = faster_ ? fastRun() : jitRun();
            if (ran == kJitStop) break;
            if (ran == kJitRan) continue;
        }
        boardTouched_ = false;
        step();
        ++stepsThisRun_;
        if (boardTouched_ || timing_.clock >= untilCycles) break;
        if (idleOn_ && --idle_.countdown == 0) idleLook(count, untilCycles);
    }
    return stepsThisRun_;
}

uint64_t Ppc601::stateHash() const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    mix(r_.data(), sizeof r_);
    mix(f_.data(), sizeof f_);
    const uint32_t words[] = {pc_,   cr_,   xer_, lr_,   ctr_,  mq_,   msr_,  fpscr_, srr0_, srr1_,
                              dsisr_, dar_, sdr1_, ear_, rtcu_, rtcl_, dec_, hid0_, uint32_t(reserved_),
                              uint32_t(decrementerRequest_)};
    mix(words, sizeof words);
    mix(sprg_.data(), sizeof sprg_);
    mix(bat_.data(), sizeof bat_);
    mix(sr_.data(), sizeof sr_);
    const uint64_t counts[] = {instructions_, timing_.clock};
    mix(counts, sizeof counts);
    return h;
}

// --- translated blocks: each word's code is this loop's body ---

// a block's word: run it as the loop above would, while the block's path holds
uint32_t Ppc601::jitStep(uint32_t physical, uint32_t word) {
    // the next word is this one, through the page the block was entered by
    if ((pc_ & 0xFFFu) != (physical & 0xFFFu) || !fetchPageValid_ || (pc_ >> 12) != jitPage_ ||
        fetchPagePhysical_ != (physical & ~0xFFFu) || stepsThisRun_ >= jitCount_ || state_ != State::Running)
        return kJitLeave;
    try {
        boardTouched_ = false;
        step();
        ++stepsThisRun_;
        ++jitInstructions_;
        // the word fetched is not the one the block was made from: the block goes
        const bool changed = word_ != word;
        if (changed) {
            jit_.forget(jitStart_);
            ++jitChanged_;
        }
        if (boardTouched_ || timing_.clock >= jitUntil_) return kJitStop;
        if (idleOn_ && --idle_.countdown == 0) {
            idleLook(jitCount_, jitUntil_);
            return kJitLeave;
        }
        return changed ? kJitLeave : 0;
    } catch (...) {
        // nothing may unwind through a block's host code: run() throws it again
        jitFailure_ = std::current_exception();
        return kJitStop;
    }
}

// the block at pc, made once its first word is hot; kJitNone to step instead
uint32_t Ppc601::jitRun() {
    if (hooked() || littleEndian() || !fetchPageValid_ || (pc_ >> 12) != fetchPage_) return kJitNone;
    const uint32_t physical = fetchPagePhysical_ | (pc_ & 0xFFFu);
    Ppc601Jit::Block block = jit_.find(physical);
    if (!block) {
        if (!jit_.hot(physical)) return kJitNone;
        uint32_t words[Ppc601Jit::kMaxWords];
        const unsigned n = jitWords(physical, words);
        if (n == 0 || !(block = jit_.make(physical, words, n))) return kJitNone;
    }
    jitPage_ = pc_ >> 12;
    jitStart_ = physical;
    const uint32_t status = block(this);
    if (jitFailure_) {
        const std::exception_ptr failure = jitFailure_;
        jitFailure_ = nullptr;
        std::rethrow_exception(failure);
    }
    return status == kJitStop ? kJitStop : kJitRan;
}

// a block's words: those the cache holds from physical on, within its page, to a branch
unsigned Ppc601::jitWords(uint32_t physical, uint32_t* words) const {
    unsigned n = 0;
    for (uint32_t at = physical; n < Ppc601Jit::kMaxWords; at += 4) {
        if (n && (at & 0xFFFu) == 0) break;
        const CacheLine* line = findLine(at);
        if (!line || line->state[(at >> 5) & 1u] == Mesi::I) break;
        const uint8_t* p = &line->data[at & 63u];
        const uint32_t w = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        words[n++] = w;
        const uint32_t primary = w >> 26;
        if (primary >= 16 && primary <= 19) break;  // bc, sc, b, the branches to lr and ctr
    }
    return n;
}

// --- the rtc input and asynchronous exceptions ---

// rising edges on the RTC pin: rtcl, rtcu and the dec move together (601UM 2.2.5.3, 2.3.3.5)
void Ppc601::clockRtc(uint32_t edges) {
    if (!edges) return;
    const uint64_t ns = uint64_t(rtcl_ & kRtclImplemented) + uint64_t(edges) * kRtcEdgeNanoseconds;
    rtcu_ += uint32_t(ns / kNanosecondsPerSecond);
    rtcl_ = uint32_t(ns % kNanosecondsPerSecond) & kRtclImplemented;
    const uint64_t steps = uint64_t(edges) * kRtcEdgeNanoseconds;
    const uint32_t before = dec_;
    // bit 0 goes 0 to 1 when a non-negative count passes through zero (601UM 5.4.9)
    if (!(before >> 31) && steps > before) decrementerRequest_ = true;
    dec_ = uint32_t(uint64_t(before) - steps) & kDecImplemented;
}

uint64_t Ppc601::rtcEdgesBeforeDecrementer() const {
    constexpr uint32_t kSign = 0x80000000u;
    // non-negative: the edge that takes it past zero; negative: no sooner than it wraps
    if (!(dec_ & kSign)) return dec_ / kRtcEdgeNanoseconds + 1;
    return std::max<uint64_t>(1, (dec_ - kSign) / kRtcEdgeNanoseconds);
}

void Ppc601::setDecrementer(uint32_t v) {
    // software making bit 0 go 0 to 1 also requests (601UM 5.4.9)
    if (!(dec_ >> 31) && (v >> 31)) decrementerRequest_ = true;
    dec_ = v;
}

void Ppc601::step() {
    if (state_ != State::Running) return;
    stepClock_ = timing_.clock;
    timing_.kind = Timing::Kind::Other;
    // external interrupt above the decrementer, both held off by msr[ee] (601UM table 5-3)
    if (msr_ & msr601::kEE) {
        try {
            if (externalInterrupt_) raise(Ppc601Vector::External, pc_, 0);
            if (decrementerRequest_) {
                decrementerRequest_ = false;  // taking it cancels the request
                raise(Ppc601Vector::Decrementer, pc_, 0);
            }
        } catch (const Abort&) {
            if (faster_) {
                fasterClock();
                return;
            }
            openTiming();
            timing_.slow = false;
            timeException();
            return;
        }
    }
    ++instructions_;
    try {
        const uint32_t w = fetch(pc_);
        if (hooked()) trace_(pc_, w);
        if (idle_.tracing) idleNoteInstruction(w);
        word_ = w;
        nextPc_ = pc_ + 4;
        breakpointChecked_ = false;
        floatEnabled_ = 0;
        if (hid1_ >> kHid1ModeShift & 7u) debugBeforeInstruction();
        const TimingOp& op = *fetchedOp_;
        if (faster_) fasterClock();
        else if (!op.isBranch()) timeWord(op, timingKey(op));
        quietTraps_ = true;
        kRuns[op.run](*this, w);
        quietTraps_ = false;
        if (trapped_) {
            trapped_ = false;
            if (!faster_) timeRaised();
            return;
        }
        if (op.isBranch() && !faster_) timeWord(op, nextPc_ != pc_ + 4);
        // the instruction's results are in; then its floating-point enabled exception
        if (floatEnabled_) {
            const uint32_t srr1 = floatEnabled_;
            floatEnabled_ = 0;
            raise(Ppc601Vector::Program, (srr1 & srr1601::kSubsequentAddress) ? nextPc_ : pc_, srr1);
        }
        const uint32_t from = pc_;
        pc_ = nextPc_;
        if ((msr_ & msr601::kSE) || (hid1_ >> kHid1ModeShift & 7u)) debugAfterInstruction(w, from);
    } catch (const Abort&) {
        // an exception has set pc, or the core has stopped
        quietTraps_ = false;
        if (state_ == State::Running && !faster_) timeRaised();
    }
}

void Ppc601::timeRaised() {
    openTiming();
    timing_.slow = timing_.kind == Timing::Kind::SlowMtspr;
    timeException();
}

// --- exceptions ---

void Ppc601::raise(Ppc601Vector v, uint32_t srr0, uint32_t srr1Bits) {
    enterException(v, srr0, srr1Bits);
    throw Abort{};
}

void Ppc601::enterException(Ppc601Vector v, uint32_t srr0, uint32_t srr1Bits) {
    srr0_ = srr0;
    srr1_ = (srr1Bits & 0xFFFF0000u) | (msr_ & 0x0000FFFFu);
    uint32_t cleared = msr601::kClearedByException;
    if (v == Ppc601Vector::MachineCheck) cleared |= msr601::kME;  // table 5-9
    msr_ &= ~cleared;
    modeChanged();
    purgeQueue();
    reserved_ = false;  // an exception clears the reservation (601UM 3.5.7)
    pc_ = vectorAddress(v);
    if (exceptionTrace_) exceptionTrace_(uint32_t(v), srr0, dar_);
}

void Ppc601::notBuilt(const std::string& what) {
    state_ = State::NotBuilt;
    char where[64];
    std::snprintf(where, sizeof where, " at $%08X (word $%08X)", pc_, word_);
    stopReason_ = what + where;
    throw Abort{};
}

// TEA: a machine check, or with ME clear a checkstop if hid0 enables it (601UM 5.4.2)
void Ppc601::transferError() {
    const bool checkstopEnabled = (hid0_ & kHid0Ce) && (hid0_ & kHid0Em);
    if ((msr_ & msr601::kME) || !checkstopEnabled) raise(Ppc601Vector::MachineCheck, pc_, 0);
    hid0_ |= kHid0DoubleMachineCheck;  // the source bit says which (table 2-22)
    state_ = State::Checkstop;
    char where[64];
    std::snprintf(where, sizeof where, "TEA with MSR[ME] clear at $%08X", pc_);
    stopReason_ = where;
    throw Abort{};
}

// --- debug modes (601UM 2.3.3.13.2, 5.4.12) ---

namespace {
// branches and fp arithmetic may bypass iq0's limited compare (601UM table 5-24)
bool missedByLimitedCompare(uint32_t w) {
    const unsigned op = opcode(w);
    if (op == 16 || op == 18 || op == 59 || op == 63) return true;
    return op == 19 && (xo10(w) == 16 || xo10(w) == 528);  // bclr, bcctr
}
bool isBranch(uint32_t w) {
    const unsigned op = opcode(w);
    return op == 16 || op == 18 || (op == 19 && (xo10(w) == 16 || xo10(w) == 528));
}
constexpr unsigned kRfi = 50;
}  // namespace

// the address compares look at the instruction before it executes
void Ppc601::debugBeforeInstruction() {
    const unsigned mode = hid1_ >> kHid1ModeShift & 7u;
    const bool here = pc_ == (hid2_ & kHid2Address);
    switch (mode) {
    case kRunFullCompare: if (here) debugBreak(pc_); return;
    case kRunLimitedCompare: if (here && !missedByLimitedCompare(word_)) debugBreak(pc_); return;
    case kRunSingleStep: case kRunBranchTarget: return;  // after the instruction
    default: notBuilt("a run mode HID1 calls undefined");
    }
}

// single step and the branch target compare come after it, then msr[se]'s trace
void Ppc601::debugAfterInstruction(uint32_t w, uint32_t from) {
    const unsigned mode = hid1_ >> kHid1ModeShift & 7u;
    if (mode == kRunSingleStep) debugBreak(pc_);
    // a branch that went to hid2's address (taken: not on to the next word)
    if (mode == kRunBranchTarget && isBranch(w) && pc_ != from + 4 && pc_ == (hid2_ & kHid2Address))
        debugBreak(pc_);
    // not after rfi; sc, a trap that traps or any other exception never get here (pem 6.4.11)
    if ((msr_ & msr601::kSE) && !(opcode(w) == 19 && xo10(w) == kRfi))
        raise(Ppc601Vector::RunMode, pc_, 0);
}

// hid1[rm]: stop the clocks, or the run mode exception (601UM table 2-23)
void Ppc601::debugBreak(uint32_t srr0) {
    const unsigned response = hid1_ >> kHid1ResponseShift & 3u;
    if (response == kTrapToRunMode) raise(Ppc601Vector::RunMode, srr0, 0);
    if (response != kHardStop && response != kSoftStop) notBuilt("HID1's reserved break response");
    pc_ = srr0;
    state_ = State::DebugStop;
    char where[64];
    std::snprintf(where, sizeof where, "HID1's %s stop at $%08X", response == kHardStop ? "hard" : "soft", srr0);
    stopReason_ = where;
    throw Abort{};
}

// --- memory ---

// the bus's plain-memory page for a physical address, or nullptr; remembered per page
const uint8_t* Ppc601::memoryPage(uint32_t physical) {
    if (!bus_.generation) return nullptr;
    const uint32_t page = physical >> kPageShift;
    MemoryPage& cached = memoryPages_[page % kMemoryPages];
    if (!cached.valid || page != cached.page || cached.generation != *bus_.generation) {
        cached.bytes = bus_.readPage(physical & ~kPageOffset);
        cached.valid = true;
        cached.page = page;
        cached.generation = *bus_.generation;
    }
    return cached.bytes;
}

// --- the faster processor (experimental): memory in place ---

void Ppc601::fastLoad(FastPage& f, uint32_t page) {
    const uint32_t base = page << kPageShift;
    f.page = page;
    f.bytes = bus_.snoopMemory ? bus_.snoopMemory(base, kPageOffset + 1) : nullptr;
    f.writable = f.bytes != nullptr;
    if (!f.bytes) f.bytes = const_cast<uint8_t*>(memoryPage(base));
}

void Ppc601::fastCheckMap() {
    const uint32_t g = bus_.generation ? *bus_.generation : 0;
    const uint32_t m = bus_.memoryGeneration ? *bus_.memoryGeneration : 0;
    if (g == fastGeneration_ && m == fastMemoryGeneration_) return;
    fastGeneration_ = g;
    fastMemoryGeneration_ = m;
    std::fill(fastPages_.begin(), fastPages_.end(), FastPage{});
    forgetDataPages();  // and every data page with it
    noteEveryPageWritten();  // a block's page may be other memory now
    ++cacheChanges_;  // the fetch sector may be gone
}

// the range check before an access starts (601UM 5.4.6.1)
void Ppc601::checkDataAccess(uint32_t ea, unsigned bytes, bool string) {
    // every kind of access: no crossing 256 MB (601UM 5.4.6.1.1 to 5.4.6.1.4)
    const uint32_t last = ea + (bytes ? bytes - 1 : 0);
    if ((ea >> kSegmentShift) != (last >> kSegmentShift)) alignment(ea);
    // translated, crossing 4 kb: any operand but a word-aligned string (601UM 5.4.6.1.4)
    const bool crossesPage = (ea >> kPageShift) != (last >> kPageShift);
    if ((msr_ & msr601::kDT) && !ioControllerSegment(sr_[ea >> kSegmentShift]) && crossesPage &&
        (!string || (ea & 3)))
        alignment(ea);
    // little-endian: strings, multiples and misaligned operands (601UM 2.4.3.2)
    if (littleEndian() && (string || ea % bytes)) alignment(ea);
    if (inIoControllerSegment(ea)) ioControllerOperation(ea, bytes);
}

// an i/o controller interface access: a reply, or TEA (601UM 9.6.3, 9.6.4)
void Ppc601::ioControllerOperation(uint32_t ea, unsigned bytes) {
    if (!bus_.extendedTransfer) notBuilt("I/O controller interface access with nothing to answer it");
    touchBoard();
    if (!bus_.extendedTransfer(sr_[ea >> kSegmentShift], ea, bytes)) transferError();
    notBuilt("an I/O controller interface reply");
}

// an enabled access touching hid5's double word faults first (601UM table 2-26)
void Ppc601::dataBreakpoint(uint32_t ea, unsigned bytes, bool write) {
    if (!(hid5_ & (write ? kHid5Stores : kHid5Loads)) || breakpointChecked_) return;
    const uint32_t first = ea & kHid5DoubleWord, last = (ea + bytes - 1) & kHid5DoubleWord;
    const uint32_t watched = hid5_ & kHid5DoubleWord;
    if (first == watched || last == watched) dataAccess(ea, dsisr601::kDataBreakpoint, write);
}

void Ppc601::alignment(uint32_t ea) {
    // DSISR from the instruction's fields (601UM table 5-13)
    const uint32_t w = word_;
    auto ibit = [w](unsigned i) { return (w >> (31 - i)) & 1u; };
    uint32_t d = 0;
    auto put = [&d](unsigned bit, uint32_t v) { d |= (v & 1u) << (31 - bit); };
    if (opcode(w) == 31) {
        put(15, ibit(29));
        put(16, ibit(30));
        put(17, ibit(25));
        for (unsigned i = 0; i < 4; ++i) put(18 + i, ibit(21 + i));
    } else {
        put(17, ibit(5));
        for (unsigned i = 0; i < 4; ++i) put(18 + i, ibit(1 + i));
    }
    d |= ((w >> 21) & 31u) << 5;  // bits 22-26: rD/rS
    d |= (w >> 16) & 31u;         // bits 27-31: rA
    dsisr_ = d;
    dar_ = ea;
    raise(Ppc601Vector::Alignment, pc_, 0);
}

uint32_t Ppc601::load(uint32_t ea, unsigned bytes) {
    // aligned, on a page read just before, with no breakpoint: none of the checks can say no
    if (!(ea & (bytes - 1)) && !hid5_) {
        const DataMemo& m = loadMemo_[(ea >> kPageShift) & (kDataMemos - 1)];
        if (heldPage(m, ea)) {
            const uint32_t physical = pagePhysical(m, ea) ^ endianFlip(bytes);
            lastPhysical_ = physical;
            idleNoteAccess(physical, bytes);
            return uint32_t(readPhysical(physical, bytes, accessWim_));
        }
    }
    checkDataAccess(ea, bytes);
    dataBreakpoint(ea, bytes, false);
    if (ea % bytes == 0) {
        // translated by its ea, so dar and the page are the program's (601UM 2.4.3.1)
        const uint32_t physical = translateData(ea, false) ^ endianFlip(bytes);
        lastPhysical_ = physical;
        idleNoteAccess(physical, bytes);
        return uint32_t(readPhysical(physical, bytes, accessWim_));
    }
    return uint32_t(readMisaligned(ea, bytes));
}

// a misaligned operand splits at the double word, both halves translated first (601UM 9.3.2.3)
namespace {
constexpr unsigned kDoubleWordBytes = 8;
unsigned firstSplice(uint32_t ea, unsigned bytes) {
    return std::min(bytes, kDoubleWordBytes - (ea & (kDoubleWordBytes - 1)));
}
}  // namespace

uint64_t Ppc601::readMisaligned(uint32_t ea, unsigned bytes) {
    const unsigned first = firstSplice(ea, bytes), second = bytes - first;
    const uint32_t physical = translateData(ea, false), wim = accessWim_;
    lastPhysical_ = physical;
    idleNoteAccess(physical, first);
    if (!second) return readPhysical(physical, bytes, wim);
    const uint32_t physical2 = translateData(ea + first, false), wim2 = accessWim_;
    idleNoteAccess(physical2, second);
    const uint64_t high = readPhysical(physical, first, wim);
    return high << (8 * second) | readPhysical(physical2, second, wim2);
}

void Ppc601::writeMisaligned(uint32_t ea, unsigned bytes, uint64_t value) {
    const unsigned first = firstSplice(ea, bytes), second = bytes - first;
    const uint32_t physical = translateData(ea, true), wim = accessWim_;
    idleNoteAccess(physical, first);
    if (!second) {
        writePhysical(physical, bytes, value, wim);
        return;
    }
    const uint32_t physical2 = translateData(ea + first, true), wim2 = accessWim_;
    idleNoteAccess(physical2, second);
    writePhysical(physical, first, value >> (8 * second), wim);
    writePhysical(physical2, second, value & ((uint64_t(1) << (8 * second)) - 1), wim2);
}

void Ppc601::store(uint32_t ea, unsigned bytes, uint32_t value) {
    if (!(ea & (bytes - 1)) && !hid5_) {
        const DataMemo& m = storeMemo_[(ea >> kPageShift) & (kDataMemos - 1)];
        if (heldPage(m, ea)) {
            const uint32_t physical = pagePhysical(m, ea) ^ endianFlip(bytes);
            idleNoteAccess(physical, bytes);
            writePhysical(physical, bytes, value, accessWim_);
            return;
        }
    }
    checkDataAccess(ea, bytes);
    dataBreakpoint(ea, bytes, true);
    if (ea % bytes == 0) {
        const uint32_t physical = translateData(ea, true) ^ endianFlip(bytes);
        idleNoteAccess(physical, bytes);
        writePhysical(physical, bytes, value, accessWim_);
        return;
    }
    writeMisaligned(ea, bytes, value);
}

// --- special-purpose registers ---

uint32_t Ppc601::spr(unsigned n) const {
    switch (n) {
    case kSprMq: return mq_;
    case kSprXer: return xer_;
    case kSprRtcuRead: case kSprRtcu: return rtcu_;
    case kSprRtclRead: case kSprRtcl: return rtcl_ & kRtclImplemented;
    case kSprDecRead: case kSprDec: return dec_;
    case kSprLr: return lr_;
    case kSprCtr: return ctr_;
    case kSprDsisr: return dsisr_;
    case kSprDar: return dar_;
    case kSprSdr1: return sdr1_;
    case kSprSrr0: return srr0_;
    case kSprSrr1: return srr1_;
    case kSprSprg0: case kSprSprg0 + 1: case kSprSprg0 + 2: case kSprSprg0 + 3:
        return sprg_[n - kSprSprg0];
    case kSprEar: return ear_;
    case kSprPvr: return kPvr;
    case kSprHid0: return hid0_;
    case kSprHid1: return hid1_;
    case kSprHid2: return hid2_;
    case kSprHid5: return hid5_;
    case kSprHid15: return hid15_;
    default:
        if (n >= kSprIbat0u && n < kSprIbat0u + 8) return bat_[n - kSprIbat0u];
        return 0;
    }
}

namespace {
// what mfspr may read: tables 3-40 and 3-41
bool readable(unsigned n) {
    switch (n) {
    case Ppc601::kSprMq: case Ppc601::kSprXer: case Ppc601::kSprRtcuRead: case Ppc601::kSprRtclRead:
    case Ppc601::kSprDecRead: case Ppc601::kSprLr: case Ppc601::kSprCtr: case Ppc601::kSprDsisr:
    case Ppc601::kSprDar: case Ppc601::kSprRtcu: case Ppc601::kSprRtcl: case Ppc601::kSprDec:
    case Ppc601::kSprSdr1: case Ppc601::kSprSrr0: case Ppc601::kSprSrr1: case Ppc601::kSprEar:
    case Ppc601::kSprPvr: case Ppc601::kSprHid0: case Ppc601::kSprHid1: case Ppc601::kSprHid2:
    case Ppc601::kSprHid5: case Ppc601::kSprHid15:
        return true;
    default:
        return (n >= Ppc601::kSprSprg0 && n < Ppc601::kSprSprg0 + 4) ||
               (n >= Ppc601::kSprIbat0u && n < Ppc601::kSprIbat0u + 8);
    }
}
// the registers the rtc pin moves: the board's time must be current
bool rtcRegister(unsigned n) {
    switch (n) {
    case Ppc601::kSprRtcuRead: case Ppc601::kSprRtclRead: case Ppc601::kSprDecRead:
    case Ppc601::kSprRtcu: case Ppc601::kSprRtcl: case Ppc601::kSprDec:
        return true;
    default:
        return false;
    }
}
}  // namespace

// an spr the 601 lacks is a no-op; with SPR[0] set, user state traps first (601UM 2.1.1)
void Ppc601::moveFromSpr(uint32_t w) {
    const unsigned n = sprField(w);
    if (sprSupervisor(n) && (msr_ & msr601::kPR)) privileged();
    if (!readable(n)) return;
    if (rtcRegister(n)) touchBoard();
    r_[rD(w)] = spr(n);
}

void Ppc601::moveToSpr(uint32_t w) {
    const unsigned n = sprField(w);
    if (sprSupervisor(n) && (msr_ & msr601::kPR)) privileged();
    const uint32_t v = r_[rD(w)];
    if (rtcRegister(n)) touchBoard();
    switch (n) {
    case kSprMq: mq_ = v; return;
    case kSprXer: xer_ = v & xer601::kImplemented; return;
    case kSprLr: lr_ = v; return;
    case kSprCtr: ctr_ = v; return;
    case kSprDsisr: dsisr_ = v; return;
    case kSprDar: dar_ = v; return;
    case kSprRtcu: rtcu_ = v; return;
    case kSprRtcl: rtcl_ = v & kRtclImplemented; return;
    case kSprDec: setDecrementer(v & kDecImplemented); return;
    case kSprSdr1: sdr1_ = v; return;
    case kSprSrr0: srr0_ = v; return;
    case kSprSrr1: srr1_ = v; return;
    case kSprEar: ear_ = v; return;
    case kSprHid0:
        // a checkstop source bit can be cleared, never set (601UM 2.3.3.13.1)
        hid0_ = (v & ~kHid0Sources) | (hid0_ & v & kHid0Sources);
        purgeQueue();
        return;
    case kSprHid1: hid1_ = v; purgeQueue(); return;
    case kSprHid2: hid2_ = v; purgeQueue(); return;
    case kSprHid5: hid5_ = v; return;
    case kSprHid15: hid15_ = v; return;
    default:
        if (n >= kSprSprg0 && n < kSprSprg0 + 4) sprg_[n - kSprSprg0] = v;
        else if (n >= kSprIbat0u && n < kSprIbat0u + 8) {
            keepQueue();
            bat_[n - kSprIbat0u] = v;
            forgetTranslations();
            purgeItlb();
        }
        // pvr, the user read-only numbers and unknown sprs: no-op
        return;
    }
}

// --- results ---

void Ppc601::setCr0(uint32_t result) {
    const int32_t s = int32_t(result);
    unsigned bits = s < 0 ? 8u : s > 0 ? 4u : 2u;
    if (xer_ & xer601::kSO) bits |= 1u;
    setCrField(0, bits);
}

// --- the commonest words, each as execute() would reach it ---

namespace {
enum RunIndex : uint8_t {
    kRunExecute, kRunLwz, kRunLwzu, kRunLbz, kRunLbzu, kRunLhz, kRunLhzu, kRunLha, kRunLhau, kRunStw, kRunStwu,
    kRunStb, kRunStbu, kRunSth, kRunSthu,
    kRunLwzx, kRunLbzx, kRunLhzx, kRunLhax, kRunLwzux, kRunLbzux, kRunLhzux, kRunLhaux, kRunStwx, kRunStbx, kRunSthx,
    kRunBclr, kRunBcctr, kRunMfspr, kRunMtspr, kRunMtlr, kRunMtctr, kRunOr, kRunCmp, kRunCmpl, kRunAdd, kRunSubf,
    kRunAnd, kRunExtsh, kRunMtcrf, kRunAddi, kRunAddis, kRunCmpli, kRunCmpi, kRunBc, kRunB, kRunRlwimi, kRunRlwinm,
    kRunOri, kRunAndi, kRunAddic, kRunGroup31, kRunCount
};
}  // namespace

// indexed by RunIndex
const Ppc601::Run Ppc601::kRuns[] = {
    &call<&Ppc601::execute>,
    &call<&Ppc601::runLoadD<4, false, false>>, &call<&Ppc601::runLoadD<4, true, false>>,
    &call<&Ppc601::runLoadD<1, false, false>>, &call<&Ppc601::runLoadD<1, true, false>>,
    &call<&Ppc601::runLoadD<2, false, false>>, &call<&Ppc601::runLoadD<2, true, false>>,
    &call<&Ppc601::runLoadD<2, false, true>>, &call<&Ppc601::runLoadD<2, true, true>>,
    &call<&Ppc601::runStoreD<4, false>>, &call<&Ppc601::runStoreD<4, true>>,
    &call<&Ppc601::runStoreD<1, false>>, &call<&Ppc601::runStoreD<1, true>>,
    &call<&Ppc601::runStoreD<2, false>>, &call<&Ppc601::runStoreD<2, true>>,
    &call<&Ppc601::runLoadX<4, false, false>>, &call<&Ppc601::runLoadX<1, false, false>>,
    &call<&Ppc601::runLoadX<2, false, false>>, &call<&Ppc601::runLoadX<2, false, true>>,
    &call<&Ppc601::runLoadX<4, true, false>>, &call<&Ppc601::runLoadX<1, true, false>>,
    &call<&Ppc601::runLoadX<2, true, false>>, &call<&Ppc601::runLoadX<2, true, true>>,
    &call<&Ppc601::runStoreX<4>>, &call<&Ppc601::runStoreX<1>>, &call<&Ppc601::runStoreX<2>>,
    &call<&Ppc601::runBclr>, &call<&Ppc601::runBcctr>, &call<&Ppc601::moveFromSpr>, &call<&Ppc601::moveToSpr>,
    [](Ppc601& cpu, uint32_t w) { cpu.lr_ = cpu.r_[rD(w)]; }, [](Ppc601& cpu, uint32_t w) { cpu.ctr_ = cpu.r_[rD(w)]; },
    &call<&Ppc601::runOr>, &call<&Ppc601::runCmp>, &call<&Ppc601::runCmpl>, &call<&Ppc601::runAdd>,
    [](Ppc601& cpu, uint32_t w) {  // subf
        const uint32_t res = cpu.r_[rB(w)] - cpu.r_[rA(w)];
        cpu.r_[rD(w)] = res;
        if (rc(w)) cpu.setCr0(res);
    },
    [](Ppc601& cpu, uint32_t w) {  // and
        const uint32_t res = cpu.r_[rD(w)] & cpu.r_[rB(w)];
        cpu.r_[rA(w)] = res;
        if (rc(w)) cpu.setCr0(res);
    },
    [](Ppc601& cpu, uint32_t w) {  // extsh
        const uint32_t res = uint32_t(int32_t(int16_t(cpu.r_[rD(w)])));
        cpu.r_[rA(w)] = res;
        if (rc(w)) cpu.setCr0(res);
    },
    &call<&Ppc601::runMtcrf>,
    &call<&Ppc601::executeMajor<14>>, &call<&Ppc601::executeMajor<15>>, &call<&Ppc601::executeMajor<10>>,
    &call<&Ppc601::executeMajor<11>>, &call<&Ppc601::executeMajor<16>>, &call<&Ppc601::executeMajor<18>>,
    &call<&Ppc601::executeMajor<20>>, &call<&Ppc601::executeMajor<21>>, &call<&Ppc601::executeMajor<24>>,
    &call<&Ppc601::executeMajor<28>>, &call<&Ppc601::executeMajor<12>>, &call<&Ppc601::executeGroup31>,
};

// the most frequent words; the rest through execute()
uint8_t Ppc601::runFor(uint32_t w) {
    static_assert(std::size(kRuns) == kRunCount, "a handler for each RunIndex");
    switch (opcode(w)) {
    case 10: return kRunCmpli;
    case 11: return kRunCmpi;
    case 12: return kRunAddic;
    case 14: return kRunAddi;
    case 15: return kRunAddis;
    case 16: return kRunBc;
    case 18: return kRunB;
    case 20: return kRunRlwimi;
    case 21: return kRunRlwinm;
    case 24: return kRunOri;
    case 28: return kRunAndi;
    case 32: return kRunLwz;
    case 33: return kRunLwzu;
    case 34: return kRunLbz;
    case 35: return kRunLbzu;
    case 40: return kRunLhz;
    case 41: return kRunLhzu;
    case 42: return kRunLha;
    case 43: return kRunLhau;
    case 36: return kRunStw;
    case 37: return kRunStwu;
    case 38: return kRunStb;
    case 39: return kRunStbu;
    case 44: return kRunSth;
    case 45: return kRunSthu;
    case 19: return xo10(w) == 16 ? kRunBclr : xo10(w) == 528 ? kRunBcctr : kRunExecute;
    case 31:
        switch (xo10(w)) {  // exact xo10: an oe or other bit set goes the whole way
        case 339: return kRunMfspr;
        case 467: return sprField(w) == kSprLr ? kRunMtlr : sprField(w) == kSprCtr ? kRunMtctr : kRunMtspr;
        case 444: return kRunOr;
        case 0: return kRunCmp;
        case 32: return kRunCmpl;
        case 266: return kRunAdd;
        case 40: return kRunSubf;
        case 28: return kRunAnd;
        case 922: return kRunExtsh;
        case 144: return kRunMtcrf;
        case 23: return kRunLwzx;
        case 55: return kRunLwzux;
        case 87: return kRunLbzx;
        case 119: return kRunLbzux;
        case 279: return kRunLhzx;
        case 311: return kRunLhzux;
        case 343: return kRunLhax;
        case 375: return kRunLhaux;
        case 151: return kRunStwx;
        case 215: return kRunStbx;
        case 407: return kRunSthx;
        default: return kRunGroup31;
        }
    default: return kRunExecute;
    }
}

// execute's switch, its case known
template <unsigned Major>
void Ppc601::executeMajor(uint32_t w) {
    if (opcode(w) != Major) __builtin_unreachable();
    executeWord(w);
}

// executeLoadStoreD's d-form loads and stores
template <unsigned Bytes, bool Update, bool Signed>
void Ppc601::runLoadD(uint32_t w) {
    const unsigned d = rD(w), a = rA(w);
    const uint32_t ea = ((Update || a) ? r_[a] : 0) + uint32_t(simm(w));
    uint32_t v = load(ea, Bytes);
    if (Signed) v = uint32_t(int32_t(int16_t(v)));
    r_[d] = v;
    if (Update && a != 0 && a != d) r_[a] = ea;
}

// executeLoadStore31's indexed ones
template <unsigned Bytes, bool Update, bool Signed>
void Ppc601::runLoadX(uint32_t w) {
    const unsigned d = rD(w), a = rA(w);
    const uint32_t ea = ((Update || a) ? r_[a] : 0) + r_[rB(w)];
    uint32_t v = load(ea, Bytes);
    if (Signed) v = uint32_t(int32_t(int16_t(v)));
    r_[d] = v;
    if (Update && a != 0 && a != d) r_[a] = ea;
}

template <unsigned Bytes>
void Ppc601::runStoreX(uint32_t w) {
    const unsigned a = rA(w);
    constexpr uint32_t kMask = Bytes == 4 ? 0xFFFFFFFFu : (1u << (8 * Bytes)) - 1;
    store((a ? r_[a] : 0) + r_[rB(w)], Bytes, r_[rD(w)] & kMask);
}

template <unsigned Bytes, bool Update>
void Ppc601::runStoreD(uint32_t w) {
    const unsigned d = rD(w), a = rA(w);
    const uint32_t ea = ((Update || a) ? r_[a] : 0) + uint32_t(simm(w));
    constexpr uint32_t kMask = Bytes == 4 ? 0xFFFFFFFFu : (1u << (8 * Bytes)) - 1;
    store(ea, Bytes, r_[d] & kMask);
    if (Update) r_[a] = ea;
}

// executeGroup19's bclr and bcctr
void Ppc601::runBclr(uint32_t w) { branchConditional(w, lr_ & ~3u); }

void Ppc601::runBcctr(uint32_t w) {
    const uint32_t target = ctr_ & ~3u;
    const bool taken = conditionPasses(rD(w), rA(w));
    if (lk(w)) lr_ = pc_ + 4;
    if (taken) nextPc_ = target;
}

// each of crm's bits a field (601UM mtcrf)
void Ppc601::runMtcrf(uint32_t w) {
    uint32_t m = (w >> 12) & 0xFF;
    m = (m | m << 12) & 0x000F000Fu;
    m = (m | m << 6) & 0x03030303u;
    m = (m | m << 3) & 0x11111111u;
    m *= 15;
    cr_ = (cr_ & ~m) | (r_[rD(w)] & m);
}

// executeGroup31's or, cmp, cmpl and add
void Ppc601::runOr(uint32_t w) {
    const uint32_t res = r_[rD(w)] | r_[rB(w)];
    r_[rA(w)] = res;
    if (rc(w)) setCr0(res);
}

void Ppc601::runCmp(uint32_t w) {
    const int32_t x = int32_t(r_[rA(w)]), y = int32_t(r_[rB(w)]);
    setCrField(crfD(w), (x < y ? 8u : x > y ? 4u : 2u) | ((xer_ & xer601::kSO) ? 1u : 0u));
}

void Ppc601::runCmpl(uint32_t w) {
    const uint32_t x = r_[rA(w)], y = r_[rB(w)];
    setCrField(crfD(w), (x < y ? 8u : x > y ? 4u : 2u) | ((xer_ & xer601::kSO) ? 1u : 0u));
}

void Ppc601::runAdd(uint32_t w) {
    const uint32_t x = r_[rA(w)], y = r_[rB(w)];
    const uint64_t sum = uint64_t(x) + y;
    const uint32_t res = uint32_t(sum);
    r_[rD(w)] = res;
    if (rc(w)) setCr0(res);
}

// --- dispatch by primary opcode (601UM table A-1) ---

void Ppc601::execute(uint32_t w) { executeWord(w); }

[[gnu::always_inline]] inline void Ppc601::executeWord(uint32_t w) {
    const unsigned op = opcode(w);
    switch (op) {
    case 3:  // twi
        trap(rD(w), r_[rA(w)], uint32_t(simm(w)));
        return;
    case 7: {  // mulli: the low 32 bits of the product
        r_[rD(w)] = uint32_t(int64_t(int32_t(r_[rA(w)])) * simm(w));
        return;
    }
    case 8: {  // subfic
        const uint32_t a = r_[rA(w)], imm = uint32_t(simm(w));
        r_[rD(w)] = imm - a;
        setCarry(uint64_t(~a) + imm + 1 > 0xFFFFFFFFull);
        return;
    }
    case 10: {  // cmpli
        const uint32_t a = r_[rA(w)], b = uimm(w);
        setCrField(crfD(w), (a < b ? 8u : a > b ? 4u : 2u) | ((xer_ & xer601::kSO) ? 1u : 0u));
        return;
    }
    case 11: {  // cmpi
        const int32_t a = int32_t(r_[rA(w)]), b = simm(w);
        setCrField(crfD(w), (a < b ? 8u : a > b ? 4u : 2u) | ((xer_ & xer601::kSO) ? 1u : 0u));
        return;
    }
    case 12:    // addic
    case 13: {  // addic.
        const uint32_t a = r_[rA(w)], imm = uint32_t(simm(w));
        const uint32_t d = a + imm;
        r_[rD(w)] = d;
        setCarry(d < a);
        if (op == 13) setCr0(d);
        return;
    }
    case 14:  // addi: (rA|0) + SIMM
        r_[rD(w)] = (rA(w) ? r_[rA(w)] : 0) + uint32_t(simm(w));
        return;
    case 15:  // addis
        r_[rD(w)] = (rA(w) ? r_[rA(w)] : 0) + (uimm(w) << 16);
        return;
    case 16: {  // bc
        const uint32_t bd = uint32_t(int32_t(int16_t(w & 0xFFFC)));
        branchConditional(w, aa(w) ? bd : pc_ + bd);
        return;
    }
    case 17:  // sc: srr0 the next instruction, srr1[0-15] the word's low half (table 5-22)
        raise(Ppc601Vector::SystemCall, pc_ + 4, w << 16);
    case 18: {  // b
        uint32_t li = w & 0x03FFFFFCu;
        if (li & 0x02000000u) li |= 0xFC000000u;
        const uint32_t target = aa(w) ? li : pc_ + li;
        if (lk(w)) lr_ = pc_ + 4;
        nextPc_ = target;
        return;
    }
    case 19:
        executeGroup19(w);
        return;
    case 20: {  // rlwimi
        const uint32_t m = mask(mb(w), me(w));
        const uint32_t r = rotl(r_[rD(w)], rB(w));
        r_[rA(w)] = (r & m) | (r_[rA(w)] & ~m);
        if (rc(w)) setCr0(r_[rA(w)]);
        return;
    }
    case 21: {  // rlwinm
        r_[rA(w)] = rotl(r_[rD(w)], rB(w)) & mask(mb(w), me(w));
        if (rc(w)) setCr0(r_[rA(w)]);
        return;
    }
    case 23: {  // rlwnm
        r_[rA(w)] = rotl(r_[rD(w)], r_[rB(w)] & 31) & mask(mb(w), me(w));
        if (rc(w)) setCr0(r_[rA(w)]);
        return;
    }
    case 24: r_[rA(w)] = r_[rD(w)] | uimm(w); return;                 // ori
    case 25: r_[rA(w)] = r_[rD(w)] | (uimm(w) << 16); return;         // oris
    case 26: r_[rA(w)] = r_[rD(w)] ^ uimm(w); return;                 // xori
    case 27: r_[rA(w)] = r_[rD(w)] ^ (uimm(w) << 16); return;         // xoris
    case 28: r_[rA(w)] = r_[rD(w)] & uimm(w); setCr0(r_[rA(w)]); return;          // andi.
    case 29: r_[rA(w)] = r_[rD(w)] & (uimm(w) << 16); setCr0(r_[rA(w)]); return;  // andis.
    case 31:
        executeGroup31(w);
        return;
    case 9: {  // dozi: SIMM - rA, or 0 when rA > SIMM (601UM ch. 10)
        const int32_t x = int32_t(r_[rA(w)]), y = simm(w);
        r_[rD(w)] = x > y ? 0u : uint32_t(y - int64_t(x));
        return;
    }
    case 22: {  // rlmi: rS rotated by rB, inserted under MASK(MB, ME)
        const uint32_t m = mask(mb(w), me(w));
        r_[rA(w)] = (rotl(r_[rD(w)], r_[rB(w)] & 31) & m) | (r_[rA(w)] & ~m);
        if (rc(w)) setCr0(r_[rA(w)]);
        return;
    }
    case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55:  // fp loads, stores
        executeFloatLoadStoreD(w);
        return;
    case 59:  // single-precision arithmetic
        executeGroup59(w);
        return;
    case 63:
        executeGroup63(w);
        return;
    default:
        break;
    }
    if (op >= 32 && op <= 47) {
        executeLoadStoreD(w);
        return;
    }
    // 0-2, 4-6, 30, 56-58, 60-62 and the 64-bit tdi: illegal (601UM 10.3)
    illegal();
}

}  // namespace happymac
