// m68000_pmmu.cpp - the mc68851's instructions on a 68020
// references: MC68851 PMMU User's Manual, 3rd ed. 1988, sec. 6, 9, 11, appendix a; MC68020 User's Manual sec. 7

#include "happymac/cpu/m68k/m68000.hpp"

namespace happymac {
namespace {

// post-instruction exceptions (6.3.2.4, 6.3.2.5)
constexpr uint8_t kPmmuIllegalOperation = 57;
constexpr uint8_t kPmmuAccessLevel = 58;

// worst-case clocks, sec. 11.3.2 and 11.3.3
constexpr unsigned kPmoveToRoot = 108;
constexpr unsigned kPmoveToTc = 155;
constexpr unsigned kPmoveToByteOrAc = 54;
constexpr unsigned kPmoveToBadOrStatus = 156;
constexpr unsigned kPmoveToBac = 84;
constexpr unsigned kPmoveFrom = 70;
constexpr unsigned kPmoveFromBreakpointOrStatus = 40;
constexpr unsigned kPflushAll = 76;
constexpr unsigned kPflushByFc = 108;
constexpr unsigned kPflushByAddress = 86;
constexpr unsigned kPflushRoot = 100;
constexpr unsigned kPload = 110;
constexpr unsigned kPtest = 136;
constexpr unsigned kPvalid = 78;
constexpr unsigned kPbccTaken = 28;
constexpr unsigned kPbccNotTaken = 24;
constexpr unsigned kPdbccTaken = 28;
constexpr unsigned kPdbccNotTaken = 26;
constexpr unsigned kPscc = 29;
constexpr unsigned kPtrapccNotTaken = 28;
constexpr unsigned kPrestoreNull = 22;
constexpr unsigned kPrestoreIdle = 76;
constexpr unsigned kPrestoreMid = 88;
constexpr unsigned kPrestoreBreakpoint = 136;
constexpr unsigned kPsaveIdle = 72;
constexpr unsigned kPsaveBreakpoint = 132;

// state frames, figures 6-10 to 6-13: the format byte, then the length
constexpr unsigned kFrameVersion = 0xC0;
constexpr unsigned kIdleLength = 0x20;
constexpr unsigned kMidLength = 0x28;
constexpr unsigned kBreakpointLength = 0x48;
constexpr unsigned kFrameHeaderBytes = 4;

bool controlAlterable(unsigned mode, unsigned reg) {
    return mode == 2u || mode == 5u || mode == 6u ||
           (mode == 7u && (reg == 0u || reg == 1u));
}

// psr, scc, cal and val share a long in every frame ("cal x val x")
uint32_t statusLong(const Mc68851::Registers& r) {
    return (uint32_t(r.psr) << 16) | (uint32_t(r.scc) << 8) |
           (r.cal & 0xE0u) | ((r.val >> 4) & 0x0Eu);
}

}  // namespace

unsigned M68000::executePmmu(uint16_t opcode) {
    const unsigned type = (opcode >> 6) & 7u;
    switch (type) {
        case 0u:
            return executePmmuGeneral(opcode);
        case 1u:
            return executePmmuConditional(opcode);
        case 2u:
        case 3u: {
            // PBcc.W, PBcc.L: the condition in the opcode
            if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
            const uint32_t base = s_.pc;
            const int32_t displacement = type == 2u
                ? static_cast<int16_t>(fetchWord())
                : static_cast<int32_t>(fetchLong());
            if (faulted()) return 0;
            bool taken = false;
            if (!pmmu_->condition(opcode & 0x3Fu, taken))
                return raiseException(vec::kLineF, true);
            if (taken) {
                jumpTo(static_cast<uint32_t>(base + displacement));
                return kPbccTaken;
            }
            return kPbccNotTaken;
        }
        case 4u:
        case 5u:
            // cpSAVE and cpRESTORE are privileged on the 68020
            if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
            return type == 4u ? savePmmuState(opcode) : restorePmmuState(opcode);
        default:
            return raiseException(vec::kLineF, true);
    }
}

unsigned M68000::executePmmuGeneral(uint16_t opcode) {
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const uint16_t command = fetchWord();
    if (faulted()) return 0;
    // an unrecognised command: f-line emulation (6.3.2.1)
    auto unrecognised = [&] { return raiseException(vec::kLineF, true); };
    // pvalid alone runs in user mode
    const bool pvalid = (command & 0xFC00u) == 0x2800u || (command & 0xFC00u) == 0x2C00u;
    if (!pvalid && !supervisor())
        return raiseException(vec::kPrivilegeViolation, true);
    Mc68851& pmmu = *pmmu_;

    // the fc operand: 1dddd immediate, 01rrr dn, sfc, dfc
    auto functionCode = [&](unsigned field, unsigned& out) {
        if (field & 0x10u) { out = field & 0xFu; return true; }
        if ((field & 0x18u) == 0x08u) { out = s_.d[field & 7u] & 0xFu; return true; }
        if (field == 0u) { out = s_.sfc & 7u; return true; }
        if (field == 1u) { out = s_.dfc & 7u; return true; }
        return false;
    };
    // the address the ea names, not an operand there
    auto effectiveAddress = [&](Address& out) {
        const Operand op = resolve(mode, reg, Size::Long);
        out = op.address;
        return !faulted();
    };
    // a quad operand's address: (An)+ and -(An) move by eight
    auto quadAddress = [&](Address& out) {
        if (mode == 3u) {
            out = s_.a[reg];
            s_.a[reg] += 8u;
            return true;
        }
        if (mode == 4u) {
            s_.a[reg] -= 8u;
            out = s_.a[reg];
            return true;
        }
        return effectiveAddress(out);
    };
    // a quad operand: two longs, or eight bytes of immediate data
    auto readQuad = [&](uint64_t& out) {
        uint32_t high = 0, low = 0;
        if (mode == 7u && reg == 4u) {
            high = fetchLong();
            low = fetchLong();
        } else {
            Address a = 0;
            if (!quadAddress(a)) return false;
            high = readMemory(a, Size::Long);
            if (faulted()) return false;
            low = readMemory(a + 4u, Size::Long);
        }
        if (faulted()) return false;
        out = (uint64_t(high) << 32) | low;
        return true;
    };

    switch (command >> 13) {
        case 1u: {
            const unsigned kind = (command >> 10) & 7u;
            if (kind == 0u) {
                // PLOAD: 001 000 r/w 0000 fc
                if ((command & 0x01E0u) != 0u || !controlAlterable(mode, reg))
                    return unrecognised();
                unsigned space = 0;
                if (!functionCode(command & 0x1Fu, space)) return unrecognised();
                Address a = 0;
                if (!effectiveAddress(a)) return 0;
                if (!pmmu.load(a, space, (command & 0x0200u) == 0u))
                    return kPload + raiseFormatTwo(kPmmuIllegalOperation);
                return kPload;
            }
            if (kind == 2u || kind == 3u) {
                // PVALID VAL,<ea> is $2800; PVALID An,<ea> $2C00 | n
                if (kind == 2u ? command != 0x2800u : (command & 0xFFF8u) != 0x2C00u)
                    return unrecognised();
                if (!controlAlterable(mode, reg)) return unrecognised();
                const uint32_t source = kind == 2u ? uint32_t(pmmu.registers().val) << 24
                                                   : s_.a[command & 7u];
                Address a = 0;
                if (!effectiveAddress(a)) return 0;
                if (!pmmu.validate(source, a))
                    return kPvalid + raiseFormatTwo(kPmmuAccessLevel);
                return kPvalid;
            }
            // PFLUSH: 001 mode 0 mask fc
            if ((command & 0x0200u) != 0u) return unrecognised();
            const unsigned mask = (command >> 5) & 0xFu;
            if (kind == 1u) {
                // PFLUSHA: mask, fc and ea zero
                if ((command & 0x01FFu) != 0u || (opcode & 0x3Fu) != 0u) return unrecognised();
                pmmu.flushAll();
                return kPflushAll;
            }
            if (kind < 4u) return unrecognised();
            unsigned space = 0;
            if (!functionCode(command & 0x1Fu, space)) return unrecognised();
            const bool shared = (kind & 1u) != 0u;
            if (kind <= 5u) {
                if ((opcode & 0x3Fu) != 0u) return unrecognised();
                pmmu.flush(space, mask, shared);
                return kPflushByFc;
            }
            if (!controlAlterable(mode, reg)) return unrecognised();
            Address a = 0;
            if (!effectiveAddress(a)) return 0;
            pmmu.flush(space, mask, shared, a);
            return kPflushByAddress;
        }

        case 2u: {
            // PMOVE format 1: 010 preg r/w 0 00000000
            if ((command & 0x01FFu) != 0u) return unrecognised();
            const unsigned preg = (command >> 10) & 7u;
            const bool toMemory = (command & 0x0200u) != 0u;
            const bool quad = preg >= 1u && preg <= 3u;
            const Mc68851::Root root = preg == 1u ? Mc68851::Root::Drp
                                     : preg == 2u ? Mc68851::Root::Srp
                                                  : Mc68851::Root::Crp;
            // modes 7.5-7.7 do not exist; roots are not in registers
            if (mode == 7u && reg > 4u) return unrecognised();
            if (quad && mode <= 1u) return unrecognised();
            if (toMemory && mode == 7u && reg >= 2u) return unrecognised();
            const Mc68851::Registers& r = pmmu.registers();

            if (toMemory) {
                if (quad) {
                    Address a = 0;
                    if (!quadAddress(a)) return 0;
                    const uint64_t v = pmmu.root(root);
                    writeMemory(a, Size::Long, uint32_t(v >> 32));
                    if (faulted()) return 0;
                    writeMemory(a + 4u, Size::Long, uint32_t(v));
                    return kPmoveFrom;
                }
                const Size size = preg == 0u ? Size::Long : preg == 7u ? Size::Word : Size::Byte;
                const uint32_t v = preg == 0u ? r.tc : preg == 4u ? r.cal
                                 : preg == 5u ? r.val : preg == 6u ? r.scc : r.ac;
                const Operand op = resolve(mode, reg, size);
                if (faulted()) return 0;
                writeOperand(op, size, v);
                return kPmoveFrom;
            }

            if (quad) {
                uint64_t v = 0;
                if (!readQuad(v)) return 0;
                if (!pmmu.loadRoot(root, v))
                    return kPmoveToRoot + raiseFormatTwo(vec::kMmuConfiguration);
                return kPmoveToRoot;
            }
            const Size size = preg == 0u ? Size::Long : preg == 7u ? Size::Word : Size::Byte;
            const Operand op = resolve(mode, reg, size);
            if (faulted()) return 0;
            const uint32_t v = readOperand(op, size);
            if (faulted()) return 0;
            switch (preg) {
                case 0u:
                    if (!pmmu.loadTc(v))
                        return kPmoveToTc + raiseFormatTwo(vec::kMmuConfiguration);
                    return kPmoveToTc;
                case 4u: pmmu.loadCal(uint8_t(v)); break;
                case 5u: pmmu.loadVal(uint8_t(v)); break;
                case 6u: pmmu.loadScc(uint8_t(v)); break;
                default: pmmu.loadAc(uint16_t(v)); break;
            }
            return kPmoveToByteOrAc;
        }

        case 3u: {
            // PMOVE formats 2 and 3: bad/bac, psr/pcsr; words
            const unsigned preg = (command >> 10) & 7u;
            const bool toMemory = (command & 0x0200u) != 0u;
            const bool breakpoint = preg == 4u || preg == 5u;
            if (breakpoint ? (command & 0x01E3u) != 0u : (command & 0x01FFu) != 0u)
                return unrecognised();
            if (!breakpoint && preg > 1u) return unrecognised();
            // pcsr is read only
            if (preg == 1u && !toMemory) return unrecognised();
            if (mode == 7u && reg > 4u) return unrecognised();
            if (toMemory && mode == 7u && reg >= 2u) return unrecognised();
            const unsigned n = (command >> 2) & 7u;
            const Mc68851::Registers& r = pmmu.registers();
            const Operand op = resolve(mode, reg, Size::Word);
            if (faulted()) return 0;
            if (toMemory) {
                const uint16_t v = preg == 0u ? r.psr : preg == 1u ? r.pcsr
                                 : preg == 4u ? r.bad[n] : r.bac[n];
                writeOperand(op, Size::Word, v);
                return kPmoveFromBreakpointOrStatus;
            }
            const uint16_t v = uint16_t(readOperand(op, Size::Word));
            if (faulted()) return 0;
            if (preg == 0u) pmmu.loadPsr(v);
            else if (preg == 4u) pmmu.loadBad(n, v);
            else {
                pmmu.loadBac(n, v);
                return kPmoveToBac;
            }
            return kPmoveToBadOrStatus;
        }

        case 4u: {
            // PTEST: 100 level r/w a reg fc
            const unsigned level = (command >> 10) & 7u;
            const bool read = (command & 0x0200u) != 0u;
            const bool withRegister = (command & 0x0100u) != 0u;
            const unsigned areg = (command >> 5) & 7u;
            if (!controlAlterable(mode, reg)) return unrecognised();
            if (level == 0u && (withRegister || areg != 0u)) return unrecognised();
            if (!withRegister && areg != 0u) return unrecognised();
            unsigned space = 0;
            if (!functionCode(command & 0x1Fu, space)) return unrecognised();
            Address a = 0;
            if (!effectiveAddress(a)) return 0;
            Address last = 0;
            if (!pmmu.test(a, space, !read, level, last))
                return kPtest + raiseFormatTwo(kPmmuIllegalOperation);
            if (withRegister) s_.a[areg] = last;
            return kPtest;
        }

        case 5u: {
            // PFLUSHR <ea>: $A000, a quad in memory
            if (command != 0xA000u || mode <= 1u || (mode == 7u && reg > 4u))
                return unrecognised();
            uint64_t v = 0;
            if (!readQuad(v)) return 0;
            pmmu.flushRoot(v);
            return kPflushRoot;
        }

        default:
            return unrecognised();
    }
}

unsigned M68000::executePmmuConditional(uint16_t opcode) {
    // PScc, PDBcc, PTRAPcc: told apart by the ea field
    if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const uint16_t command = fetchWord();
    if (faulted()) return 0;
    bool taken = false;
    if ((command & 0xFFC0u) != 0u || !pmmu_->condition(command & 0x3Fu, taken))
        return raiseException(vec::kLineF, true);

    if (mode == 1u) {
        // PDBcc: decrement and branch, as DBcc
        const uint32_t base = s_.pc;
        const int32_t displacement = static_cast<int16_t>(fetchWord());
        if (faulted()) return 0;
        if (taken) return kPdbccNotTaken;
        const uint16_t counter = uint16_t((s_.d[reg] & 0xFFFFu) - 1u);
        s_.d[reg] = (s_.d[reg] & 0xFFFF0000u) | counter;
        if (counter != 0xFFFFu) {
            jumpTo(static_cast<uint32_t>(base + displacement));
            return kPdbccTaken;
        }
        return kPdbccNotTaken;
    }

    if (mode == 7u && (reg == 2u || reg == 3u || reg == 4u)) {
        // PTRAPcc: word, long or no operand
        if (reg == 2u) fetchWord();
        else if (reg == 3u) fetchLong();
        if (faulted()) return 0;
        if (taken) return raiseFormatTwo(vec::kTrapv);
        return kPtrapccNotTaken;
    }

    // PScc: a byte of all ones or zeroes, data alterable
    const Operand op = resolve(mode, reg, Size::Byte);
    if (op.mode == EaMode::AddressRegister || op.mode == EaMode::Immediate ||
        op.mode == EaMode::Invalid || (mode == 7u && reg >= 2u))
        return raiseException(vec::kLineF, true);
    if (faulted()) return 0;
    writeOperand(op, Size::Byte, taken ? 0xFFu : 0x00u);
    if (faulted()) return 0;
    return kPscc;
}

unsigned M68000::savePmmuState(uint16_t opcode) {
    // idle, or the breakpoint frame when any is enabled (appendix a, psave)
    const bool breakpoints = pmmu_->breakpointsEnabled();
    const unsigned length = breakpoints ? kBreakpointLength : kIdleLength;
    Address address = 0;
    if (!coprocessorFrameAddress(opcode, kFrameHeaderBytes + length, true, address))
        return raiseException(vec::kLineF, true);
    if (faulted()) return 0;
    const Mc68851::Registers& r = pmmu_->registers();
    writeMemory(address, Size::Long, (uint32_t(kFrameVersion) << 24) | (length << 16));
    // internal data is written as zero
    Address at = address + kFrameHeaderBytes;
    if (breakpoints) {
        for (unsigned i = 0; i < 8; ++i, at += 4)
            writeMemory(at, Size::Long, (uint32_t(r.bac[i]) << 16) | r.bad[i]);
        for (unsigned i = 0; i < 2; ++i, at += 4) writeMemory(at, Size::Long, 0);
    }
    // srp then crp, each low long first (figures 6-10, 6-12)
    writeMemory(at, Size::Long, statusLong(r));
    writeMemory(at + 4, Size::Long, uint32_t(r.srp));
    writeMemory(at + 8, Size::Long, uint32_t(r.srp >> 32));
    writeMemory(at + 12, Size::Long, uint32_t(r.crp));
    writeMemory(at + 16, Size::Long, uint32_t(r.crp >> 32));
    for (unsigned i = 0; i < 3; ++i) writeMemory(at + 20 + 4 * i, Size::Long, 0);
    if (faulted()) return 0;
    return breakpoints ? kPsaveBreakpoint : kPsaveIdle;
}

unsigned M68000::restorePmmuState(uint16_t opcode) {
    Address address = 0;
    if (!coprocessorFrameAddress(opcode, 0, false, address))
        return raiseException(vec::kLineF, true);
    if (faulted()) return 0;
    const uint16_t format = static_cast<uint16_t>(readMemory(address, Size::Word));
    if (faulted()) return 0;
    const unsigned version = format >> 8;
    const unsigned length = format & 0xFFu;
    const bool postIncrement = ((opcode >> 3) & 7u) == 3u;
    const unsigned reg = opcode & 7u;

    // a zero length resets the part and alters no register (6.2.7.3)
    if (length == 0u) {
        if (postIncrement) s_.a[reg] = static_cast<uint32_t>(address + kFrameHeaderBytes);
        return kPrestoreNull;
    }
    // an unrecognised format word: a format exception, registers unchanged
    if (version != kFrameVersion ||
        (length != kIdleLength && length != kMidLength && length != kBreakpointLength))
        return raiseException(vec::kFormatError, true);

    Address at = address + kFrameHeaderBytes;
    unsigned clocks = kPrestoreIdle;
    if (length == kBreakpointLength) {
        for (unsigned i = 0; i < 8; ++i, at += 4) {
            const uint32_t pair = readMemory(at, Size::Long);
            if (faulted()) return 0;
            pmmu_->loadBac(i, uint16_t(pair >> 16));
            pmmu_->loadBad(i, uint16_t(pair));
        }
        at += 8;
        clocks = kPrestoreBreakpoint;
    } else if (length == kMidLength) {
        // two longs of internal data come first
        at += 8;
        clocks = kPrestoreMid;
    }
    const uint32_t status = readMemory(at, Size::Long);
    const uint32_t srpLow = readMemory(at + 4, Size::Long);
    const uint32_t srpHigh = readMemory(at + 8, Size::Long);
    const uint32_t crpLow = readMemory(at + 12, Size::Long);
    const uint32_t crpHigh = readMemory(at + 16, Size::Long);
    if (faulted()) return 0;
    pmmu_->loadPsr(uint16_t(status >> 16));
    pmmu_->loadScc(uint8_t(status >> 8));
    pmmu_->loadCal(uint8_t(status));
    pmmu_->loadVal(uint8_t((status & 0x0Eu) << 4));
    // a restored crp goes through the root pointer table (5.3.1)
    pmmu_->loadRoot(Mc68851::Root::Srp, (uint64_t(srpHigh) << 32) | srpLow);
    pmmu_->loadRoot(Mc68851::Root::Crp, (uint64_t(crpHigh) << 32) | crpLow);
    if (postIncrement)
        s_.a[reg] = static_cast<uint32_t>(address + kFrameHeaderBytes + length);
    return clocks;
}

}  // namespace happymac
