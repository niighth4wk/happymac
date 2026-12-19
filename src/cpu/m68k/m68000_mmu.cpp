// m68000_mmu.cpp - the mc68030's mmu instructions, moves, cas and cas2
// references: M68000PRM sec. 4, 6; MC68030 User's Manual sec. 8, 9, 11

#include "happymac/cpu/m68k/m68000.hpp"

namespace happymac {
namespace {

// placeholder; finish charges MC68030UM 11.7.2
constexpr unsigned kUntimedCycles = 1;

// control alterable modes only
bool controlAlterable(unsigned mode, unsigned reg) {
    return mode == 2u || mode == 5u || mode == 6u ||
           (mode == 7u && (reg == 0u || reg == 1u));
}

}  // namespace

unsigned M68000::executeMmu(uint16_t opcode) {
    // CpID 0: user mode is a privilege violation (MC68030UM 9.8)
    if (!supervisor())
        return raiseException(vec::kPrivilegeViolation, true);
    auto unimplemented = [&] { return raiseException(vec::kLineF, true); };
    // only the general type, bits 8-6 = 000 (UM 9.6)
    if ((opcode & 0xFFC0u) != 0xF000u) return unimplemented();

    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const uint16_t command = fetchWord();
    if (faulted()) return 0;

    // the FC operand: immediate, Dn, SFC or DFC
    auto functionCode = [&](unsigned field, unsigned& out) {
        if ((field & 0x18u) == 0x10u) { out = field & 7u; return true; }
        if ((field & 0x18u) == 0x08u) { out = s_.d[field & 7u] & 7u; return true; }
        if (field == 0u) { out = s_.sfc & 7u; return true; }
        if (field == 1u) { out = s_.dfc & 7u; return true; }
        return false;
    };
    // the address named, not where an operand lives
    auto effectiveAddress = [&](Address& out) {
        const Operand op = resolve(mode, reg, Size::Long);
        out = op.address;
        return !faulted();
    };
    Mc68030Mmu& mmu = *mmu_;

    switch (command >> 13) {
        case 1u: {
            const unsigned kind = (command >> 10) & 7u;
            if (kind == 0u) {
                // PLOAD: 001 000 R/W 0 000 FC
                if ((command & 0x01E0u) != 0u || !controlAlterable(mode, reg))
                    return unimplemented();
                unsigned space = 0;
                if (!functionCode(command & 0x1Fu, space)) return unimplemented();
                Address a = 0;
                if (!effectiveAddress(a)) return 0;
                mmu.load(a, space, (command & 0x0200u) == 0u);
                return kUntimedCycles;
            }
            // PFLUSH: 001 MODE 00 MASK FC; mode 001 needs zeros
            if ((command & 0x0300u) != 0u) return unimplemented();
            const unsigned mask = (command >> 5) & 7u;
            if (kind == 1u) {
                if (mask != 0u || (command & 0x1Fu) != 0u || (opcode & 0x3Fu) != 0u)
                    return unimplemented();
                mmu.flushAll();
                return kUntimedCycles;
            }
            unsigned space = 0;
            if (!functionCode(command & 0x1Fu, space)) return unimplemented();
            if (kind == 4u) {
                if ((opcode & 0x3Fu) != 0u) return unimplemented();
                mmu.flush(space, mask);
                return kUntimedCycles;
            }
            if (kind == 6u) {
                if (!controlAlterable(mode, reg)) return unimplemented();
                Address a = 0;
                if (!effectiveAddress(a)) return 0;
                mmu.flush(space, mask, a);
                return kUntimedCycles;
            }
            return unimplemented();
        }

        case 0u:     // PMOVE TT0/TT1: 000 P-REG R/W FD 00000000
        case 2u: {   // PMOVE TC/SRP/CRP: 010 P-REG R/W FD 00000000
            if ((command & 0x00FFu) != 0u || !controlAlterable(mode, reg))
                return unimplemented();
            const unsigned preg = (command >> 10) & 7u;
            const bool toMemory = (command & 0x0200u) != 0u;
            const bool flush = (command & 0x0100u) == 0u;
            enum { Tc, Srp, Crp, Tt0, Tt1 } which;
            if (command >> 13 == 2u) {
                // P-REG: 000 TC, 010 SRP, 011 CRP
                if (preg == 0u) which = Tc;
                else if (preg == 2u) which = Srp;
                else if (preg == 3u) which = Crp;
                else return unimplemented();
            } else {
                // P-REG: 010 TT0, 011 TT1
                if (preg == 2u) which = Tt0;
                else if (preg == 3u) which = Tt1;
                else return unimplemented();
            }
            Address a = 0;
            if (!effectiveAddress(a)) return 0;
            const Mc68030Mmu::Registers& r = mmu.registers();
            const bool quad = which == Srp || which == Crp;

            if (toMemory) {
                if (quad) {
                    const uint64_t v = which == Srp ? r.srp : r.crp;
                    writeMemory(a, Size::Long, static_cast<uint32_t>(v >> 32));
                    if (faulted()) return 0;
                    writeMemory(a + 4u, Size::Long, static_cast<uint32_t>(v));
                } else {
                    const uint32_t v = which == Tc ? r.tc
                                     : which == Tt0 ? r.tt0 : r.tt1;
                    writeMemory(a, Size::Long, v);
                }
                return kUntimedCycles;
            }

            // CRP, SRP are quad words; TC, TTx long
            const uint32_t high = readMemory(a, Size::Long);
            if (faulted()) return 0;
            uint32_t low = 0;
            if (quad) {
                low = readMemory(a + 4u, Size::Long);
                if (faulted()) return 0;
            }
            bool valid = true;
            switch (which) {
                case Tc:  valid = mmu.loadTc(high, flush); break;
                case Srp: valid = mmu.loadSrp((uint64_t(high) << 32) | low, flush); break;
                case Crp: valid = mmu.loadCrp((uint64_t(high) << 32) | low, flush); break;
                case Tt0: mmu.loadTt(0, high, flush); break;
                case Tt1: mmu.loadTt(1, high, flush); break;
            }
            // an invalid value: MMU configuration, format $2 (8.1.10)
            if (!valid) return kUntimedCycles + raiseFormatTwo(vec::kMmuConfiguration);
            return kUntimedCycles;
        }

        case 3u: {
            // PMOVE MMUSR: a word
            if ((command & 0x1DFFu) != 0u || !controlAlterable(mode, reg))
                return unimplemented();
            Address a = 0;
            if (!effectiveAddress(a)) return 0;
            if (command & 0x0200u) {
                writeMemory(a, Size::Word, mmu.registers().mmusr);
            } else {
                const uint32_t v = readMemory(a, Size::Word);
                if (faulted()) return 0;
                mmu.loadMmusr(static_cast<uint16_t>(v));
            }
            return kUntimedCycles;
        }

        case 4u: {
            // PTEST: 100 LEVEL R/W A REGISTER FC
            const unsigned level = (command >> 10) & 7u;
            const bool read = (command & 0x0200u) != 0u;
            const bool withRegister = (command & 0x0100u) != 0u;
            const unsigned areg = (command >> 5) & 7u;
            if (!controlAlterable(mode, reg)) return unimplemented();
            if (level == 0u && withRegister) return unimplemented();
            if (!withRegister && areg != 0u) return unimplemented();
            unsigned space = 0;
            if (!functionCode(command & 0x1Fu, space)) return unimplemented();
            Address a = 0;
            if (!effectiveAddress(a)) return 0;
            const Address last = mmu.test(a, space, !read, level);
            if (withRegister) s_.a[areg] = last;
            return kUntimedCycles;
        }

        default:
            return unimplemented();
    }
}

unsigned M68000::executeMoves(uint16_t opcode) {
    // MOVES: privileged, 68010 on; SFC for reads, DFC for writes
    if (!supervisor())
        return raiseException(vec::kPrivilegeViolation, true);
    const unsigned sizeField = (opcode >> 6) & 3u;
    const Size size = sizeField == 0u ? Size::Byte
                    : sizeField == 1u ? Size::Word : Size::Long;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    // memory alterable modes only
    const bool memoryAlterable = (mode >= 2u && mode <= 6u) ||
                                 (mode == 7u && (reg == 0u || reg == 1u));
    if (!memoryAlterable) return raiseException(vec::kIllegalInstruction, true);

    const uint16_t extension = fetchWord();
    if (faulted()) return 0;
    if ((extension & 0x07FFu) != 0u)
        return raiseException(vec::kIllegalInstruction, true);
    const bool addressRegister = (extension & 0x8000u) != 0u;
    const unsigned general = (extension >> 12) & 7u;
    const bool toMemory = (extension & 0x0800u) != 0u;

    // read before the address is formed
    const uint32_t registerValue = addressRegister ? s_.a[general] : s_.d[general];
    const Operand op = resolve(mode, reg, size);
    if (faulted()) return 0;

    if (toMemory) {
        writeMemory(op.address, size, truncate(registerValue, size), s_.dfc & 7u);
        return kUntimedCycles;
    }
    const uint32_t v = readMemory(op.address, size, s_.sfc & 7u);
    if (faulted()) return 0;
    if (addressRegister) {
        // to An: sign-extended to 32 bits
        s_.a[general] = static_cast<uint32_t>(signExtend(v, size));
    } else {
        const uint32_t keep = size == Size::Long ? 0u
                            : size == Size::Word ? 0xFFFF0000u : 0xFFFFFF00u;
        s_.d[general] = (s_.d[general] & keep) | truncate(v, size);
    }
    return kUntimedCycles;
}

unsigned M68000::executeCas(uint16_t opcode) {
    // CAS and CAS2 (M68000PRM 4-66 to 4-68), locked
    // unnamed extension bits are not checked
    const unsigned sizeField = (opcode >> 9) & 3u;  // 01 byte, 10 word, 11 long
    const Size size = sizeField == 1u ? Size::Byte
                    : sizeField == 2u ? Size::Word : Size::Long;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const auto setLow = [&](unsigned dn, uint32_t v) {
        const uint32_t keep = size == Size::Long ? 0u
                            : size == Size::Word ? 0xFFFF0000u : 0xFFFFFF00u;
        s_.d[dn] = (s_.d[dn] & keep) | truncate(v, size);
    };

    if (mode == 7u && reg == 4u) {
        // CAS2 has no byte form
        if (size == Size::Byte) return raiseException(vec::kIllegalInstruction, true);
        // Rn1 000 Du1 000 Dc1, then operand 2
        const uint16_t ext1 = fetchWord();
        if (faulted()) return 0;
        const uint16_t ext2 = fetchWord();
        if (faulted()) return 0;
        const auto address = [&](uint16_t ext) {
            const unsigned rn = (ext >> 12) & 7u;
            return (ext & 0x8000u) ? s_.a[rn] : s_.d[rn];
        };
        const Address a1 = address(ext1);
        const Address a2 = address(ext2);
        const unsigned dc1 = ext1 & 7u, du1 = (ext1 >> 6) & 7u;
        const unsigned dc2 = ext2 & 7u, du2 = (ext2 >> 6) & 7u;

        locked040_ = true;
        const uint32_t v1 = readMemory(a1, size);
        if (faulted()) { locked040_ = false; return 0; }
        const uint32_t v2 = readMemory(a2, size);
        if (faulted()) { locked040_ = false; return 0; }
        applyAlu(AluOp::Cmp, truncate(s_.d[dc1], size), v1, size);
        if (s_.sr & sr::kZero)
            applyAlu(AluOp::Cmp, truncate(s_.d[dc2], size), v2, size);
        if (s_.sr & sr::kZero) {
            writeMemory(a1, size, truncate(s_.d[du1], size));
            if (!faulted()) writeMemory(a2, size, truncate(s_.d[du2], size));
        } else {
            // 68040: a failed compare writes destination 1 back
            if (model_ == Model::Mc68040) writeMemory(a1, size, v1);
            // same Dc: operand 1 is what stays
            setLow(dc2, v2);
            setLow(dc1, v1);
        }
        locked040_ = false;
        if (faulted()) return 0;
        return kUntimedCycles;
    }

    // memory alterable modes only
    const bool memoryAlterable = (mode >= 2u && mode <= 6u) ||
                                 (mode == 7u && (reg == 0u || reg == 1u));
    if (!memoryAlterable) return raiseException(vec::kIllegalInstruction, true);
    // 0000 000 Du 000 Dc
    const uint16_t extension = fetchWord();
    if (faulted()) return 0;
    const unsigned dc = extension & 7u;
    const unsigned du = (extension >> 6) & 7u;
    const Operand dst = resolve(mode, reg, size);
    if (faulted()) return 0;

    locked040_ = true;
    const uint32_t v = readOperand(dst, size);
    if (faulted()) { locked040_ = false; return 0; }
    applyAlu(AluOp::Cmp, truncate(s_.d[dc], size), v, size);
    if (s_.sr & sr::kZero) {
        writeOperand(dst, size, truncate(s_.d[du], size));
    } else {
        if (model_ == Model::Mc68040) writeOperand(dst, size, v);
        setLow(dc, v);
    }
    locked040_ = false;
    if (faulted()) return 0;
    return kUntimedCycles;
}

}  // namespace happymac
