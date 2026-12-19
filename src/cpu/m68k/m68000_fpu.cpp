// m68000_fpu.cpp - the coprocessor interface and fsave/frestore
// references: MC68881/MC68882 User's Manual sec. 4, 6; MC68020 User's Manual

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/machines/machine.hpp"

#include "m68000_internal.hpp"
#include "fpu_exact.hpp"

namespace happymac {

namespace {

// the frame's first long word: format word, reserved
constexpr unsigned kFrameHeaderBytes = 4;

// fpsr and fpcr bits (figures 2-3, 2-5)
constexpr uint32_t kBsun = 1u << 15;
constexpr uint32_t kAexcIop = 1u << 7;
constexpr uint32_t kExcByte = 0xFF00u;

// BIU flags (figure 6-6): bit 27 low while an exception is pending
constexpr uint32_t kBiuIdle = 0xFF0FFFFFu;
constexpr uint32_t kBiuNoExceptionPending = 1u << 27;

// --- execution times (sec. 8.5) ---
// table 8-3's tail, register source: the clocks the fpu runs on after
// releasing the processor; 0 where the table gives none
constexpr uint16_t kTailClocks[0x3B] = {
    0,   37,  669, 37,  89,  0,   553, 0,     // FMOVE FINT FSINH FINTRZ FSQRT - FLOGNP1 -
    527, 643, 385, 0,   563, 675, 373, 455,   // FETOXM1 FTANH FATAN - FASIN FATANH FSIN FTAN
    479, 549, 549, 0,   507, 563, 563, 0,     // FETOX FTWOTOX FTENTOX - FLOGN FLOG10 FLOG2 -
    17,  589, 17,  0,   607, 373, 27,  13,    // FABS FCOSH FNEG - FACOS FCOS FGETEXP FGETMAN
    87,  54,  35,  55,  53,  84,  25,  43,    // FDIV FMOD FADD FMUL FSGLDIV FREM FSCALE FSGLMUL
    35,  0,   0,   0,   0,   0,   0,   0,     // FSUB
    433, 433, 433, 433, 433, 433, 433, 433,   // FSINCOS
    17,  0,   15,                             // FCMP - FTST
};

// table 8-3, a memory source adds to the register source's tail:
// integer 11 (monadic) or 19 (dyadic); single, double, extended 3;
// packed 794 or 792
unsigned memorySourceTail(unsigned format, bool dyadic) {
    switch (format) {
        case 0u: case 4u: case 6u: return dyadic ? 19u : 11u;   // L W B
        case 3u: case 7u: return dyadic ? 792u : 794u;           // P
        default: return 3u;                                      // S X D
    }
}

bool dyadic(unsigned opmode) {
    return (opmode >= 0x20u && opmode <= 0x28u) || opmode == 0x38u;
}

// remainder, transcendental functions and BCD conversions have a
// middle phase that FSAVE may suspend (6.4.3.4)
bool hasMiddlePhase(unsigned opmode, unsigned format) {
    if (format == 3u || format == 7u) return true;
    if (opmode == 0x21u || opmode == 0x25u) return true;     // FMOD FREM
    if (opmode >= 0x30u && opmode <= 0x37u) return true;     // FSINCOS
    switch (opmode) {
        case 0x02: case 0x06: case 0x08: case 0x09: case 0x0A: case 0x0C:
        case 0x0D: case 0x0E: case 0x0F: case 0x10: case 0x11: case 0x12:
        case 0x14: case 0x15: case 0x16: case 0x19: case 0x1C: case 0x1D:
            return true;
        default:
            return false;
    }
}

// FMOD and FREM: 70 clocks for each further 64 bits of exponent
// difference, INT((1 + dest exp - source exp) / 64) (table 8-14)
unsigned remainderClocks(const Mc68881::Extended& source,
                         const Mc68881::Extended& destination) {
    const int s = source.signExponent & 0x7FFF;
    const int d = destination.signExponent & 0x7FFF;
    // normalized operands only; the rest take the table's fixed times
    if (s == 0 || d == 0 || s == 0x7FFF || d == 0x7FFF) return 0;
    const int steps = (1 + d - s) / 64;
    return steps > 0 ? 70u * unsigned(steps) : 0u;
}

// table 8-8: a busy frame's save time; with less left to run, the
// part finishes and saves an idle frame instead (6.4.3.5)
constexpr unsigned kBusySaveClocks881 = 289;
constexpr unsigned kBusySaveClocks882 = 337;

// the busy frame's contents are the part's own (6.4.2.3); this one holds
// the clocks still to run and the result it will write
constexpr unsigned kBusyRemaining = 4, kBusyFlags = 8, kBusyFpsr = 12,
                   kBusyOperand = 16, kBusyRegisters = 28;

}  // namespace

uint64_t M68000::coprocessorClock() {
    const Tick ticks = machine_.busClockTicks();
    return uint64_t(machine_.scheduler().now() / (ticks ? ticks : 1));
}

void M68000::waitForCoprocessor() {
    Mc68881::Completion& c = fpu_->completion();
    if (!c.active) return;
    // the response CIR's null primitive until the part is done (5.1.1.2)
    const uint64_t now = coprocessorClock();
    if (c.doneAt > now) coprocessorWaitClocks_ += unsigned(c.doneAt - now);
    fpu_->complete();
}

unsigned M68000::holdCoprocessorResult(const Mc68881::Completion& before,
                                       unsigned opmode, unsigned sourceFormat,
                                       unsigned destination,
                                       const Mc68881::Extended& source,
                                       const Mc68881::Extended& destinationBefore,
                                       unsigned cycles) {
    if (fpu_->variant() == Mc68881::Variant::Mc68040 || opmode >= 0x3Bu)
        return cycles;
    const bool fromMemory = sourceFormat < 8u;
    unsigned tail = kTailClocks[opmode];
    if (tail == 0u) return cycles;
    if (fromMemory) tail += memorySourceTail(sourceFormat, dyadic(opmode));
    if (opmode == 0x21u || opmode == 0x25u)
        tail += remainderClocks(source, destinationBefore);

    // the result as the part will write it
    Mc68881::Completion& c = fpu_->completion();
    c.active = true;
    c.middlePhase = hasMiddlePhase(opmode, fromMemory ? sourceFormat : 8u);
    c.doneAt = coprocessorClock() + cycles + tail;
    c.writes = 0;
    if (opmode != 0x38u && opmode != 0x3Au) c.writes |= uint8_t(1u << destination);
    if (opmode >= 0x30u && opmode <= 0x37u) c.writes |= uint8_t(1u << (opmode & 7u));
    c.fp = fpu_->dataRegisters();
    c.fpsr = fpu_->statusRegister();
    c.pendingVector = fpu_->pendingVector();
    c.exceptionalOperand = fpu_->exceptionalOperand();

    // and the programmer's model as it stands until then
    fpu_->dataRegisters() = before.fp;
    fpu_->setStatusRegister(before.fpsr);
    fpu_->setPendingVector(before.pendingVector);
    fpu_->setExceptionalOperand(before.exceptionalOperand);
    return cycles;
}

bool M68000::reportBsun(bool unordered) {
    // set or cleared; the others untouched; iop accrues (FBcc, sec. 4)
    uint32_t fpsr = fpu_->statusRegister() & ~kBsun;
    if (unordered) fpsr |= kBsun | kAexcIop;
    fpu_->setStatusRegister(fpsr);
    return unordered && (fpu_->controlRegister() & kBsun) != 0u;
}

unsigned M68000::executeLineF(uint16_t opcode) {
    // F-line: bits 11-9 the coprocessor, 8-6 the type
    const unsigned cpid = (opcode >> 9) & 7u;
    const unsigned type = (opcode >> 6) & 7u;

    // an absent coprocessor: the line F exception
    // the 68030's own mmu answers coprocessor 0 (MC68030UM 9.8)
    if (cpid == 0u && mmu_) return executeMmu(opcode);
    // a 68020's MC68851 is coprocessor 0 too (MC68851UM 9.1)
    if (cpid == 0u && pmmu_) return executePmmu(opcode);
    if (cpid != 1u || fpu_ == nullptr)
        return raiseException(vec::kLineF, true);

    // the general and conditional instructions wait for one still
    // executing; its exception is then pending (5.1.1.2)
    if (type <= 3u) waitForCoprocessor();

    // a pending exception preempts the next instruction, not fsave or
    // frestore; the 68881 clears it on the acknowledge, the 68882 keeps it
    // until a frame restores it cleared (6.1, 6.2)
    if (type <= 3u && fpu_->pendingVector() != 0u) {
        const uint8_t vector = fpu_->pendingVector();
        if (fpu_->variant() == Mc68881::Variant::Mc68881)
            fpu_->setPendingVector(0);
        return raiseException(vector, true);
    }

    switch (type) {
        case 0u:     // cpGEN: FMOVE, FMOVEM, FMOVECR and the arithmetic
            return executeCoprocessorGeneral(opcode);

        case 1u:     // FScc, FDBcc, FTRAPcc
            return executeCoprocessorConditional(opcode);

        case 2u:     // FBcc with a 16-bit displacement
        case 3u: {   // FBcc with a 32-bit displacement
            // predicate in the low six bits; FNOP is FBF with zero
            const unsigned predicate = opcode & 0x3Fu;
            const uint32_t base = s_.pc;
            int32_t displacement = 0;
            if (type == 2u)
                displacement = static_cast<int16_t>(fetchWord());
            else
                displacement = static_cast<int32_t>(fetchLong());
            if (faulted()) return 0;

            bool signalsUnordered = false;
            const bool taken = fpu_->evaluate(predicate, signalsUnordered);
            fpu_->markExecuted();
            if (reportBsun(signalsUnordered))
                return raiseException(kBsunVector, true);
            if (taken) jumpTo(static_cast<uint32_t>(base + displacement));
            return 7;
        }

        case 4u:     // FSAVE
        case 5u: {   // FRESTORE
            // FSAVE and FRESTORE are privileged (4.5)
            if ((s_.sr & 0x2000u) == 0u)
                return raiseException(vec::kPrivilegeViolation, true);
            return (type == 4u) ? saveCoprocessorState(opcode)
                                : restoreCoprocessorState(opcode);
        }

        default: {
            // types 6 and 7: undefined; the command word is consumed
            const uint16_t command = fetchWord();
            if (faulted()) return 0;
            ++unexecutedCp_[(uint32_t(opcode) << 16) | command];
            return 0;
        }
    }
}

bool M68000::coprocessorFrameAddress(uint16_t opcode, unsigned bytes,
                                     bool predecrement, Address& address) {
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    if (mode == 4u && predecrement) {
        address = static_cast<uint32_t>(s_.a[reg] - bytes);
        s_.a[reg] = address;
        return true;
    }
    if (mode == 3u && !predecrement) {
        address = s_.a[reg];
        return true;
    }
    const Operand op = resolve(mode, reg, Size::Long);
    if (op.mode == EaMode::DataRegister || op.mode == EaMode::AddressRegister ||
        op.mode == EaMode::Immediate || op.mode == EaMode::Invalid ||
        op.mode == EaMode::PostIncrement || op.mode == EaMode::PreDecrement)
        return false;
    address = op.address;
    return true;
}

unsigned M68000::saveCoprocessorState(uint16_t opcode) {
    // an instruction in its middle phase, with more to run than a busy
    // save takes, is suspended in a busy frame; otherwise the part
    // finishes it first and saves idle (6.4.3)
    Mc68881::Completion& running = fpu_->completion();
    if (running.active) {
        const uint64_t now = coprocessorClock();
        const uint64_t left = running.doneAt > now ? running.doneAt - now : 0u;
        const unsigned busySave = fpu_->variant() == Mc68881::Variant::Mc68882
                                      ? kBusySaveClocks882 : kBusySaveClocks881;
        if (running.middlePhase && left > busySave)
            return saveBusyState(opcode, unsigned(left));
        waitForCoprocessor();
    }

    // format word: version, then size (6.4.2); null or idle
    const bool idle = fpu_->phase() == Mc68881::Phase::Idle;
    const unsigned stateBytes = idle ? unsigned(fpu_->idleStateBytes()) : 0u;
    const unsigned frameBytes = kFrameHeaderBytes + stateBytes;

    Address address = 0;
    if (!coprocessorFrameAddress(opcode, frameBytes, true, address))
        return raiseException(vec::kIllegalInstruction, true);
    if (faulted()) return 0;

    const uint16_t format =
        idle ? static_cast<uint16_t>((uint16_t(Mc68881::kVersion) << 8) |
                                     fpu_->idleStateBytes())
             : Mc68881::kNullFormatWord;
    writeMemory(address, Size::Word, format);
    // the reserved word: zero
    writeMemory(address + 2, Size::Word, 0);
    if (faulted()) return 0;

    if (idle) {
        // the idle frame, figure 6-4: 24 bytes; reserved word $FFFF
        writeMemory(address + 4, Size::Word, 0);  // command/condition
        writeMemory(address + 6, Size::Word, 0xFFFF);    // reserved
        // the 68882 adds 32 bytes of internal registers, zero
        Address rest = address + 8;
        if (fpu_->variant() == Mc68881::Variant::Mc68882) {
            for (unsigned i = 0; i < 32; i += 4)
                writeMemory(address + 8 + i, Size::Long, 0);
            rest += 32;
        }
        const Mc68881::Extended& e = fpu_->exceptionalOperand();
        writeMemory(rest, Size::Long, (uint32_t(e.signExponent) << 16) | e.reserved);
        writeMemory(rest + 4, Size::Long, uint32_t(e.mantissa >> 32));
        writeMemory(rest + 8, Size::Long, uint32_t(e.mantissa));
        writeMemory(rest + 12, Size::Long, 0);           // operand register
        // BIU flags, figure 6-6: no operand valid; bit 27 low if pending
        const bool pending = fpu_->pendingVector() != 0u;
        writeMemory(rest + 16, Size::Long,
                    pending ? kBiuIdle & ~kBiuNoExceptionPending : kBiuIdle);
    }
    if (faulted()) return 0;

    // after FSAVE the part is idle, its exception in the frame (6.4.2.2)
    if (idle) {
        fpu_->markExecuted();
        fpu_->setPendingVector(0);
    }
    return 20;
}

unsigned M68000::saveBusyState(uint16_t opcode, unsigned left) {
    const unsigned frameBytes = kFrameHeaderBytes + fpu_->busyStateBytes();
    Address address = 0;
    if (!coprocessorFrameAddress(opcode, frameBytes, true, address))
        return raiseException(vec::kIllegalInstruction, true);
    if (faulted()) return 0;

    const Mc68881::Completion& c = fpu_->completion();
    writeMemory(address, Size::Word,
                (uint16_t(Mc68881::kVersion) << 8) | fpu_->busyStateBytes());
    writeMemory(address + 2, Size::Word, 0);
    for (unsigned i = kFrameHeaderBytes; i < frameBytes; i += 4)
        writeMemory(address + i, Size::Long, 0);
    writeMemory(address + kBusyRemaining, Size::Long, left);
    writeMemory(address + kBusyFlags, Size::Long,
                (uint32_t(c.writes) << 24) | (uint32_t(c.pendingVector) << 16) |
                    (c.middlePhase ? 1u : 0u));
    writeMemory(address + kBusyFpsr, Size::Long, c.fpsr);
    auto putExtended = [&](Address at, const Mc68881::Extended& e) {
        writeMemory(at, Size::Long, (uint32_t(e.signExponent) << 16) | e.reserved);
        writeMemory(at + 4, Size::Long, uint32_t(e.mantissa >> 32));
        writeMemory(at + 8, Size::Long, uint32_t(e.mantissa));
    };
    putExtended(address + kBusyOperand, c.exceptionalOperand);
    for (unsigned i = 0; i < 8; ++i)
        putExtended(address + kBusyRegisters + 12u * i, c.fp[i]);
    if (faulted()) return 0;

    // after the save the part is idle, the instruction in the frame
    fpu_->completion() = {};
    fpu_->markExecuted();
    return 20;
}

unsigned M68000::restoreCoprocessorState(uint16_t opcode) {
    // a restore aborts whatever the part was executing (6.4.4)
    fpu_->completion() = {};

    // the format word gives the frame's size (4.5)
    Address address = 0;
    if (!coprocessorFrameAddress(opcode, 0, false, address))
        return raiseException(vec::kIllegalInstruction, true);
    if (faulted()) return 0;

    const uint16_t format = static_cast<uint16_t>(readMemory(address, Size::Word));
    if (faulted()) return 0;
    const unsigned version = (format >> 8) & 0xFFu;
    const unsigned size = format & 0xFFu;
    const bool postIncrement = ((opcode >> 3) & 7u) == 3u;
    const unsigned reg = opcode & 7u;

    // a null frame, any version, resets the part (6.4.2.1)
    if (version == 0u) {
        fpu_->reset();
        if (postIncrement)
            s_.a[reg] = static_cast<uint32_t>(address + kFrameHeaderBytes);
        return 20;
    }

    // a wrong version or size: format exception, vector 14
    if (version != Mc68881::kVersion ||
        (size != fpu_->idleStateBytes() && size != fpu_->busyStateBytes()))
        return raiseException(vec::kFormatError, true);

    // a busy frame: the suspended instruction runs on (6.4.2.3)
    if (size == fpu_->busyStateBytes()) {
        auto getExtended = [&](Address at) {
            Mc68881::Extended e;
            const uint32_t first = readMemory(at, Size::Long);
            const uint64_t high = readMemory(at + 4, Size::Long);
            const uint64_t low = readMemory(at + 8, Size::Long);
            e.signExponent = uint16_t(first >> 16);
            e.reserved = uint16_t(first);
            e.mantissa = (high << 32) | low;
            return e;
        };
        Mc68881::Completion c;
        const uint32_t left = readMemory(address + kBusyRemaining, Size::Long);
        const uint32_t flags = readMemory(address + kBusyFlags, Size::Long);
        c.fpsr = readMemory(address + kBusyFpsr, Size::Long);
        c.exceptionalOperand = getExtended(address + kBusyOperand);
        for (unsigned i = 0; i < 8; ++i)
            c.fp[i] = getExtended(address + kBusyRegisters + 12u * i);
        if (faulted()) return 0;
        c.active = true;
        c.writes = uint8_t(flags >> 24);
        c.pendingVector = uint8_t(flags >> 16);
        c.middlePhase = (flags & 1u) != 0u;
        c.doneAt = coprocessorClock() + left;
        fpu_->completion() = c;
        fpu_->markExecuted();
        if (postIncrement)
            s_.a[reg] = static_cast<uint32_t>(address + kFrameHeaderBytes + size);
        return 20;
    }

    // the exceptional operand and BIU flags come back (6.4.2.2);
    // a pending exception's type is EXC and ENABLE together
    const Address rest = address + 8 +
        (fpu_->variant() == Mc68881::Variant::Mc68882 ? 32u : 0u);
    const uint32_t first = readMemory(rest, Size::Long);
    const uint64_t high = readMemory(rest + 4, Size::Long);
    const uint64_t low = readMemory(rest + 8, Size::Long);
    const uint32_t biu = readMemory(rest + 16, Size::Long);
    if (faulted()) return 0;
    Mc68881::Extended e;
    e.signExponent = uint16_t(first >> 16);
    e.reserved = uint16_t(first);
    e.mantissa = (high << 32) | low;
    fpu_->setExceptionalOperand(e);
    const bool pending = (biu & kBiuNoExceptionPending) == 0u;
    fpu_->setPendingVector(pending
        ? mc68881Vector(fpu_->statusRegister() & kExcByte,
                        fpu_->controlRegister() & kExcByte)
        : 0u);

    if (postIncrement)
        s_.a[reg] = static_cast<uint32_t>(address + kFrameHeaderBytes + size);
    fpu_->markExecuted();
    return 20;
}

}  // namespace happymac
