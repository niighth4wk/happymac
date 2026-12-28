// ppc601_fast_blocks.cpp - the faster processor's translated blocks
// references: PowerPC 601 RISC Microprocessor User's Manual (MPC601UM/AD); the emulator's
//             own faster processor, whose step() each block must match word for word
//
// the faster processor charges a clock an instruction and keeps no cache, so a block
// can count its words in one add and run its register words as host instructions.
// every other word is a call doing what step() does for it. a block is entered only
// where step() could take no exception before its last word and no limit of the run
// falls inside it; the machine is then the same as the interpreter's, word for word

#include "happymac/cpu/ppc/ppc601.hpp"

#include <cstring>

#include "ppc601_internal.hpp"

namespace happymac {

using namespace ppc;

namespace {

// bo's bits that make a branch unconditional: no ctr test, no cr test (601UM table 3-55)
constexpr unsigned kBranchAlways = 0x14;

// a block's words against memory, inline: a library call costs more than a short block
bool sameWords(const uint8_t* a, const uint8_t* b, unsigned words) {
    unsigned i = 0;
    for (; i + 2 <= words; i += 2) {
        uint64_t x, y;
        std::memcpy(&x, a + 4 * i, 8);
        std::memcpy(&y, b + 4 * i, 8);
        if (x != y) return false;
    }
    if (i < words) {
        uint32_t x, y;
        std::memcpy(&x, a + 4 * i, 4);
        std::memcpy(&y, b + 4 * i, 4);
        if (x != y) return false;
    }
    return true;
}

uint32_t bigEndianWord(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// group 31 words that only read and write registers (no memory, no msr, no spr but these)
bool pureGroup31(uint32_t w) {
    switch (xo10(w)) {
    case 0: case 32:                          // cmp, cmpl
    case 8: case 520: case 10: case 522:      // subfc, addc
    case 136: case 648: case 138: case 650:   // subfe, adde
    case 200: case 712: case 202: case 714:   // subfze, addze
    case 232: case 744: case 234: case 746:   // subfme, addme
    case 40: case 552: case 266: case 778:    // subf, add
    case 104: case 616:                       // neg
    case 235: case 747: case 75: case 11:     // mullw, mulhw, mulhwu
    case 459: case 971: case 491: case 1003:  // divwu, divw
    case 19: case 144: case 512:              // mfcr, mtcrf, mcrxr
    case 24: case 536: case 792: case 824:    // slw, srw, sraw, srawi
    case 26: case 922: case 954:              // cntlzw, extsh, extsb
    case 28: case 60: case 124: case 284:     // and, andc, nor, eqv
    case 316: case 412: case 444: case 476:   // xor, orc, or, nand
        return true;
    case 339: case 467: {  // mfspr, mtspr of xer, lr, ctr: never privileged
        const unsigned spr = sprField(w);
        return spr == 1 || spr == 8 || spr == 9;
    }
    default:
        return false;
    }
}

bool pureWord(uint32_t w) {
    switch (opcode(w)) {
    case 7: case 8: case 10: case 11: case 12: case 13:   // mulli subfic cmpli cmpi addic addic.
    case 14: case 15: case 20: case 21: case 23:          // addi addis rlwimi rlwinm rlwnm
    case 24: case 25: case 26: case 27: case 28: case 29: // ori oris xori xoris andi. andis.
        return true;
    case 19:  // mcrf and the condition register logic
        switch (xo10(w)) {
        case 0: case 33: case 129: case 193: case 225: case 257: case 289: case 417: case 449:
            return true;
        default:
            return false;
        }
    case 31:
        return pureGroup31(w);
    default:
        return false;
    }
}

}  // namespace

// --- forming a block ---

// how one word runs: inline where the host does exactly what execute() does, else a call
Ppc601Jit::FastWord Ppc601::fastForm(uint32_t w) const {
    using Form = Ppc601Jit::Form;
    Ppc601Jit::FastWord f;
    f.word = w;
    f.info = uint32_t(runFor(w)) << Ppc601Jit::kInfoOwnShift;
    f.form = pureWord(w) ? Form::Pure : Form::Call;
    const unsigned op = opcode(w);
    auto set = [&](Form form, unsigned d, unsigned a, unsigned b = 0) {
        f.form = form;
        f.d = uint8_t(d);
        f.a = uint8_t(a);
        f.b = uint8_t(b);
    };
    switch (op) {
    case 16: case 18:  // bc, b
        f.form = Form::Branch;
        break;
    case 19:  // bclr, bcctr
        if (xo10(w) == 16 || xo10(w) == 528) f.form = Form::Branch;
        break;
    case 32: case 34: case 40: case 42: case 36: case 38: case 44:  // lwz lbz lhz lha stw stb sth
        f.form = Form::Memory;
        break;
    case 33: case 43:  // lwzu, lhau: the valid forms only (601UM ch. 10)
        if (rA(w) != 0 && rA(w) != rD(w)) f.form = Form::Memory;
        break;
    case 37:  // stwu
        if (rA(w) != 0) f.form = Form::Memory;
        break;
    case 14:  // addi: (rA|0) + SIMM
        set(Form::AddImmediate, rD(w), rA(w));
        f.immediate = uint32_t(simm(w));
        break;
    case 15:  // addis
        set(Form::AddImmediate, rD(w), rA(w));
        f.immediate = uimm(w) << 16;
        break;
    case 24: case 25:  // ori, oris
        set(Form::OrImmediate, rA(w), rD(w));
        f.immediate = op == 25 ? uimm(w) << 16 : uimm(w);
        break;
    case 26: case 27:  // xori, xoris
        set(Form::XorImmediate, rA(w), rD(w));
        f.immediate = op == 27 ? uimm(w) << 16 : uimm(w);
        break;
    case 21:  // rlwinm without the record
        if (rc(w)) break;
        set(Form::RotateMask, rA(w), rD(w));
        f.shift = uint8_t(rB(w));
        f.immediate = mask(mb(w), me(w));
        break;
    case 31:  // the exact words, oe and rc clear
        switch (xo10(w)) {
        case 23: case 87: case 279: case 343: case 151: case 215: case 407:  // lwzx lbzx lhzx lhax stwx stbx sthx
            f.form = Form::Memory;
            break;
        case 444: if (!rc(w)) set(Form::Or, rA(w), rD(w), rB(w)); break;
        case 28: if (!rc(w)) set(Form::And, rA(w), rD(w), rB(w)); break;
        case 316: if (!rc(w)) set(Form::Xor, rA(w), rD(w), rB(w)); break;
        case 124: if (!rc(w)) set(Form::Nor, rA(w), rD(w), rB(w)); break;
        case 60: if (!rc(w)) set(Form::AndComplement, rA(w), rD(w), rB(w)); break;
        case 266: if (!rc(w)) set(Form::Add, rD(w), rA(w), rB(w)); break;
        case 40: if (!rc(w)) set(Form::SubtractFrom, rD(w), rA(w), rB(w)); break;
        default: break;
        }
        break;
    default:
        break;
    }
    return f;
}

// the words from physical on, within the page, to the first branch (included)
Ppc601Jit::Block Ppc601::fastMake(uint32_t physical, const uint8_t* bytes) {
    Ppc601Jit::FastWord words[Ppc601Jit::kMaxWords];
    unsigned n = 0;
    for (uint32_t at = physical; n < Ppc601Jit::kMaxWords; at += 4) {
        if (n && (at & 0xFFFu) == 0) break;
        const uint32_t w = bigEndianWord(bytes + (at - physical));
        words[n++] = fastForm(w);
        // a branch that may fall through goes on: taken, it leaves the block (fastAfter)
        const unsigned op = opcode(w);
        const bool always = (rD(w) & kBranchAlways) == kBranchAlways;  // bo 1z1zz
        if (op == 17 || op == 18) break;  // sc, b
        if (op == 16 && always) break;
        if (op == 19 && !pureWord(w) && (always || (xo10(w) != 16 && xo10(w) != 528))) break;  // rfi, isync...
    }
    Ppc601Jit::FastLayout layout;
    layout.gpr = int32_t(reinterpret_cast<const uint8_t*>(&r_[0]) - reinterpret_cast<const uint8_t*>(this));
    layout.call = &Ppc601::fastCallFor;
    layout.pure = &Ppc601::fastPureFor;
    layout.memory = &Ppc601::fastMemoryFor;
    layout.branch = &Ppc601::fastBranchFor;
    layout.end = &Ppc601::fastEndFor;
    return fastJit_.makeFast(physical, words, n, layout);
}

// --- running one ---

// a block in place of step() at pc, where it would be exact; kJitNone to step instead
uint32_t Ppc601::fastRun() {
    if (idle_.tracing || hooked() || littleEndian() || (hid1_ >> kHid1ModeShift & 7u) || (msr_ & msr601::kSE))
        return kJitNone;
    // step() would take the interrupt before the word
    if ((msr_ & msr601::kEE) && (externalInterrupt_ || decrementerRequest_)) return kJitNone;
    bool ran = false;
    for (;;) {
        // the fetch's own translation of a new page, where it can raise nothing
        const uint32_t none = ran ? kJitRan : kJitNone;
        if ((!fetchPageValid_ || (pc_ >> 12) != fetchPage_) && !fetchPageQuiet(pc_)) return none;
        if (fetchPageWim_ & kWimI) return none;
        const uint32_t physical = fetchPagePhysical_ | (pc_ & 0xFFFu);
        Ppc601Jit::Entry* entry = fastJit_.findFast(physical);
        // the content check, after a write to the page (a store, a bus master, the memory map)
        const uint32_t writes = pageWrites(physical);
        if (entry && entry->writes != writes) {
            const uint8_t* bytes = fastBytes(physical, false);
            if (bytes && sameWords(bytes, entry->bytes, entry->count)) {
                entry->writes = writes;
            } else {
                fastJit_.forget(physical);
                ++fastChanged_;
                entry = nullptr;
            }
        }
        if (!entry) {
            const uint8_t* bytes = fastBytes(physical, false);
            if (!bytes || !fastJit_.hot(physical) || !fastMake(physical, bytes)) return none;
            entry = fastJit_.findFast(physical);
            entry->writes = writes;
        }
        const Ppc601Jit::Block block = entry->block;
        const uint8_t* const made = entry->bytes;
        const unsigned count = entry->count;
        // the run's limits all fall at or after the block's last word
        const uint64_t n = count;
        if (stepsThisRun_ + n > jitCount_ || timing_.clock + n > jitUntil_) return none;
        // the idle detector seeking its head looks at every word, and acts only at the head:
        // a block without the head after its first word runs, and its looks are made after it
        bool seeking = false;
        if (idleOn_ && idle_.countdown <= n) {
            if (idle_.countdown != 1 || idle_.stride != 1 || idle_.phase == IdlePhase::Waiting ||
                idle_.steps + n > kIdlePassLimit)
                return none;
            const uint32_t head = idle_.head - pc_;  // the head at a word after the first?
            if (head >= 4 && head < 4 * count && !(head & 3u)) return none;
            seeking = true;
            idle_.countdown = unsigned(n) + 2;  // no word in the block counts it to 0
        }
        fastPc_ = pc_;
        fastPhysical_ = physical;
        fastWords_ = count;
        fastLastWord_ = bigEndianWord(made + 4 * (count - 1));
        boardTouched_ = false;  // as run() clears it before each step
        accessWim_ = fetchPageWim_;  // as the first word's fetch leaves it
        const uint64_t before = instructions_;
        const uint32_t status = block(this);
        if (jitFailure_) {
            const std::exception_ptr failure = jitFailure_;
            jitFailure_ = nullptr;
            std::rethrow_exception(failure);
        }
        if (seeking) {
            // each word's look but the last found no head; the last's is made unless the word
            // ended the batch, which run() leaves before it counts the look down
            const uint64_t words = instructions_ - before;
            idle_.countdown = idle_.stride = 1;
            if (words > 1) idle_.steps += unsigned(words - 1);
            if (!(boardTouched_ || timing_.clock >= jitUntil_)) {
                idle_.countdown = 0;
                idleLook(jitCount_, jitUntil_);
            }
        }
        if (status == kJitStop) return kJitStop;
        ran = true;
        // a taken branch, all else checked by fastAfter: the next block, unless the idle
        // detector has begun to record
        if (status != kFastNext || idle_.tracing) return kJitRan;
    }
}

// after a called word: kJitLeave or kJitStop where run() or step() would not go straight on
uint32_t Ppc601::fastAfter(unsigned index) {
    if (boardTouched_ || timing_.clock >= jitUntil_ || state_ != State::Running) return kJitStop;
    // a store into the block's own words: the block may be out of date from here
    if ((fastStoreAt_ >> 12) == (fastPhysical_ >> 12)) {
        const uint8_t* bytes = fastBytes(fastPhysical_, false);
        const Ppc601Jit::Entry* entry = fastJit_.findFast(fastPhysical_);
        if (entry && bytes && !sameWords(bytes, entry->bytes, entry->count)) {
            fastJit_.forget(fastPhysical_);
            ++fastChanged_;
            return kJitLeave;
        }
    }
    // step() would do something the blocks do not: back to run()
    if (littleEndian() || (hid1_ >> kHid1ModeShift & 7u) || (msr_ & msr601::kSE) || hooked() || idle_.tracing)
        return kJitLeave;
    if ((msr_ & msr601::kEE) && (externalInterrupt_ || decrementerRequest_)) return kJitLeave;
    // the next word is not the block's next, or is no longer fetched the same way: the next block
    if (pc_ != fastPc_ + 4 * (index + 1) || !fetchPageValid_ || (pc_ >> 12) != (fastPc_ >> 12) ||
        (fetchPageWim_ & kWimI))
        return kFastNext;
    return 0;
}

// step()'s work for a word of the block, the inline words before it counted first
uint32_t Ppc601::fastCall(uint32_t w, uint32_t info) {
    const unsigned pending = (info >> Ppc601Jit::kInfoPendingShift) & 0xFFu;
    const unsigned index = (info >> Ppc601Jit::kInfoIndexShift) & 0xFFu;
    const uint8_t run = uint8_t(info >> Ppc601Jit::kInfoOwnShift);
    if (pending) fastCount(pending);
    pc_ = fastPc_ + 4 * index;
    stepClock_ = timing_.clock;
    ++instructions_;
    accessWim_ = fetchPageWim_;  // as the fetch's translation leaves it
    word_ = w;
    nextPc_ = pc_ + 4;
    breakpointChecked_ = false;
    floatEnabled_ = 0;
    fasterClock();
    boardTouched_ = false;
    fastStoreAt_ = 1;
    try {
        try {
            kRuns[run](*this, w);
            if (floatEnabled_) {
                const uint32_t srr1 = floatEnabled_;
                floatEnabled_ = 0;
                raise(Ppc601Vector::Program, (srr1 & srr1601::kSubsequentAddress) ? nextPc_ : pc_, srr1);
            }
            pc_ = nextPc_;
        } catch (const Abort&) {
            // an exception has set pc, or the core has stopped
        }
        ++stepsThisRun_;
        ++jitInstructions_;
        // run() ends the batch before it counts the idle look down
        if (boardTouched_ || timing_.clock >= jitUntil_) return kJitStop;
        if (idleOn_) --idle_.countdown;
        return fastAfter(index);
    } catch (...) {
        // nothing may unwind through a block's host code: fastRun() throws it again
        jitFailure_ = std::current_exception();
        return kJitStop;
    }
}

// a register-only word: no bookkeeping unless it ends in an exception or a stop
uint32_t Ppc601::fastPure(uint32_t w, uint32_t info) {
    const unsigned pending = (info >> Ppc601Jit::kInfoPendingShift) & 0xFFu;
    const unsigned index = (info >> Ppc601Jit::kInfoIndexShift) & 0xFFu;
    const uint8_t run = uint8_t(info >> Ppc601Jit::kInfoOwnShift);
    // what an exception or a stop would read: the word's pc, and the word
    pc_ = fastPc_ + 4 * index;
    word_ = w;
    try {
        try {
            kRuns[run](*this, w);
            return 0;
        } catch (const Abort&) {
        }
    } catch (...) {
        jitFailure_ = std::current_exception();
        return kJitStop;
    }
    // it ended in an exception or a stop, pc set: the words before it and it, counted
    nextPc_ = fastPc_ + 4 * (index + 1);
    accessWim_ = fetchPageWim_;
    fastCount(pending + 1);
    fastStoreAt_ = 1;
    if (timing_.clock >= jitUntil_) {
        if (idleOn_) ++idle_.countdown;  // the last word ends the batch uncounted
        return kJitStop;
    }
    return fastAfter(index);
}

// a d-form load or store: in place through the page's memo, as load() or store() would do it
// with translateData, readPhysical and writePhysical; anything else as step() would
uint32_t Ppc601::fastMemory(uint32_t w, uint32_t info) {
    const unsigned op = opcode(w), d = rD(w), a = rA(w);
    bool update = false, write = false, sign = false;
    unsigned bytes = 4;
    uint32_t ea = 0;
    if (op == 31) {  // the x-forms: (rA|0) + rB, as executeLoadStore31
        const unsigned xo = xo10(w);
        write = xo == 151 || xo == 215 || xo == 407;
        bytes = (xo == 87 || xo == 215) ? 1u : (xo == 279 || xo == 343 || xo == 407) ? 2u : 4u;
        sign = xo == 343;
        ea = (a ? r_[a] : 0) + r_[rB(w)];
    } else {
        update = op == 33 || op == 37 || op == 43;
        write = op == 36 || op == 37 || op == 38 || op == 44;
        bytes = (op == 34 || op == 38) ? 1u : (op == 40 || op == 42 || op == 43 || op == 44) ? 2u : 4u;
        sign = op == 42 || op == 43;
        ea = ((update || a) ? r_[a] : 0) + uint32_t(simm(w));
    }
    // aligned, so within its page and segment; no data breakpoint (601UM 5.4.6.1, table 2-26)
    if (!(ea & (bytes - 1)) && !(hid5_ & (write ? kHid5Stores : kHid5Loads))) {
        DataMemo& m = (write ? storeMemo_ : loadMemo_)[(ea >> kPageShift) & (kDataMemos - 1)];
        const bool held =
            m.page == ea >> kPageShift && m.generation == dataMemoGeneration_ && m.tlbStamp == utlbStamps_[m.set];
        // a store into the running block's page goes the whole way, for its check
        if ((held || dataMemoFor(ea, write, m)) && !(write && m.physical == (fastPhysical_ & ~kPageOffset))) {
            if (m.utlb) utlbReplace_[m.set] = m.replace;  // translatePage's hit
            accessWim_ = m.wim;
            const uint32_t offset = ea & kPageOffset;
            const uint32_t physical = m.physical | offset;
            uint8_t* p = m.host + offset;
            if (write) {
                const uint32_t v = bytes == 4 ? r_[d] : r_[d] & ((1u << (8 * bytes)) - 1);
                bool changed = false;
                for (unsigned i = 0; i < bytes; ++i) changed = changed || p[i] != uint8_t(v >> (8 * (bytes - 1 - i)));
                if (changed && idleRecording()) idleNoteWrite(physical, bytes, p);
                for (unsigned i = 0; i < bytes; ++i) p[i] = uint8_t(v >> (8 * (bytes - 1 - i)));
                fastStoreAt_ = physical;
                notePageWrite(physical);
                if (update) r_[a] = ea;
            } else {
                lastPhysical_ = physical;
                uint32_t v = 0;
                for (unsigned i = 0; i < bytes; ++i) v = v << 8 | p[i];
                if (sign) v = uint32_t(int32_t(int16_t(v)));
                r_[d] = v;
                if (update) r_[a] = ea;
            }
            return 0;
        }
    }
    // the whole way: the words before it and it counted, then taken back if the block goes on
    const unsigned pending = (info >> Ppc601Jit::kInfoPendingShift) & 0xFFu;
    const uint32_t status = fastCall(w, info);
    if (status == 0) fastUncount(pending + 1);
    return status;
}

// a branch: step()'s work, less what a branch cannot change. it raises nothing and touches
// no memory, msr or interrupt, so after it only the batch's end and its target are asked
uint32_t Ppc601::fastBranch(uint32_t w, uint32_t info) {
    const unsigned pending = (info >> Ppc601Jit::kInfoPendingShift) & 0xFFu;
    const unsigned index = (info >> Ppc601Jit::kInfoIndexShift) & 0xFFu;
    const uint8_t run = uint8_t(info >> Ppc601Jit::kInfoOwnShift);
    fastCount(pending + 1);  // the branch's own clock among them
    pc_ = fastPc_ + 4 * index;
    word_ = w;
    nextPc_ = pc_ + 4;
    accessWim_ = fetchPageWim_;
    breakpointChecked_ = false;
    floatEnabled_ = 0;
    kRuns[run](*this, w);
    pc_ = nextPc_;
    if (timing_.clock >= jitUntil_) {
        if (idleOn_) ++idle_.countdown;  // the word ends the batch uncounted
        return kJitStop;
    }
    return pc_ != fastPc_ + 4 * (index + 1) ? kFastNext : 0;
}

// the inline words after the block's last call, counted; pc after the last word
uint32_t Ppc601::fastEnd(uint32_t info) {
    const unsigned pending = (info >> Ppc601Jit::kInfoPendingShift) & 0xFFu;
    const unsigned count = (info >> Ppc601Jit::kInfoIndexShift) & 0xFFu;
    fastCount(pending);
    pc_ = nextPc_ = fastPc_ + 4 * count;
    // as step() leaves them after the last word: it, and its fetch's wim or its access's
    word_ = fastLastWord_;
    if (!(info & Ppc601Jit::kEndAfterMemory)) accessWim_ = fetchPageWim_;
    if (timing_.clock >= jitUntil_) {
        if (idleOn_) ++idle_.countdown;  // the last word ends the batch uncounted
        return kJitStop;
    }
    return Ppc601Jit::kEnded;
}

}  // namespace happymac
