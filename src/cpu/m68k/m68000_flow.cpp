// m68000_flow.cpp - program flow and exception processing
// references: M68000PRM; MC68000 User's Manual sec. 6, 8; MC68020 and MC68030 User's Manuals sec. 6, 8

#include "happymac/cpu/m68k/m68000.hpp"

#include "m68000_internal.hpp"

namespace happymac {

using namespace m68k;

// --- stack ---

void M68000::pushWord(uint16_t v) {
    s_.a[7] -= 2;
    writeMemory(s_.a[7], Size::Word, v);
}

void M68000::pushLong(uint32_t v) {
    s_.a[7] -= 4;
    writeMemory(s_.a[7], Size::Long, v);
}

uint16_t M68000::popWord() {
    const uint16_t v = static_cast<uint16_t>(readMemory(s_.a[7], Size::Word));
    s_.a[7] += 2;
    return v;
}

uint32_t M68000::popLong() {
    const uint32_t v = readMemory(s_.a[7], Size::Long);
    s_.a[7] += 4;
    return v;
}

// --- privilege ---

void M68000::changeStacks(uint16_t from, uint16_t to) {
    // A7 follows S and M; swap it into its slot
    const StackKind was = stackSelectedBy(from);
    const StackKind will = stackSelectedBy(to);
    if (was == will) return;
    stackSlot(was) = s_.a[7];
    s_.a[7] = stackSlot(will);
}

uint32_t* M68000::stackRegister(unsigned control) {
    const StackKind active = stackSelectedBy(s_.sr);
    switch (control) {
        case 0x800: return active == StackKind::User ? &s_.a[7] : &s_.usp;
        case 0x803: return active == StackKind::Master ? &s_.a[7] : &s_.msp;
        case 0x804: return active == StackKind::Interrupt ? &s_.a[7] : &s_.ssp;
        default: return nullptr;
    }
}

void M68000::enterSupervisor() {
    // exceptions set S and leave M (MC68020UM 6.2)
    if (!supervisor()) {
        const uint16_t next = static_cast<uint16_t>(s_.sr | sr::kSupervisor);
        changeStacks(s_.sr, next);
        s_.sr = next;
    }
}

void M68000::setStatusRegister(uint16_t value) {
    // unimplemented status bits read back as zero
    value &= statusMask();
    changeStacks(s_.sr, value);
    s_.sr = value;
}

// --- exceptions ---

unsigned M68000::mc68030ExceptionCycles(uint8_t vector, bool longFrame) const {
    // MC68030UM 11.6.17-18, instruction-cache case; no master stack row
    switch (vector) {
        case vec::kBusError:
            return longFrame ? 62u : 36u;      // bus cycle fault long / short
        case vec::kTrace: return 22;
        case vec::kIllegalInstruction:
        case vec::kLineA:
        case vec::kLineF:
        case vec::kPrivilegeViolation:
            return 18;
        default: break;
    }
    if (vector >= 32 && vector < 48) return 18;          // TRAP #n
    if (vector >= vec::kAutovectorBase + 1 && vector < vec::kAutovectorBase + 8)
        return 23;                                        // interrupt (I-stack)
    // CHK, TRAPV, zero divide: timed with their instruction
    return 0;
}

unsigned M68000::raiseFormatTwo(uint8_t vector) {
    // format $2: next pc and the faulting instruction's (figure 8-7)
    if (!mc68020Family()) return raiseException(vector);
    ++exceptions_[vector];
    if (exceptionObserver_) exceptionObserver_(vector, s_.pc, 0);
    exceptionTaken_ = true;
    previousTail_ = 0;
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    pushLong(s_.instructionStart);
    pushWord(static_cast<uint16_t>(0x2000u |
                                   (static_cast<uint16_t>(vector) * 4u)));
    pushLong(s_.pc);
    pushWord(savedSr);
    jumpTo(readMemory(vectorAddress(vector), Size::Long));
    if (model_ == Model::Mc68030) {
        const unsigned t = mc68030ExceptionCycles(vector);
        if (t != 0) return t;
    }
    return kTrapCycles;
}

unsigned M68000::raiseCoprocessorMidInstruction(uint8_t vector, Address ea) {
    // scan pc, the f-line word's address and image, the destination's
    // address (MC68020UM figure 7-43; MC68881UM figure 7-16)
    ++exceptions_[vector];
    if (exceptionObserver_) exceptionObserver_(vector, s_.pc, 0);
    exceptionTaken_ = true;
    previousTail_ = 0;
    const uint16_t savedSr = s_.sr;
    const uint16_t operation = s_.instructionRegister;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    pushLong(ea);                                   // $10 effective address
    pushWord(operation);                            // $0E operation word
    pushWord(0);                                    // $0C internal register
    pushLong(s_.instructionStart);                  // $08 program counter
    pushWord(static_cast<uint16_t>(0x9000u | (static_cast<uint16_t>(vector) * 4u)));
    pushLong(s_.pc);                                // $02 scan pc
    pushWord(savedSr);
    jumpTo(readMemory(vectorAddress(vector), Size::Long));
    if (model_ == Model::Mc68030) {
        const unsigned t = mc68030ExceptionCycles(vector);
        if (t != 0) return t;
    }
    return kTrapCycles;
}

unsigned M68000::raiseException(uint8_t vector, bool atFaultingInstruction) {
    // 68000 group 1 and 2: pc and sr only (6.2.4)
    ++exceptions_[vector];
    if (exceptionObserver_) exceptionObserver_(vector, s_.pc, 0);
    exceptionTaken_ = true;
    previousTail_ = 0;
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);

    // from the 68010: a format/vector word, offset = vector * 4
    if (model_ != Model::Mc68000)
        pushWord(static_cast<uint16_t>(static_cast<uint16_t>(vector) * 4u));

    pushLong(atFaultingInstruction ? s_.instructionStart : s_.pc);
    pushWord(savedSr);

    jumpTo(readMemory(vectorAddress(vector), Size::Long));
    if (model_ == Model::Mc68030) {
        const unsigned t = mc68030ExceptionCycles(vector);
        if (t != 0) return t;
    }
    return kTrapCycles;  // table 8-14: 34 for trap, illegal, privilege, trace
}

// the 68020 long bus fault frame, format $B, 46 words
// the handler's fields are real; pipeline state is zero
// the pc is the faulting instruction's, rerun by RTE
unsigned M68000::stackLongBusFault(Address faultAddress) {
    const unsigned size = s_.busErrorSize;
    const uint32_t pc = preInstruction_.pc;
    const uint16_t savedSr = preInstruction_.sr;
    s_.d = preInstruction_.d;
    s_.a = preInstruction_.a;
    s_.sr = savedSr;

    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    s_.busError = false;

    // pushed top down, 92 bytes
    for (unsigned i = 0; i < 18; ++i) pushWord(0);  // $38 internal registers
    pushWord(0);                                    // $36 version number
    for (unsigned i = 0; i < 3; ++i) pushWord(0);   // $30 internal registers
    pushLong(0);                                    // $2C data input buffer
    pushLong(0);                                    // $28 internal registers
    pushLong(0);                                    // $24 stage B address
    for (unsigned i = 0; i < 4; ++i) pushWord(0);   // $1C internal registers
    // a faulted write's operand (table 6-5)
    pushLong(s_.busErrorRead ? 0u : s_.busErrorData);   // $18 data output buffer
    pushLong(0);                                    // $14 internal registers
    pushLong(faultAddress);                         // $10 data cycle fault
    pushWord(0);                                    // $0E pipe stage B
    pushWord(0);                                    // $0C pipe stage C

    // special status word: DF, RW, size (table 5-6), function code
    uint16_t ssw = 0x0100u;
    if (s_.busErrorRead) ssw |= 0x0040u;
    ssw |= static_cast<uint16_t>((size == 1 ? 1u : size == 2 ? 2u : 0u) << 4);
    ssw |= static_cast<uint16_t>(s_.busErrorFunctionCode & 7u);  // the cycle's own function code
    pushWord(ssw);                                  // $0A special status word

    pushWord(0);                                    // $08 internal register
    pushWord(static_cast<uint16_t>(0xB000u |
                                   (uint16_t(vec::kBusError) * 4u)));
    pushLong(pc);
    pushWord(savedSr);

    const uint32_t handler = readMemory(vectorAddress(vec::kBusError), Size::Long);
    // a fault while stacking is a double bus fault (7.5.4)
    if (s_.busError) s_.halted = true;
    if (s_.halted) return 0;
    jumpTo(handler);
    previousTail_ = 0;
    if (model_ == Model::Mc68030) return mc68030ExceptionCycles(vec::kBusError, true);
    return kTrapCycles;
}

unsigned M68000::raiseBusError(Address faultAddress, bool read,
                               bool instruction) {
    // the 68040 stacks its own frame (M68040UM 8.4.6)
    if (model_ == Model::Mc68040) return stackAccessError040();
    ++exceptions_[vec::kBusError];
    if (exceptionObserver_) exceptionObserver_(vec::kBusError, s_.pc, faultAddress);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);

    // cleared first: a fault while stacking is a double fault
    s_.busError = false;

    // a 68020 fault stacks the long frame, read or write (6.2.2)
    // the ii rom's handler writes the data input buffer at $2C
    if (mc68020Family()) return stackLongBusFault(faultAddress);

    if (model_ == Model::Mc68000) {
        pushLong(s_.pc);
        pushWord(savedSr);
        pushWord(s_.instructionRegister);
        pushLong(faultAddress);
        uint16_t flags = 0;
        if (read) flags |= 1u << 4;
        // the function code captured when the cycle faulted
        (void)instruction;
        flags |= static_cast<uint16_t>(s_.busErrorFunctionCode & 7u);
        pushWord(flags);
    } else {
        // format $A, sixteen words (MC68020UM 6.4.2); pushed in reverse
        pushLong(0);                       // $1C internal registers
        pushLong(0);                       // $18 data output buffer
        pushLong(0);                       // $14 internal registers
        pushLong(faultAddress);            // $10 data cycle fault address
        pushWord(0);                       // $0E instruction pipe stage B
        pushWord(0);                       // $0C instruction pipe stage C

        // ssw: bit 8 DF, bit 6 RW, bits 5-4 size, 2-0 fc
        uint16_t ssw = 0x0100u;  // DF: a data cycle faulted
        if (read) ssw |= 0x0040u;          // RW
        ssw |= static_cast<uint16_t>(s_.busErrorFunctionCode & 7u);
        pushWord(ssw);                     // $0A special status word

        pushWord(0);                       // $08 internal register
        pushWord(static_cast<uint16_t>(0xA000u |
                                       (uint16_t(vec::kBusError) * 4u)));
        pushLong(s_.pc);
        pushWord(savedSr);
    }

    const uint32_t handler = readMemory(vectorAddress(vec::kBusError), Size::Long);
    if (s_.busError) s_.halted = true;
    if (s_.halted) return 0;
    jumpTo(handler);
    previousTail_ = 0;
    if (model_ == Model::Mc68030) return mc68030ExceptionCycles(vec::kBusError, false);
    return kTrapCycles;
}

unsigned M68000::raiseAddressError(Address accessAddress, bool read,
                                   bool instruction) {
    if (exceptionObserver_)
        exceptionObserver_(vec::kAddressError, s_.pc, accessAddress);
    // MC68000UM figure 6-7, pushed in reverse
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);

    // cleared first: a fault here is a double bus fault
    s_.addressError = false;
    s_.busError = false;

    pushLong(s_.pc);
    pushWord(savedSr);
    pushWord(s_.instructionRegister);
    pushLong(accessAddress);

    // bits 15-5 are undefined; left zero
    uint16_t flags = 0;
    if (read) flags |= 1u << 4;

    // I/N is always 0 here (6.3.9.1); fc says program or data
    // fc from the sr as it was at the access
    const bool wasSupervisor = (savedSr & sr::kSupervisor) != 0;
    const uint16_t functionCode =
        wasSupervisor ? (instruction ? 6u : 5u) : (instruction ? 2u : 1u);
    flags |= functionCode;
    pushWord(flags);

    if (s_.addressError || s_.busError) {
        // a fault during group 0 processing halts (6.3.9.1)
        s_.halted = true;
        return 0;
    }

    jumpTo(readMemory(vectorAddress(vec::kAddressError), Size::Long));
    return kAddressErrorCycles;  // table 8-14: 50
}

// --- conditional tests ---

bool M68000::testCondition(unsigned condition) const {
    // M68000PRM table 3-19, read from its complementary pairs
    const bool n = (s_.sr & sr::kNegative) != 0;
    const bool z = (s_.sr & sr::kZero) != 0;
    const bool v = (s_.sr & sr::kOverflow) != 0;
    const bool c = (s_.sr & sr::kCarry) != 0;

    switch (condition & 0xFu) {
        case 0x0: return true;              // T
        case 0x1: return false;             // F
        case 0x2: return !c && !z;          // HI
        case 0x3: return c || z;            // LS
        case 0x4: return !c;                // CC (HS)
        case 0x5: return c;                 // CS (LO)
        case 0x6: return !z;                // NE
        case 0x7: return z;                 // EQ
        case 0x8: return !v;                // VC
        case 0x9: return v;                 // VS
        case 0xA: return !n;                // PL
        case 0xB: return n;                 // MI
        case 0xC: return n == v;            // GE
        case 0xD: return n != v;            // LT
        case 0xE: return (n == v) && !z;    // GT
        case 0xF: return z || (n != v);     // LE
    }
    return false;
}

// --- bcc / bra / bsr (line 6) ---

unsigned M68000::executeBranch(uint16_t opcode) {
    const unsigned condition = (opcode >> 8) & 0xFu;
    const int8_t byteDisplacement = static_cast<int8_t>(opcode & 0xFFu);

    // relative to the extension word's address
    const Address base = s_.pc;
    bool wordForm = false;
    int32_t displacement;

    if (byteDisplacement == 0) {
        wordForm = true;
        displacement = static_cast<int16_t>(fetchWord());
    } else if (static_cast<uint8_t>(byteDisplacement) == 0xFF &&
               mc68020Family()) {
        // $FF: a 32-bit displacement follows (68020 on)
        // older parts: -1, an odd target, an address error
        displacement = static_cast<int32_t>(fetchLong());
    } else {
        displacement = byteDisplacement;
    }
    if (faulted()) return 0;

    // condition 0 is BRA, 1 is BSR
    if (condition == 0) {
        jumpTo(base + static_cast<uint32_t>(displacement));
        return 10;  // table 8-9, BRA
    }
    if (condition == 1) {
        pushLong(s_.pc);
        if (faulted()) return 0;
        jumpTo(base + static_cast<uint32_t>(displacement));
        return 18;  // table 8-9, BSR
    }

    if (testCondition(condition)) {
        jumpTo(base + static_cast<uint32_t>(displacement));
        return 10;  // table 8-9, taken
    }
    // 68040: an odd untaken branch still faults (8.2.2)
    if (model_ == Model::Mc68040 && (displacement & 1) != 0 && !s_.addressError) {
        s_.addressError = true;
        s_.addressErrorAddress = base + static_cast<uint32_t>(displacement);
    }
    // table 8-9: not taken 8, or 12 with a word displacement
    return wordForm ? 12u : 8u;
}

// --- dbcc / scc (line 5) ---

unsigned M68000::executeDbccScc(uint16_t opcode) {
    const unsigned condition = (opcode >> 8) & 0xFu;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    if (eaMode == 1) {
        // DBcc Dn,<label>
        const Address base = s_.pc;
        const int16_t displacement = static_cast<int16_t>(fetchWord());
        if (faulted()) return 0;

        if (testCondition(condition)) return 12;  // table 8-9, cc true

        // decrement the low word; branch unless it was -1
        const uint16_t counter =
            static_cast<uint16_t>((s_.d[eaReg] & 0xFFFFu) - 1u);
        s_.d[eaReg] = (s_.d[eaReg] & 0xFFFF0000u) | counter;
        if (counter == 0xFFFFu) return 14;           // counter expired

        jumpTo(base + static_cast<uint32_t>(displacement));
        return 10;                                   // cc false, not expired
    }

    // Scc <ea>: all ones or all zeroes
    const Operand dst = resolve(eaMode, eaReg, Size::Byte);
    const bool set = testCondition(condition);
    writeOperand(dst, Size::Byte, set ? 0xFFu : 0x00u);
    if (faulted()) return 0;

    // table 8-6: 4 or 6 to a register, 8+ to memory
    if (dst.mode == EaMode::DataRegister) return set ? 6u : 4u;
    return 8 + eaTime(dst.mode, Size::Byte);
}

// --- line 4 ---

// MULU.L and MULS.L; V only for a 32-bit result
unsigned M68000::finishLongMultiply(uint32_t source, unsigned low,
                                    unsigned high, bool isSigned, bool quad) {
    uint64_t product = 0;
    if (isSigned) {
        const int64_t a = static_cast<int32_t>(s_.d[low]);
        const int64_t b = static_cast<int32_t>(source);
        product = static_cast<uint64_t>(a * b);
    } else {
        product = static_cast<uint64_t>(s_.d[low]) *
                  static_cast<uint64_t>(source);
    }
    const uint32_t lowHalf = static_cast<uint32_t>(product);
    const uint32_t highHalf = static_cast<uint32_t>(product >> 32);

    // signed: high half the low's sign; unsigned: zero
    bool overflow = false;
    if (!quad) {
        overflow = isSigned
            ? highHalf != ((lowHalf & 0x80000000u) ? 0xFFFFFFFFu : 0u)
            : highHalf != 0u;
    }

    s_.d[low] = lowHalf;
    if (quad) s_.d[high] = highHalf;

    // N and Z over all 64 bits; C clear; X kept
    uint16_t ccr = 0;
    const bool negative =
        quad ? (highHalf & 0x80000000u) != 0 : (lowHalf & 0x80000000u) != 0;
    const bool zero = quad ? product == 0 : lowHalf == 0;
    if (negative) ccr |= sr::kNegative;
    if (zero) ccr |= sr::kZero;
    if (overflow) ccr |= sr::kOverflow;
    // X is carried across
    s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) |
                                  (s_.sr & sr::kExtend) | ccr);
    return 44;
}

// DIVU.L, DIVUL.L, DIVS.L, DIVSL.L; overflow leaves the operands
unsigned M68000::finishLongDivide(uint32_t source, unsigned quotientReg,
                                  unsigned remainderReg, bool isSigned,
                                  bool quad) {
    if (source == 0) return raiseFormatTwo(vec::kZeroDivide);

    uint16_t ccr = 0;
    if (isSigned) {
        const int64_t dividend =
            quad ? static_cast<int64_t>((uint64_t(s_.d[remainderReg]) << 32) |
                                        s_.d[quotientReg])
                 : static_cast<int64_t>(static_cast<int32_t>(s_.d[quotientReg]));
        const int64_t divisor = static_cast<int32_t>(source);
        // the one division that would trap the host
        if (dividend == INT64_MIN && divisor == -1) {
            s_.sr |= sr::kOverflow;
            return 90;
        }
        const int64_t quotient = dividend / divisor;
        if (quotient > INT32_MAX || quotient < INT32_MIN) {
            s_.sr |= sr::kOverflow;
            return 90;
        }
        const int64_t remainder = dividend % divisor;
        s_.d[quotientReg] = static_cast<uint32_t>(quotient);
        if (remainderReg != quotientReg)
            s_.d[remainderReg] = static_cast<uint32_t>(remainder);
        if (quotient < 0) ccr |= sr::kNegative;
        if (quotient == 0) ccr |= sr::kZero;
    } else {
        const uint64_t dividend =
            quad ? ((uint64_t(s_.d[remainderReg]) << 32) | s_.d[quotientReg])
                 : uint64_t(s_.d[quotientReg]);
        const uint64_t quotient = dividend / source;
        if (quotient > 0xFFFFFFFFull) {
            s_.sr |= sr::kOverflow;
            return 90;
        }
        const uint64_t remainder = dividend % source;
        s_.d[quotientReg] = static_cast<uint32_t>(quotient);
        if (remainderReg != quotientReg)
            s_.d[remainderReg] = static_cast<uint32_t>(remainder);
        if (quotient & 0x80000000ull) ccr |= sr::kNegative;
        if (quotient == 0) ccr |= sr::kZero;
    }

    // V on overflow, C clear, X carried across
    s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) |
                                  (s_.sr & sr::kExtend) | ccr);
    return 90;
}

unsigned M68000::executeLineFour(uint16_t opcode) {
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    // the fixed-pattern instructions first
    switch (opcode) {
        case 0x4E71:   // NOP
            return 4;  // table 8-12
        case 0x4E75: { // RTS
            const uint32_t pc = popLong();
            if (faulted()) return 0;
            jumpTo(pc);
            return 16;  // table 8-12
        }
        case 0x4E74: { // RTD - return and deallocate
            // RTD: 68010 on; on a 68000 it is illegal
            if (!hasControlRegisters())
                return raiseException(vec::kIllegalInstruction, true);
            const int16_t displacement =
                static_cast<int16_t>(fetchWord());
            const uint32_t pc = popLong();
            if (faulted()) return 0;
            s_.a[7] = static_cast<uint32_t>(s_.a[7] +
                                            static_cast<int32_t>(displacement));
            jumpTo(pc);
            return 16;
        }
        case 0x4E77: { // RTR - restores only the condition codes
            const uint16_t ccr = popWord();
            const uint32_t pc = popLong();
            if (faulted()) return 0;
            // only the condition codes; bits 7-5 discarded
            s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) |
                                          (ccr & sr::kCcrMask));
            jumpTo(pc);
            return 20;  // table 8-12
        }
        case 0x4E73: { // RTE - privileged
            if (!supervisor())
                return raiseException(vec::kPrivilegeViolation, true);
            const uint16_t newSr = popWord();
            const uint32_t pc = popLong();
            if (faulted()) return 0;

            // from the 68010 RTE reads the format word
            if (model_ != Model::Mc68000) {
                const uint16_t formatWord = popWord();
                if (faulted()) return 0;
                const unsigned format = (formatWord >> 12) & 0xFu;
                lastRteFormat_ = format;
                if (model_ == Model::Mc68040) {
                    // 68040 formats: $0, $1, $2, $3, $7 (M68040UM 8.4)
                    switch (format) {
                        case 0x0:
                        case 0x1:
                            break;
                        case 0x2:
                        case 0x3:
                            s_.a[7] += 4;
                            break;
                        // the 68LC040 reads its eight-word frame (UM A.5.2)
                        case 0x4:
                            if (fpu_ != nullptr) {
                                s_.a[7] -= 8u;
                                return raiseException(vec::kFormatError, true);
                            }
                            s_.a[7] += 8;
                            break;
                        case 0x7:
                            return returnFromAccessError040(s_.a[7] - 8u,
                                                            newSr, pc);
                        default:
                            s_.a[7] -= 8u;
                            return raiseException(vec::kFormatError, true);
                    }
                    setStatusRegister(newSr);
                    // throwaway frame: take the sr, start again (8.4.2)
                    if (format == 0x1) return executeLineFour(opcode);
                    jumpTo(pc);
                    return 20;
                }
                // format $0 and $1 are fully popped; $2 adds a long
                switch (format) {
                    case 0x0: break;
                    // throwaway: read sr, pop eight, start again (MC68030UM 8.1.13)
                    case 0x1:
                        if (mc68020Family()) {
                            setStatusRegister(newSr);
                            return executeLineFour(opcode);
                        }
                        break;
                    case 0x2: s_.a[7] += 4; break;
                    // format $9: 20 bytes; the coprocessor, having acknowledged,
                    // answers null and the scan pc follows (MC68020UM 6.4.1, 7.4.2)
                    case 0x9:
                        if (!mc68020Family()) return raiseException(14, true);
                        s_.a[7] += 12;
                        break;
                    // format $A: 32 bytes, 8 popped, 24 remain
                    case 0xA: s_.a[7] += 24; break;
                    // format $B: 92 bytes, 84 remain
                    // DF clear: the data input buffer is the result (6.2.2)
                    case 0xB: {
                        const uint32_t frame = s_.a[7] - 8u;
                        const uint16_t ssw = static_cast<uint16_t>(
                            readMemory(frame + 0x0Au, Size::Word));
                        const Address faultAddress =
                            readMemory(frame + 0x10u, Size::Long);
                        const uint32_t buffer =
                            readMemory(frame + 0x2Cu, Size::Long);
                        if (faulted()) return 0;
                        s_.a[7] += 84;

                        const bool rerun = (ssw & 0x0100u) != 0;   // DF
                        const bool wasRead = (ssw & 0x0040u) != 0; // RW
                        if (!rerun && !wasRead) {
                            // DF clear on a write: the handler did it
                            const unsigned code = (ssw >> 4) & 3u;
                            fixup_.address = faultAddress;
                            fixup_.size = code == 1u ? 1u : code == 2u ? 2u : 4u;
                            fixup_.data = 0;
                            fixup_.write = true;
                            fixup_.armed = true;
                            fixupFresh_ = true;
                            ++fixupsArmed_;
                        }
                        if (!rerun && wasRead) {
                            // operands right justified in the buffers (6.2.2)
                            const unsigned code = (ssw >> 4) & 3u;
                            const unsigned size =
                                code == 1u ? 1u : code == 2u ? 2u : 4u;
                            fixup_.address = faultAddress;
                            fixup_.size = size;
                            fixup_.data =
                                size == 1u ? (buffer & 0xFFu)
                                           : size == 2u ? (buffer & 0xFFFFu)
                                                        : buffer;
                            fixup_.write = false;
                            fixup_.armed = true;
                            fixupFresh_ = true;
                            ++fixupsArmed_;
                        }
                        break;
                    }
                    default:
                        // an unknown format: format error, vector 14
                        return raiseException(14, true);
                }
            }

            setStatusRegister(newSr);
            jumpTo(pc);
            return 20;  // table 8-12
        }
        default:
            break;
    }

    // TRAP #n: vectors 32-47
    if ((opcode & 0xFFF0u) == 0x4E40u) {
        const uint8_t vector = static_cast<uint8_t>(32u + (opcode & 0xFu));
        return raiseException(vector);
    }

    // JSR <ea>
    if ((opcode & 0xFFC0u) == 0x4E80u) {
        const Operand target = resolve(eaMode, eaReg, Size::Long);
        const unsigned cycles = lookupTime(kJsrTime, target.mode);
        if (cycles == 0) return 0;                   // not a control address
        pushLong(s_.pc);
        if (faulted()) return 0;
        jumpTo(target.address);
        return cycles;
    }

    // JMP <ea>
    if ((opcode & 0xFFC0u) == 0x4EC0u) {
        const Operand target = resolve(eaMode, eaReg, Size::Long);
        const unsigned cycles = lookupTime(kJmpTime, target.mode);
        if (cycles == 0) return 0;
        jumpTo(target.address);
        return cycles;
    }

    // PEA <ea>: control modes only (M68000PRM); An is BKPT, illegal here
    const bool controlMode = eaMode == 2 || eaMode == 5 || eaMode == 6 || (eaMode == 7 && eaReg <= 3);
    if ((opcode & 0xFFC0u) == 0x4840u && controlMode) {
        const Operand target = resolve(eaMode, eaReg, Size::Long);
        const unsigned cycles = lookupTime(kPeaTime, target.mode);
        if (cycles == 0) return 0;
        pushLong(target.address);
        if (faulted()) return 0;
        return cycles;
    }

    // LEA <ea>,An: control modes only; Dn is EXTB.L
    if ((opcode & 0xF1C0u) == 0x41C0u && eaMode != 0 && eaMode != 1) {
        const unsigned an = (opcode >> 9) & 7u;
        const Operand target = resolve(eaMode, eaReg, Size::Long);
        const unsigned cycles = lookupTime(kLeaTime, target.mode);
        if (cycles == 0) return 0;
        s_.a[an] = target.address;
        return cycles;
    }

    // long multiply and divide: 0100 1100 0x
    // extension: bit 11 signed, bit 10 64-bit
    if ((opcode & 0xFF80u) == 0x4C00u) {
        if (!hasControlRegisters())
            return raiseException(vec::kIllegalInstruction, true);
        const bool divide = (opcode & 0x0040u) != 0;
        const uint16_t ext = fetchWord();
        if (faulted()) return 0;
        const unsigned low = (ext >> 12) & 7u;   // Dl for MUL, Dq for DIV
        const unsigned high = ext & 7u;          // Dh for MUL, Dr for DIV
        const bool isSigned = (ext & 0x0800u) != 0;
        const bool quad = (ext & 0x0400u) != 0;
        const Operand source = resolve(eaMode, eaReg, Size::Long);
        if (source.mode == EaMode::Invalid)
            return raiseException(vec::kIllegalInstruction, true);
        const uint32_t operand = readOperand(source, Size::Long);
        if (faulted()) return 0;

        return divide ? finishLongDivide(operand, low, high, isSigned, quad)
                      : finishLongMultiply(operand, low, high, isSigned, quad);
    }

    // ILLEGAL always traps
    if (opcode == 0x4AFCu)
        return raiseException(vec::kIllegalInstruction, true);

    // anything else in line 4 is illegal (vector 4)
    return raiseException(vec::kIllegalInstruction, true);
}

// --- interrupts ---

bool M68000::interruptPending() const {
    const unsigned level = s_.interruptLevel;
    if (level == 0) return false;
    // level 7 is edge-triggered (MC68000UM 6.3.2)
    if (level == 7) return s_.previousInterruptLevel != 7;
    // masked at or below the current level
    return level > interruptMask();
}

unsigned M68000::takeInterrupt() {
    const unsigned level = s_.interruptLevel;
    s_.previousInterruptLevel = level;
    s_.stopped = false;

    // save sr, supervisor, no trace, mask to the level
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~(sr::kTrace | sr::kIpmMask));
    s_.sr |= static_cast<uint16_t>(level << sr::kIpmShift);

    // acknowledge: A3-A1 carry the level
    BusCycle ack;
    ack.address = 0xFFFFFFF1u | (static_cast<Address>(level) << 1);
    ack.size = 1;
    ack.kind = AccessKind::InterruptAck;
    const Termination how = machine_.access(ack);

    uint8_t vector;
    if (how == Termination::Vpa) {
        // autovectored: vector from the level
        vector = static_cast<uint8_t>(vec::kAutovectorBase + level);
    } else if (how == Termination::Berr) {
        // a bus error: the spurious interrupt vector
        vector = vec::kSpuriousInterrupt;
    } else {
        vector = static_cast<uint8_t>(ack.data & 0xFFu);
    }

    // interrupts are counted with the exceptions
    ++exceptions_[vector];
    if (exceptionObserver_) exceptionObserver_(vector, s_.pc, 0);

    // from the 68010: format $0 and the vector offset
    if (model_ != Model::Mc68000)
        pushWord(static_cast<uint16_t>(static_cast<uint16_t>(vector) * 4u));

    // the pc of the instruction not yet run
    pushLong(s_.pc);
    pushWord(savedSr);
    if (faulted()) return 0;

    // from the master state: a throwaway frame too (MC68030UM 8.1.9)
    if (mc68020Family() && (savedSr & sr::kMaster) != 0) {
        const uint16_t next = static_cast<uint16_t>(s_.sr & ~sr::kMaster);
        changeStacks(s_.sr, next);
        s_.sr = next;
        pushWord(static_cast<uint16_t>(0x1000u | static_cast<uint16_t>(vector) * 4u));
        pushLong(s_.pc);
        pushWord(static_cast<uint16_t>(savedSr | sr::kSupervisor));
        if (faulted()) return 0;
    }

    jumpTo(readMemory(vectorAddress(vector), Size::Long));
    previousTail_ = 0;
    // MC68030UM 11.6.17: 23 clocks
    if (model_ == Model::Mc68030) return 23;
    return kInterruptCycles;  // table 8-14: 44
}

// --- module call and return (MC68020UM 9.7-9.8, MC68851UM 10.2) ---

namespace {

// the module descriptor, figure 9-10: opt, type and access level, then pointers
constexpr unsigned kDescriptorOptShift = 29;
constexpr unsigned kDescriptorTypeShift = 24;
constexpr unsigned kDescriptorLevelShift = 16;
constexpr Address kDescriptorEntry = 0x04;
constexpr Address kDescriptorData = 0x08;
constexpr Address kDescriptorStack = 0x0C;   // blank in the figure; appendix c of MC68851UM
// opt 000: arguments on the stack; 100: through the saved stack pointer
constexpr unsigned kOptArgumentsOnStack = 0u;
constexpr unsigned kOptArgumentPointer = 4u;
constexpr unsigned kTypeNoChange = 0u;
constexpr unsigned kTypeChange = 1u;
constexpr unsigned kTypeMask = 0x1Fu;
// the module stack frame, figure 9-12; the saved sp at +$14 (MC68851UM C.3: sp - $18)
constexpr unsigned kFrameOptShift = 13;
constexpr unsigned kFrameTypeShift = 8;
constexpr Address kFrameBytes = 0x18;
constexpr Address kFrameArguments = 0x04;
constexpr Address kFramePc = 0x0C;
constexpr Address kFrameData = 0x10;
constexpr Address kFrameStack = 0x14;
constexpr Address kFrameDescriptor = 0x08;
// the access level control registers, cpu space type 1 (figure 9-13)
constexpr Address kAlcrCurrentLevel = 0x10000u;
constexpr Address kAlcrAccessStatus = 0x10004u;
constexpr Address kAlcrIncreaseLevel = 0x10008u;
constexpr Address kAlcrDecreaseLevel = 0x1000Cu;
constexpr Address kAlcrDescriptorAddress = 0x10040u;   // one long per function code
// the access status, table 9-6: 0 or above 7 a format error, 4-7 a new stack
constexpr uint32_t kStatusInvalid = 0u;
constexpr uint32_t kStatusStackChange = 4u;
constexpr uint32_t kStatusLast = 7u;
// the module entry word, figure 9-11: d/a and register
constexpr unsigned kEntryRegisterShift = 12;
// 8.2.16, cache case
constexpr unsigned kCallmType0Cycles = 30;
constexpr unsigned kCallmType1Cycles = 50;
constexpr unsigned kCallmNewStackCycles = 57;
constexpr unsigned kCallmCopyCycles = 65;
constexpr unsigned kCallmCopyPerTransfer = 6;
constexpr unsigned kRtmType0Cycles = 19;
constexpr unsigned kRtmType1Cycles = 32;

bool validOptAndType(unsigned opt, unsigned type) {
    return (opt == kOptArgumentsOnStack || opt == kOptArgumentPointer) && type <= kTypeChange;
}

}  // namespace

unsigned M68000::executeCallm(uint16_t opcode) {
    moduleCycles_ = 0;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;
    // control modes only (M68000PRM 4-64)
    const bool control = eaMode == 2u || eaMode == 5u || eaMode == 6u ||
                         (eaMode == 7u && eaReg <= 3u);
    if (!control) return raiseException(vec::kIllegalInstruction, true);
    const unsigned argumentCount = fetchWord() & 0xFFu;
    if (faulted()) return 0;
    const Operand at = resolve(eaMode, eaReg, Size::Long);
    if (faulted()) return 0;
    const Address descriptor = at.address;
    // a pc-relative descriptor is in program space
    const bool pcRelative = eaMode == 7u && (eaReg == 2u || eaReg == 3u);
    const unsigned space = pcRelative ? programSpace() : dataSpace();

    const uint32_t control0 = readMemory(descriptor, Size::Long, space);
    if (faulted()) return 0;
    const unsigned opt = control0 >> kDescriptorOptShift;
    const unsigned type = (control0 >> kDescriptorTypeShift) & kTypeMask;
    if (!validOptAndType(opt, type)) return raiseException(vec::kFormatError, true);

    const Address callerSp = s_.a[7];
    uint32_t savedLevel = 0;
    uint32_t status = 1u;
    if (type == kTypeChange) {
        // the dialog with the access control hardware (MC68851UM figure 10-3)
        // a bus error on any of its cycles is a format error (9.8)
        if (!accessLevelCycle(kAlcrCurrentLevel, true, 1, savedLevel))
            return raiseException(vec::kFormatError, true);
        // the caller must be able to read where its stack points (9.8.1)
        (void)readMemory(callerSp, Size::Long);
        if (faulted()) return 0;
        uint32_t address = descriptor;
        uint32_t level = (control0 >> kDescriptorLevelShift) & 0xFFu;
        if (!accessLevelCycle(kAlcrDescriptorAddress + space * 4u, false, 4, address) ||
            !accessLevelCycle(kAlcrIncreaseLevel, false, 1, level) ||
            !accessLevelCycle(kAlcrAccessStatus, true, 1, status) ||
            status == kStatusInvalid || status > kStatusLast)
            return raiseException(vec::kFormatError, true);
    }
    const bool newStack = status >= kStatusStackChange;

    const uint32_t entry = readMemory(descriptor + kDescriptorEntry, Size::Long, space);
    if (faulted()) return 0;
    const uint32_t data = readMemory(descriptor + kDescriptorData, Size::Long, space);
    if (faulted()) return 0;
    Address sp = callerSp;
    if (newStack) {
        sp = readMemory(descriptor + kDescriptorStack, Size::Long, space);
        if (faulted()) return 0;
    }
    const uint16_t entryWord = static_cast<uint16_t>(readMemory(entry, Size::Word, programSpace()));
    if (faulted()) return 0;

    // the arguments follow the caller to a new stack (9.7.1)
    unsigned transfers = 0;
    if (newStack && opt == kOptArgumentsOnStack) {
        sp -= argumentCount;
        for (unsigned i = 0; i < argumentCount;) {
            const unsigned left = argumentCount - i;
            const Size size = left >= 4u ? Size::Long : left >= 2u ? Size::Word : Size::Byte;
            const uint32_t v = readMemory(callerSp + i, size);
            if (faulted()) return 0;
            writeMemory(sp + i, size, v);
            if (faulted()) return 0;
            i += static_cast<unsigned>(size);
            ++transfers;
        }
    }

    // the module stack frame, six longs
    const unsigned r = entryWord >> kEntryRegisterShift;
    uint32_t& dataRegister = (r & 8u) ? s_.a[r & 7u] : s_.d[r & 7u];
    const uint32_t frameControl = (opt << kFrameOptShift) | (type << kFrameTypeShift) | (savedLevel & 0xFFu);
    sp -= kFrameBytes;
    writeMemory(sp, Size::Long, (frameControl << 16) | (s_.sr & sr::kCcrMask));
    if (faulted()) return 0;
    writeMemory(sp + kFrameArguments, Size::Long, uint32_t(argumentCount) << 16);
    if (faulted()) return 0;
    writeMemory(sp + kFrameDescriptor, Size::Long, descriptor);
    if (faulted()) return 0;
    writeMemory(sp + kFramePc, Size::Long, s_.pc);
    if (faulted()) return 0;
    writeMemory(sp + kFrameData, Size::Long, dataRegister);
    if (faulted()) return 0;
    writeMemory(sp + kFrameStack, Size::Long, callerSp);
    if (faulted()) return 0;

    // the data area pointer, then the stack pointer over it if a7 was named
    dataRegister = data;
    s_.a[7] = sp;
    jumpTo(entry + 2u);

    moduleCycles_ = type == kTypeNoChange ? kCallmType0Cycles
                  : !newStack ? kCallmType1Cycles
                  : opt == kOptArgumentPointer ? kCallmNewStackCycles
                  : kCallmCopyCycles + kCallmCopyPerTransfer * transfers;
    return moduleCycles_;
}

unsigned M68000::executeRtm(uint16_t opcode) {
    moduleCycles_ = 0;
    const Address sp = s_.a[7];
    const uint32_t first = readMemory(sp, Size::Long);
    if (faulted()) return 0;
    const uint32_t frameControl = first >> 16;
    const unsigned opt = frameControl >> kFrameOptShift;
    const unsigned type = (frameControl >> kFrameTypeShift) & kTypeMask;
    if (!validOptAndType(opt, type)) return raiseException(vec::kFormatError, true);
    const uint32_t arguments = readMemory(sp + kFrameArguments, Size::Long) >> 16;
    if (faulted()) return 0;
    const uint32_t pc = readMemory(sp + kFramePc, Size::Long);
    if (faulted()) return 0;
    const uint32_t data = readMemory(sp + kFrameData, Size::Long);
    if (faulted()) return 0;

    Address newSp = sp + kFrameBytes;
    if (type == kTypeChange) {
        newSp = readMemory(sp + kFrameStack, Size::Long);
        if (faulted()) return 0;
        // the saved level back to the hardware (MC68851UM figure 10-5)
        uint32_t level = frameControl & 0xFFu;
        uint32_t status = kStatusInvalid;
        if (!accessLevelCycle(kAlcrDecreaseLevel, false, 1, level) ||
            !accessLevelCycle(kAlcrAccessStatus, true, 1, status) ||
            status == kStatusInvalid || status > kStatusLast)
            return raiseException(vec::kFormatError, true);
    }

    // the condition codes, the pc and the register; a7 named takes the stack
    s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) | (first & sr::kCcrMask));
    const unsigned r = opcode & 0xFu;
    ((r & 8u) ? s_.a[r & 7u] : s_.d[r & 7u]) = data;
    s_.a[7] = newSp + (arguments & 0xFFu);
    jumpTo(pc);
    moduleCycles_ = type == kTypeNoChange ? kRtmType0Cycles : kRtmType1Cycles;
    return moduleCycles_;
}

}  // namespace happymac
