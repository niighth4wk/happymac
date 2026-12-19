// m68000_misc.cpp - movem and the miscellaneous instructions
// references: M68000PRM; MC68000 User's Manual sec. 8, tables 8-10, 8-12, 8-14

#include "happymac/cpu/m68k/m68000.hpp"

#include <utility>

#include "m68000_internal.hpp"

namespace happymac {

using namespace m68k;

// --- movem ---

unsigned M68000::executeMovem(uint16_t opcode) {
    const bool toRegisters = ((opcode >> 10) & 1u) != 0;
    const Size size = ((opcode >> 6) & 1u) ? Size::Long : Size::Word;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;
    const unsigned step = static_cast<unsigned>(size);

    const uint16_t mask = fetchWord();
    if (faulted()) return 0;

    // 68040: a faulted MOVEM restarts; its ea goes in the frame
    if (model_ == Model::Mc68040) {
        movem040_ = true;
        movemEa040_ = eaMode == 4u ? s_.a[eaReg] - step : s_.a[eaReg];
    }

    // (An)+ and -(An): MOVEM steps the register itself
    if (toRegisters && eaMode == 3) {  // MOVEM.x (An)+,<list>
        Address a = s_.a[eaReg];
        unsigned n = 0;
        for (unsigned i = 0; i < 16; ++i) {
            if (!(mask & (1u << i))) continue;
            // words are sign-extended into any register
            const uint32_t v = static_cast<uint32_t>(
                signExtend(readMemory(a, size), size));
            if (faulted()) return 0;
            if (i < 8) s_.d[i] = v; else s_.a[i - 8] = v;
            a += step;
            ++n;
        }
        // a loaded An gets the postincremented address
        s_.a[eaReg] = a;
        // table 8-10: 12+4n word, 12+8n long
        return 12 + (size == Size::Long ? 8u : 4u) * n;
    }

    if (!toRegisters && eaMode == 4) {  // MOVEM.x <list>,-(An)
        // reversed mask: bit 0 is A7
        Address a = s_.a[eaReg];
        const uint32_t initial = a;
        unsigned n = 0;
        for (unsigned i = 0; i < 16; ++i) {
            if (!(mask & (1u << i))) continue;
            const unsigned which = 15u - i;    // 0-7 = D0-D7, 8-15 = A0-A7
            uint32_t v = (which < 8) ? s_.d[which] : s_.a[which - 8];
            // the 68020 stores An decremented; 68000/10 the initial
            if (which == static_cast<unsigned>(eaReg) + 8u) v = initial;
            a -= step;
            writeMemory(a, size, v);
            if (faulted()) return 0;
            ++n;
        }
        s_.a[eaReg] = a;
        // table 8-10: 8+4n word, 8+8n long
        return 8 + (size == Size::Long ? 8u : 4u) * n;
    }

    // any other mode: a control address
    const Operand ea = resolve(eaMode, eaReg, size);
    if (faulted()) return 0;
    movemEa040_ = ea.address;

    static constexpr unsigned kToRegisters[12] = {
        0, 0, /*(An)*/ 12, /*(An)+*/ 12, 0, /*(d16,An)*/ 16, /*(d8,An,Xn)*/ 18,
        /*(xxx).W*/ 16, /*(xxx).L*/ 20, /*(d16,PC)*/ 16, /*(d8,PC,Xn)*/ 18, 0,
    };
    static constexpr unsigned kToMemory[12] = {
        0, 0, /*(An)*/ 8, 0, /*-(An)*/ 8, /*(d16,An)*/ 12, /*(d8,An,Xn)*/ 14,
        /*(xxx).W*/ 12, /*(xxx).L*/ 16, 0, 0, 0,
    };
    const unsigned base =
        lookupTime(toRegisters ? kToRegisters : kToMemory, ea.mode);
    if (base == 0) return 0;  // not a permitted mode

    Address a = ea.address;
    unsigned n = 0;
    for (unsigned i = 0; i < 16; ++i) {
        if (!(mask & (1u << i))) continue;
        if (toRegisters) {
            const uint32_t v = static_cast<uint32_t>(
                signExtend(readMemory(a, size), size));
            if (faulted()) return 0;
            if (i < 8) s_.d[i] = v; else s_.a[i - 8] = v;
        } else {
            const uint32_t v = (i < 8) ? s_.d[i] : s_.a[i - 8];
            writeMemory(a, size, v);
            if (faulted()) return 0;
        }
        a += step;
        ++n;
    }
    return base + (size == Size::Long ? 8u : 4u) * n;
}

// --- miscellaneous ---

unsigned M68000::executeMiscellaneous(uint16_t opcode) {
    const unsigned reg = opcode & 7u;

    // --- fixed encodings ---
    switch (opcode & 0xFFF8u) {
        case 0x4840:   // SWAP Dn
            s_.d[reg] = (s_.d[reg] >> 16) | (s_.d[reg] << 16);
            setLogicalFlags(s_.d[reg], Size::Long);
            return 4;  // table 8-12
        case 0x4880:   // EXT.W Dn - byte to word
            s_.d[reg] = (s_.d[reg] & 0xFFFF0000u) |
                        (static_cast<uint32_t>(
                             static_cast<int16_t>(static_cast<int8_t>(s_.d[reg]))) &
                         0xFFFFu);
            setLogicalFlags(s_.d[reg], Size::Word);
            return 4;  // table 8-12
        case 0x48C0:   // EXT.L Dn - word to long
            s_.d[reg] = static_cast<uint32_t>(
                static_cast<int32_t>(static_cast<int16_t>(s_.d[reg])));
            setLogicalFlags(s_.d[reg], Size::Long);
            return 4;
        case 0x49C0:   // EXTB.L Dn - byte to long, MC68020 and later
            // EXTB.L: 68020 on; LEA must not claim it
            if (!hasControlRegisters()) break;  // a 68000 has no EXTB
            s_.d[reg] = static_cast<uint32_t>(
                static_cast<int32_t>(static_cast<int8_t>(s_.d[reg])));
            setLogicalFlags(s_.d[reg], Size::Long);
            return 4;
        case 0x4E50: { // LINK An,#displacement
            const int16_t displacement = static_cast<int16_t>(fetchWord());
            if (faulted()) return 0;
            pushLong(s_.a[reg]);
            if (faulted()) return 0;
            // An gets SP after the push
            s_.a[reg] = s_.a[7];
            s_.a[7] += static_cast<uint32_t>(static_cast<int32_t>(displacement));
            return 16;  // table 8-12
        }
        case 0x4E58: { // UNLK An
            s_.a[7] = s_.a[reg];
            const uint32_t v = popLong();
            if (faulted()) return 0;
            s_.a[reg] = v;
            return 12;  // table 8-12
        }
        case 0x4E60:   // MOVE An,USP - privileged
            if (!supervisor())
                return raiseException(vec::kPrivilegeViolation, true);
            s_.usp = s_.a[reg];
            return 4;  // table 8-12
        case 0x4E68:   // MOVE USP,An - privileged
            if (!supervisor())
                return raiseException(vec::kPrivilegeViolation, true);
            s_.a[reg] = s_.usp;
            return 4;
        default:
            break;
    }

    switch (opcode) {
        case 0x4E70:  // RESET - privileged; drives the reset line
            if (!supervisor())
                return raiseException(vec::kPrivilegeViolation, true);
            // RESET drives the external reset line; registers kept
            machine_.driveResetOutput();
            return 132;  // table 8-12
        case 0x4E72: { // STOP #<data> - privileged
            if (!supervisor())
                return raiseException(vec::kPrivilegeViolation, true);
            const uint16_t value = fetchWord();
            if (faulted()) return 0;
            setStatusRegister(value);
            s_.stopped = true;
            // STOP moves the pc past its immediate (M68000PRM)
            return 4;  // table 8-12
        }
        case 0x4E7A:   // MOVEC Rc,Rn - 68010 and later, privileged
        case 0x4E7B: { // MOVEC Rn,Rc
            // a 68000 has no MOVEC: illegal
            if (!hasControlRegisters()) break;
            if (!supervisor())
                return raiseException(vec::kPrivilegeViolation, true);

            const uint16_t extension = fetchWord();
            if (faulted()) return 0;

            // extension: general register 15-12, control 11-0
            const bool isAddressRegister = (extension & 0x8000u) != 0;
            const unsigned generalReg = (extension >> 12) & 7u;
            const unsigned control = extension & 0x0FFFu;
            uint32_t& general = isAddressRegister ? s_.a[generalReg]
                                                  : s_.d[generalReg];

            // an unimplemented control register is illegal
            if (model_ == Model::Mc68040 && control != 0x000 &&
                control != 0x001 && control != 0x800 && control != 0x801) {
                uint32_t value = general;
                if (!movec040(control, opcode == 0x4E7B, value))
                    return raiseException(vec::kIllegalInstruction, true);
                if (opcode == 0x4E7A) general = value;
                return opcode == 0x4E7A ? 10 : 12;
            }
            uint32_t* target = nullptr;
            switch (control) {
                case 0x000: target = &s_.sfc; break;
                case 0x001: target = &s_.dfc; break;
                case 0x800: target = stackRegister(control); break;
                case 0x801: target = &s_.vbr; break;
                default: break;
            }
            if (target == nullptr && mc68020Family()) {
                switch (control) {
                    case 0x002: target = &s_.cacr; break;
                    case 0x802: target = &s_.caar; break;
                    case 0x803:
                    case 0x804: target = stackRegister(control); break;
                    default: break;
                }
            }
            if (target == nullptr)
                return raiseException(vec::kIllegalInstruction, true);

            if (opcode == 0x4E7A) {
                // SFC and DFC are three bits wide
                general = *target;
            } else {
                uint32_t value = general;
                if (control == 0x000 || control == 0x001) value &= 7u;
                if (control == 0x002 && model_ == Model::Mc68030) {
                    // CD, CED, CI, CEI act on a one, read zero (MC68030UM 6.3.1)
                    const unsigned line = (s_.caar >> 4) & 0xFu;
                    const unsigned entry = (s_.caar >> 2) & 3u;
                    if (value & kCacrClearInstruction) icache30_.clear();
                    if (value & kCacrClearData) dcache_.clear();
                    if (value & kCacrClearEntryInstruction)
                        icache30_.lines[line].valid[entry] = false;
                    if (value & kCacrClearEntryData)
                        dcache_.lines[line].valid[entry] = false;
                    value &= kCacrStored030;
                } else if (control == 0x002) {
                    // C and CE clear the cache and read zero (MC68020UM 4.3.1)
                    if (value & 8u) icache_.clear();
                    if (value & 4u) {
                        const unsigned index =
                            (s_.caar >> 2) & (InstructionCache::kEntries - 1u);
                        icache_.valid[index] = false;
                    }
                    value &= 3u;
                }
                // VBR is not masked
                *target = value;
            }
            // 10 from a control register, 12 to one
            return opcode == 0x4E7A ? 10 : 12;
        }
        case 0x4E76:   // TRAPV
            if (s_.sr & sr::kOverflow)
                return raiseFormatTwo(vec::kTrapv) + 0;  // table 8-14: 34
            return 4;  // table 8-12
        default:
            break;
    }

    // --- move to/from sr and ccr ---
    const unsigned eaMode = (opcode >> 3) & 7u;
    // moves from sr or ccr: data alterable modes only
    const bool dataAlterable = eaMode != 1u &&
        (eaMode != 7u || reg == 0u || reg == 1u);
    if ((opcode & 0xFFC0u) == 0x40C0u) {        // MOVE SR,<ea>
        // MOVE from SR is privileged from the 68010
        if (!dataAlterable) return 0;
        if (hasControlRegisters() && !supervisor())
            return raiseException(vec::kPrivilegeViolation, true);
        const Operand dst = resolve(eaMode, reg, Size::Word);
        if (dst.mode == EaMode::AddressRegister) return 0;
        writeOperand(dst, Size::Word, s_.sr);
        if (faulted()) return 0;
        // table 8-12: 6 to a register, 8+ to memory
        if (dst.mode == EaMode::DataRegister) return 6;
        return 8 + eaTime(dst.mode, Size::Word);
    }
    // MOVE from CCR: 68010 on, a word, upper byte zero
    if ((opcode & 0xFFC0u) == 0x42C0u && hasControlRegisters()) {
        if (!dataAlterable) return 0;
        const Operand dst = resolve(eaMode, reg, Size::Word);
        if (faulted()) return 0;
        writeOperand(dst, Size::Word, s_.sr & sr::kCcrMask);
        if (faulted()) return 0;
        // not in the 68000 table; the later tables have it
        if (dst.mode == EaMode::DataRegister) return 6;
        return 8 + eaTime(dst.mode, Size::Word);
    }
    if ((opcode & 0xFFC0u) == 0x44C0u) {        // MOVE <ea>,CCR
        const Operand src = resolve(eaMode, reg, Size::Word);
        const uint32_t v = readOperand(src, Size::Word);
        if (faulted()) return 0;
        s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) |
                                      (v & sr::kCcrMask));
        return 12 + eaTime(src.mode, Size::Word);  // table 8-12
    }
    if ((opcode & 0xFFC0u) == 0x46C0u) {        // MOVE <ea>,SR - privileged
        if (!supervisor())
            return raiseException(vec::kPrivilegeViolation, true);
        const Operand src = resolve(eaMode, reg, Size::Word);
        const uint32_t v = readOperand(src, Size::Word);
        if (faulted()) return 0;
        setStatusRegister(static_cast<uint16_t>(v));
        return 12 + eaTime(src.mode, Size::Word);  // table 8-12
    }
    // TAS: test, set bit 7; V, C clear; not ILLEGAL
    if ((opcode & 0xFFC0u) == 0x4AC0u && opcode != 0x4AFCu) {
        if (!dataAlterable) return 0;
        const Operand dst = resolve(eaMode, reg, Size::Byte);
        if (faulted()) return 0;
        // a locked read-modify-write (M68040UM 8.4.6.2)
        locked040_ = dst.mode != EaMode::DataRegister;
        const uint32_t v = readOperand(dst, Size::Byte);
        if (faulted()) { locked040_ = false; return 0; }
        uint16_t ccr = static_cast<uint16_t>(s_.sr & sr::kExtend);
        if (v & 0x80u) ccr |= sr::kNegative;
        if ((v & 0xFFu) == 0u) ccr |= sr::kZero;
        s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) | ccr);
        writeOperand(dst, Size::Byte, (v | 0x80u) & 0xFFu);
        locked040_ = false;
        if (faulted()) return 0;
        // table 8-12: 4 to a register, 14+ to memory
        if (dst.mode == EaMode::DataRegister) return 4;
        return 14 + eaTime(dst.mode, Size::Byte);
    }

    return 0;
}

// --- exg ---

unsigned M68000::executeExg(uint16_t opcode) {
    const unsigned rx = (opcode >> 9) & 7u;
    const unsigned ry = opcode & 7u;
    // opmode is bits 8-3, all six
    switch ((opcode >> 3) & 0x3Fu) {
        case 0x28:   // EXG Dx,Dy   1100 xxx 1 01000 yyy
            std::swap(s_.d[rx], s_.d[ry]);
            return 6;  // table 8-12
        case 0x29:   // EXG Ax,Ay   1100 xxx 1 01001 yyy
            std::swap(s_.a[rx], s_.a[ry]);
            return 6;
        case 0x31:   // EXG Dx,Ay   1100 xxx 1 10001 yyy
            std::swap(s_.d[rx], s_.a[ry]);
            return 6;
        default:
            return 0;
    }
}

}  // namespace happymac
