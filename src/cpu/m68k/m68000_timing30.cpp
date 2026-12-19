// m68000_timing30.cpp - mc68030 instruction timing
// references: MC68030 User's Manual sec. 11.3-11.7, read from the rendered pages

#include "happymac/cpu/m68k/m68000.hpp"

#include "m68000_internal.hpp"

namespace happymac {

namespace {

// one table row; plusOp is "X + op head"
struct Row {
    unsigned head = 0;
    bool plusOp = false;
    unsigned tail = 0;
    unsigned cc = 0;
    bool present = false;  // false for "-" rows: no ea time
};

constexpr Row row(unsigned head, unsigned tail, unsigned cc,
                  bool plusOp = false) {
    return Row{head, plusOp, tail, cc, true};
}
constexpr Row none() { return Row{}; }

enum class EaClass { Register, Indirect, PostIncrement, PreDecrement,
                     Displacement, Indexed, AbsoluteShort, AbsoluteLong,
                     PcDisplacement, PcIndexed, Immediate, Invalid };

EaClass classify(unsigned mode, unsigned reg) {
    switch (mode) {
        case 0: case 1: return EaClass::Register;
        case 2: return EaClass::Indirect;
        case 3: return EaClass::PostIncrement;
        case 4: return EaClass::PreDecrement;
        case 5: return EaClass::Displacement;
        case 6: return EaClass::Indexed;
        default: break;
    }
    switch (reg) {
        case 0: return EaClass::AbsoluteShort;
        case 1: return EaClass::AbsoluteLong;
        case 2: return EaClass::PcDisplacement;
        case 3: return EaClass::PcIndexed;
        case 4: return EaClass::Immediate;
        default: return EaClass::Invalid;
    }
}

// 11.6.1, fetch effective address
Row fea(unsigned mode, unsigned reg, bool longImmediate) {
    switch (classify(mode, reg)) {
        case EaClass::Register:       return none();
        case EaClass::Indirect:       return row(1, 1, 3);
        case EaClass::PostIncrement:  return row(0, 1, 3);
        case EaClass::PreDecrement:   return row(2, 2, 4);
        case EaClass::Displacement:
        case EaClass::PcDisplacement: return row(2, 2, 4);
        case EaClass::AbsoluteShort:  return row(2, 2, 4);
        case EaClass::AbsoluteLong:   return row(1, 0, 4);
        case EaClass::Immediate:      return longImmediate ? row(4, 0, 4)
                                                           : row(2, 0, 2);
        case EaClass::Indexed:
        case EaClass::PcIndexed:      return row(4, 2, 6);
        default:                      return none();
    }
}

// 11.6.2, fetch immediate ea; #<data>.W for two-word instructions
Row fiea(unsigned mode, unsigned reg, bool longData) {
    switch (classify(mode, reg)) {
        case EaClass::Register:       return longData ? row(4, 0, 4, true)
                                                      : row(2, 0, 2, true);
        case EaClass::Indirect:       return longData ? row(1, 0, 4)
                                                      : row(1, 1, 3);
        case EaClass::PostIncrement:  return longData ? row(4, 1, 7)
                                                      : row(2, 1, 5);
        case EaClass::PreDecrement:   return longData ? row(2, 0, 4)
                                                      : row(2, 2, 4);
        case EaClass::Displacement:
        case EaClass::PcDisplacement: return longData ? row(4, 0, 6)
                                                      : row(2, 0, 4);
        case EaClass::AbsoluteShort:  return longData ? row(6, 2, 8)
                                                      : row(4, 2, 6);
        case EaClass::AbsoluteLong:   return longData ? row(5, 0, 8)
                                                      : row(3, 0, 6);
        case EaClass::Immediate:      return row(6, 0, 6, true); // #W,#L
        case EaClass::Indexed:
        case EaClass::PcIndexed:      return longData ? row(8, 2, 10)
                                                      : row(6, 2, 8);
        default:                      return none();
    }
}

// 11.6.3, calculate effective address
Row cea(unsigned mode, unsigned reg) {
    switch (classify(mode, reg)) {
        case EaClass::Register:       return none();
        case EaClass::Indirect:       return row(2, 0, 2, true);
        case EaClass::PostIncrement:  return row(0, 0, 2);
        case EaClass::PreDecrement:   return row(2, 0, 2, true);
        case EaClass::Displacement:
        case EaClass::PcDisplacement: return row(2, 0, 2, true);
        case EaClass::AbsoluteShort:  return row(2, 0, 2, true);
        case EaClass::AbsoluteLong:   return row(4, 0, 4, true);
        case EaClass::Indexed:
        case EaClass::PcIndexed:      return row(4, 0, 4, true);
        default:                      return none();
    }
}

// 11.6.4, calculate immediate effective address
Row ciea(unsigned mode, unsigned reg, bool longData) {
    switch (classify(mode, reg)) {
        case EaClass::Register:
        case EaClass::Indirect:
        case EaClass::PreDecrement:   return longData ? row(4, 0, 4, true)
                                                      : row(2, 0, 2, true);
        case EaClass::PostIncrement:  return longData ? row(4, 0, 6)
                                                      : row(2, 0, 4);
        case EaClass::Displacement:
        case EaClass::PcDisplacement:
        case EaClass::AbsoluteShort:  return longData ? row(6, 0, 6, true)
                                                      : row(4, 0, 4, true);
        case EaClass::AbsoluteLong:
        case EaClass::Indexed:
        case EaClass::PcIndexed:      return longData ? row(8, 0, 8, true)
                                                      : row(6, 0, 6, true);
        default:                      return none();
    }
}

// 11.6.5, jump ea; (d16,PC) as (d16,An)
Row jea(unsigned mode, unsigned reg) {
    switch (classify(mode, reg)) {
        case EaClass::Indirect:       return row(2, 0, 2, true);
        case EaClass::Displacement:
        case EaClass::PcDisplacement: return row(4, 0, 4, true);
        case EaClass::AbsoluteShort:
        case EaClass::AbsoluteLong:   return row(2, 0, 2, true);
        case EaClass::Indexed:
        case EaClass::PcIndexed:      return row(6, 0, 6, true);
        default:                      return none();
    }
}

// 11.7.1, mmu effective address
Row mmuEa(unsigned mode, unsigned reg) {
    switch (classify(mode, reg)) {
        case EaClass::Indirect:
        case EaClass::Displacement:
        case EaClass::AbsoluteShort:
        case EaClass::Indexed:        return row(4, 0, 4, true);
        case EaClass::AbsoluteLong:   return row(6, 0, 6, true);
        default:                      return none();
    }
}

// (11-2): ea then operation; 11.4 corrects data-cache hits
M68000::Timing030 join(Row ea, Row op, bool fetched, bool dataHit) {
    M68000::Timing030 t;
    if (!ea.present) {
        t.head = op.head;
        t.tail = op.tail;
        t.cc = op.cc;
        return t;
    }
    if (fetched && dataHit) {
        // 11.4 rules 1a-1c
        if (ea.tail == 1) { ea.tail = 0; ea.cc -= 1; }
        else if (ea.tail > 1) { ea.cc -= ea.tail - 1; ea.tail = 1; }
    }
    const unsigned overlap = op.head < ea.tail ? op.head : ea.tail;
    t.cc = ea.cc + op.cc - overlap;
    t.head = ea.plusOp ? ea.head + op.head : ea.head;
    t.tail = op.tail;
    return t;
}

}  // namespace

M68000::Timing030 M68000::mc68030Timing() const {
    const uint16_t opcode = s_.instructionRegister;
    const uint16_t second = s_.secondWord;
    const unsigned line = (opcode >> 12) & 0xFu;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const unsigned sizeField = (opcode >> 6) & 3u;
    const bool longSize = sizeField == 2u;
    const bool registerEa = mode == 0u || mode == 1u;
    // 11.4 applies when every operand read hit
    const bool dataHit = dataReadHits_ != 0 && dataReadMisses_ == 0;
    const Row noEa = none();

    // exceptions: their own row only where the tables have one
    if (exceptionTaken_) {
        const bool timesItsException =
            ((opcode & 0xF140u) == 0x4100u && ((opcode >> 7) & 3u) >= 2u) ||
            (opcode & 0xF9C0u) == 0x00C0u || opcode == 0x4E76u ||
            (opcode & 0xF0F8u) == 0x50F8u ||
            (line == 0xF && ((opcode >> 9) & 7u) == 0u);
        if (!timesItsException) return Timing030{};
    }

    // --- move, 11.6.6 ---
    if (line == 1 || line == 2 || line == 3) {
        const unsigned dstMode = (opcode >> 6) & 7u;
        const unsigned dstReg = (opcode >> 9) & 7u;
        const bool moveLong = line == 2;
        const Row src = fea(mode, reg, moveLong);
        Row op;
        switch (dstMode) {
            case 0:   // Dn
            case 1:   // An
                op = registerEa ? row(2, 0, 2) : row(0, 0, 2);
                break;
            case 2:   // (An)
            case 3:   // (An)+
                op = registerEa ? row(0, 1, 3) : row(2, 0, 4);
                break;
            case 4:   // -(An)
                op = registerEa ? row(0, 2, 4) : row(2, 0, 4);
                break;
            case 5: op = row(2, 0, 4); break;                    // (d16,An)
            case 6: op = row(4, 0, 6); break;                    // (d8,An,Xn)
            default:
                op = dstReg == 0u ? row(2, 0, 4) : row(0, 0, 6); // (xxx).W/.L
                break;
        }
        return join(registerEa ? noEa : src, op, true, dataHit);
    }

    // --- moveq, 11.6.9 ---
    if (line == 7) return join(noEa, row(2, 0, 2), false, false);

    // --- line e ---
    if (line == 0xE) {
        // bit fields, 11.6.14
        if ((opcode & 0xF8C0u) == 0xE8C0u) {
            const unsigned kind = (opcode >> 8) & 7u;
            if (mode == 0u) {
                static constexpr unsigned kDn[8] = {8, 10, 14, 10, 14, 20, 14, 12};
                return join(noEa, row(kDn[kind], 0, kDn[kind]), false, false);
            }
            // 32 bits may span 4 or 5 bytes
            const bool offsetInRegister = (second & 0x0800u) != 0;
            const bool widthInRegister = (second & 0x0020u) != 0;
            const uint32_t offset = offsetInRegister ? s_.d[(second >> 6) & 7u]
                                                     : (second >> 6) & 31u;
            uint32_t width = widthInRegister ? (s_.d[second & 7u] & 31u)
                                             : (second & 31u);
            if (width == 0) width = 32;
            const bool fiveBytes = ((offset & 7u) + width + 7u) / 8u > 4u;
            static constexpr unsigned kUnder5[8] = {10, 12, 14, 12, 14, 22, 14, 12};
            static constexpr unsigned kFive[8] = {14, 18, 22, 18, 22, 28, 22, 18};
            const unsigned cc = fiveBytes ? kFive[kind] : kUnder5[kind];
            return join(ciea(mode, reg, false), row(6, 0, cc), false, false);
        }
        const unsigned kindMem = (opcode >> 9) & 3u;
        const bool left = (opcode & 0x0100u) != 0;
        if (sizeField == 3u) {
            // memory shifts, 11.6.12
            Row op;
            switch (kindMem) {
                case 0: op = left ? row(0, 0, 6) : row(0, 0, 4); break;  // AS
                case 1: op = row(0, 0, 4); break;                        // LS
                case 2: op = row(0, 0, 4); break;                        // ROX
                default: op = row(0, 0, 6); break;                       // RO
            }
            return join(fea(mode, reg, false), op, true, dataHit);
        }
        const unsigned kind = (opcode >> 3) & 3u;
        const bool dynamic = (opcode & 0x0020u) != 0;
        const unsigned bits = sizeField == 0u ? 8u : sizeField == 1u ? 16u : 32u;
        // % count within the size, + beyond it
        const unsigned count = s_.d[(opcode >> 9) & 7u] & 63u;
        Row op;
        switch (kind) {
            case 0:                                              // AS
                if (left) op = dynamic ? row(4, 0, 8) : row(2, 0, 6);
                else if (!dynamic) op = row(4, 0, 4);
                else op = count <= bits ? row(6, 0, 6) : row(10, 0, 10);
                break;
            case 1:                                              // LS
                if (!dynamic) op = row(4, 0, 4);
                else op = count <= bits ? row(6, 0, 6) : row(8, 0, 8);
                break;
            case 2: op = row(10, 0, 12); break;                  // ROX
            default: op = dynamic ? row(6, 0, 8) : row(4, 0, 6); // RO
        }
        return join(noEa, op, false, false);
    }

    // --- line 0 ---
    if (line == 0) {
        // MOVES, 11.6.7
        if ((opcode & 0xFF00u) == 0x0E00u && sizeField != 3u) {
            const Row op = (second & 0x0800u) ? row(2, 1, 5) : row(3, 0, 7);
            return join(ciea(mode, reg, false), op, false, false);
        }
        // CAS and CAS2, 11.6.16
        if ((opcode & 0xF9C0u) == 0x08C0u && (opcode & 0x0600u) != 0) {
            const bool ok = (s_.sr & sr::kZero) != 0;
            if (mode == 7u && reg == 4u)                          // CAS2
                return join(noEa, row(2, 0, 24), false, false);
            return join(ciea(mode, reg, false),
                        ok ? row(1, 0, 13) : row(1, 0, 11), false, false);
        }
        // CMP2 and CHK2, 11.6.8 and 11.6.16
        if ((opcode & 0xF9C0u) == 0x00C0u && (opcode & 0x0600u) != 0x0600u) {
            const bool chk2 = (second & 0x0800u) != 0;
            const Row op = !chk2 ? row(2, 0, 20)
                         : exceptionTaken_ ? row(2, 0, 40) : row(2, 0, 18);
            return join(fiea(mode, reg, false), op, true, dataHit);
        }
        if ((opcode & 0x0100u) || (opcode & 0xFF00u) == 0x0800u) {
            // MOVEP, 11.6.7
            if (mode == 1u) {
                const bool toMemory = (opcode & 0x0080u) != 0;
                const bool longForm = (opcode & 0x0040u) != 0;
                if (toMemory) return join(noEa, longForm ? row(4, 0, 14)
                                                         : row(4, 0, 10), false, false);
                return join(noEa, longForm ? row(2, 0, 14) : row(2, 0, 10),
                            false, false);
            }
            // bit manipulation, 11.6.13
            const bool staticForm = (opcode & 0x0100u) == 0;
            const unsigned op = (opcode >> 6) & 3u;       // 0 BTST
            if (mode == 0u)
                return join(noEa, op == 0 ? row(4, 0, 4) : row(6, 0, 6),
                            false, false);
            const Row memoryOp = op == 0 ? row(0, 0, 4) : row(0, 0, 6);
            return staticForm
                ? join(fiea(mode, reg, false), memoryOp, true, dataHit)
                : join(fea(mode, reg, false), memoryOp, true, dataHit);
        }
        // to CCR and SR, 11.6.16
        if (mode == 7u && reg == 4u) {
            const unsigned op = (opcode >> 9) & 7u;
            if (op == 0 || op == 1 || op == 5)
                return join(noEa, row(4, 0, 12), false, false);
        }
        // ADDI, ANDI, CMPI, EORI, ORI, SUBI, 11.6.9
        const bool cmpi = ((opcode >> 9) & 7u) == 6u;
        Row op;
        if (mode == 0u) op = row(2, 0, 2);
        else op = cmpi ? row(0, 0, 2) : row(0, 1, 3);
        return join(fiea(mode, reg, longSize), op, true, dataHit);
    }

    // --- line 4 ---
    if (line == 4) {
        switch (opcode & 0xFF00u) {
            case 0x4000: case 0x4200: case 0x4400: case 0x4600: case 0x4A00: {
                if (sizeField == 3u) break;
                // 11.6.11: CLR memory calculates, others fetch
                const bool isTst = (opcode & 0xFF00u) == 0x4A00u;
                const bool isClr = (opcode & 0xFF00u) == 0x4200u;
                if (registerEa)
                    return join(noEa, isTst ? row(0, 0, 2) : row(2, 0, 2),
                                false, false);
                if (isTst)
                    return join(fea(mode, reg, longSize), row(0, 0, 2), true,
                                dataHit);
                if (isClr) return join(cea(mode, reg), row(0, 1, 3), false, false);
                return join(fea(mode, reg, longSize), row(0, 1, 3), true, dataHit);
            }
            default: break;
        }
        // long multiply and divide, 11.6.8
        if ((opcode & 0xFF80u) == 0x4C00u) {
            const bool isSigned = (second & 0x0800u) != 0;
            const bool divide = (opcode & 0x0040u) != 0;
            Row op;
            if (!divide) op = row(2, 0, 44);
            else if (mode == 0u) op = isSigned ? row(6, 0, 90) : row(6, 0, 78);
            else op = isSigned ? row(0, 0, 90) : row(0, 0, 78);
            return join(fiea(mode, reg, false), op, true, dataHit);
        }
        // CHK, 11.6.16
        if ((opcode & 0xF140u) == 0x4100u && ((opcode >> 7) & 3u) >= 2u) {
            if (mode == 0u)
                return join(noEa, exceptionTaken_ ? row(4, 0, 28) : row(8, 0, 8),
                            false, false);
            return join(fea(mode, reg, ((opcode >> 7) & 3u) == 2u),
                        exceptionTaken_ ? row(0, 0, 28) : row(0, 0, 8), true,
                        dataHit);
        }
        if ((opcode & 0xF1C0u) == 0x41C0u)                       // LEA
            return join(cea(mode, reg), row(2, 0, 2), false, false);
        if ((opcode & 0xFFF8u) == 0x4840u)                       // SWAP
            return join(noEa, row(4, 0, 4), false, false);
        if ((opcode & 0xFFF8u) == 0x4848u)                       // BKPT
            return join(noEa, row(1, 0, 9), false, false);
        if ((opcode & 0xFFC0u) == 0x4840u)                       // PEA
            return join(cea(mode, reg), row(0, 2, 4), false, false);
        if ((opcode & 0xFEB8u) == 0x4880u || (opcode & 0xFFF8u) == 0x49C0u)
            return join(noEa, row(4, 0, 4), false, false);       // EXT, EXTB
        if ((opcode & 0xFFF8u) == 0x4808u)                       // LINK.L
            return join(noEa, row(2, 0, 6), false, false);
        if ((opcode & 0xFFC0u) == 0x4800u) {                     // NBCD
            // only NBCD Dn is in the table
            if (mode == 0u) return join(noEa, row(0, 0, 6), false, false);
            return Timing030{};
        }
        // MOVEM, 11.6.7: 8+4n in, 4+2n out
        if ((opcode & 0xFB80u) == 0x4880u) {
            unsigned registers = 0;
            for (unsigned b = 0; b < 16; ++b)
                if (second & (1u << b)) ++registers;
            const bool toRegisters = (opcode & 0x0400u) != 0;
            const Row op = toRegisters ? row(2, 0, 8 + 4 * registers)
                                       : row(2, 0, 4 + 2 * registers);
            return join(ciea(mode, reg, false), op, false, false);
        }
        switch (opcode) {
            case 0x4E70: return join(noEa, row(0, 0, 518), false, false); // RESET
            case 0x4E71: return join(noEa, row(0, 0, 2), false, false);   // NOP
            case 0x4E72: return join(noEa, row(0, 0, 8), false, false);   // STOP
            case 0x4E73: {                                               // RTE
                // 11.6.18, by the frame format
                switch (lastRteFormat_) {
                    case 0x1: return join(noEa, row(1, 0, 12), false, false);
                    case 0x9: return join(noEa, row(1, 0, 26), false, false);
                    case 0xA: return join(noEa, row(1, 0, 36), false, false);
                    case 0xB: return join(noEa, row(1, 0, 76), false, false);
                    default: return join(noEa, row(1, 0, 18), false, false);
                }
            }
            case 0x4E74: return join(noEa, row(2, 0, 10), false, false);  // RTD
            case 0x4E75: return join(noEa, row(1, 0, 9), false, false);   // RTS
            case 0x4E76:                                                 // TRAPV
                return join(noEa, exceptionTaken_ ? row(2, 0, 22) : row(4, 0, 4),
                            false, false);
            case 0x4E77: return join(noEa, row(1, 0, 12), false, false);  // RTR
            case 0x4E7A: return join(noEa, row(6, 0, 6), false, false);   // MOVEC Rc,Rn
            case 0x4E7B: {
                // CR-A: USP, VBR, CAAR, MSP, ISP; CR-B: SFC, DFC, CACR
                const unsigned control = second & 0x0FFFu;
                const bool crB = control <= 0x002u;
                return join(noEa, crB ? row(4, 0, 12) : row(6, 0, 6), false,
                            false);
            }
            default: break;
        }
        if ((opcode & 0xFFF0u) == 0x4E40u)  // TRAP #n, 11.6.17
            return join(noEa, row(0, 0, 18), false, false);
        if ((opcode & 0xFFF8u) == 0x4E50u) return join(noEa, row(0, 0, 4), false, false);
        if ((opcode & 0xFFF8u) == 0x4E58u) return join(noEa, row(0, 0, 5), false, false);
        if ((opcode & 0xFFF0u) == 0x4E60u) return join(noEa, row(4, 0, 4), false, false);
        if ((opcode & 0xFFC0u) == 0x4E80u)                      // JSR
            return join(jea(mode, reg), row(0, 0, 4), false, false);
        if ((opcode & 0xFFC0u) == 0x4EC0u)                      // JMP
            return join(jea(mode, reg), row(4, 0, 4), false, false);
        // MOVE from SR and CCR, 11.6.7
        if ((opcode & 0xFFC0u) == 0x40C0u || (opcode & 0xFFC0u) == 0x42C0u) {
            if (mode == 0u) return join(noEa, row(2, 0, 4), false, false);
            return join(cea(mode, reg), row(2, 0, 4), false, false);
        }
        // MOVE to CCR: calculate ea; immediate from the fetch table
        if ((opcode & 0xFFC0u) == 0x44C0u) {
            if (mode == 0u) return join(noEa, row(4, 0, 4), false, false);
            const Row ea = (mode == 7u && reg == 4u) ? fea(mode, reg, false)
                                                     : cea(mode, reg);
            return join(ea, row(0, 0, 4), false, false);
        }
        // MOVE to SR: fetch ea
        if ((opcode & 0xFFC0u) == 0x46C0u)
            return join(fea(mode, reg, false), row(0, 0, 8), true, dataHit);
        if ((opcode & 0xFFC0u) == 0x4AC0u) {                    // TAS
            if (mode == 0u) return join(noEa, row(4, 0, 4), false, false);
            return join(cea(mode, reg), row(3, 0, 12), false, false);
        }
        return Timing030{};
    }

    // --- line 5 ---
    if (line == 5) {
        if (sizeField == 3u) {
            if (mode == 1u) {
                // DBcc, 11.6.15: 6 false, 10 expired, 6 true
                const bool fellThrough = s_.pc == s_.instructionStart + 4u;
                if (!fellThrough) return join(noEa, row(6, 0, 6), false, false);
                return join(noEa, (s_.d[reg] & 0xFFFFu) == 0xFFFFu
                                      ? row(10, 0, 10) : row(6, 0, 6),
                            false, false);
            }
            if (mode == 7u && reg >= 2u && reg <= 4u) {
                // TRAPcc, 11.6.17
                if (reg == 2u) return join(noEa, exceptionTaken_ ? row(5, 0, 24)
                                                                 : row(6, 0, 6), false, false);
                if (reg == 3u) return join(noEa, exceptionTaken_ ? row(6, 0, 26)
                                                                 : row(8, 0, 8), false, false);
                return join(noEa, exceptionTaken_ ? row(2, 0, 22) : row(4, 0, 4),
                            false, false);
            }
            if (mode == 0u) return join(noEa, row(4, 0, 4), false, false);   // Scc Dn
            return join(cea(mode, reg), row(0, 1, 5), false, false);         // Scc Mem
        }
        // ADDQ and SUBQ, 11.6.9
        if (registerEa) return join(noEa, row(2, 0, 2), false, false);
        return join(fea(mode, reg, longSize), row(0, 1, 3), true, dataHit);
    }

    // --- line 6 ---
    if (line == 6) {
        const unsigned condition = (opcode >> 8) & 0xFu;
        const uint8_t displacement = static_cast<uint8_t>(opcode & 0xFFu);
        const unsigned length = displacement == 0x00u ? 4u
                              : displacement == 0xFFu ? 6u : 2u;
        if (condition == 1u) return join(noEa, row(2, 0, 6), false, false); // BSR
        // 11.6.15
        const bool taken = s_.pc != s_.instructionStart + length;
        if (taken) return join(noEa, row(6, 0, 6), false, false);
        return join(noEa, length == 2u ? row(4, 0, 4) : row(6, 0, 6), false,
                    false);
    }

    // --- lines 8-d ---
    if (line == 8 || line == 9 || line == 0xB || line == 0xC || line == 0xD) {
        const unsigned opmode = (opcode >> 6) & 7u;
        const bool pairForm = mode == 0u || mode == 1u;

        // DIVx.W and MULx.W, 11.6.8
        if (line == 8 && (opmode == 3u || opmode == 7u)) {
            const bool isSigned = opmode == 7u;
            if (mode == 0u)
                return join(noEa, isSigned ? row(2, 0, 56) : row(2, 0, 44),
                            false, false);
            return join(fea(mode, reg, false),
                        isSigned ? row(0, 0, 56) : row(0, 0, 44), true, dataHit);
        }
        if (line == 0xC && (opmode == 3u || opmode == 7u))
            return join(fea(mode, reg, false), row(2, 0, 28), true, dataHit);

        // 11.6.10
        const bool memoryForm = mode == 1u;
        if ((line == 8 || line == 0xC) && opmode == 4u && pairForm)
            return join(noEa, memoryForm ? row(2, 1, 13) : row(0, 0, 4), false,
                        false);                                  // SBCD / ABCD
        if (line == 8 && opmode == 5u && pairForm)               // PACK
            return join(noEa, memoryForm ? row(2, 1, 11) : row(6, 0, 6), false,
                        false);
        if (line == 8 && opmode == 6u && pairForm)               // UNPK
            return join(noEa, memoryForm ? row(2, 1, 11) : row(8, 0, 8), false,
                        false);
        if ((line == 9 || line == 0xD) && opmode >= 4u && opmode <= 6u &&
            pairForm)                                            // SUBX / ADDX
            return join(noEa, memoryForm ? row(2, 1, 9) : row(2, 0, 2), false,
                        false);
        if (line == 0xB && opmode >= 4u && opmode <= 6u && mode == 1u)
            return join(noEa, row(0, 0, 8), false, false);       // CMPM
        if (line == 0xC && (opmode == 5u || opmode == 6u) && pairForm)
            return join(noEa, row(4, 0, 4), false, false);       // EXG

        const bool longImmediate = opmode == 2u || opmode == 7u;
        // 11.6.8
        if (line == 0xB) {
            if (opmode == 3u || opmode == 7u)                    // CMPA
                return registerEa ? join(noEa, row(4, 0, 4), false, false)
                                  : join(fea(mode, reg, longImmediate),
                                         row(0, 0, 4), true, dataHit);
            if (opmode >= 4u)                                    // EOR
                return registerEa ? join(noEa, row(2, 0, 2), false, false)
                                  : join(fea(mode, reg, false), row(0, 1, 3),
                                         true, dataHit);
            return registerEa ? join(noEa, row(2, 0, 2), false, false)   // CMP
                              : join(fea(mode, reg, longImmediate),
                                     row(0, 0, 2), true, dataHit);
        }
        if ((line == 9 || line == 0xD) && (opmode == 3u || opmode == 7u)) {
            const bool word = opmode == 3u;                      // ADDA / SUBA
            // SUBA.L Rn,An is 4/0/4: the worked example (11.3.3) wins
            const bool subtract = line == 9;
            if (registerEa)
                return join(noEa, (word || subtract) ? row(4, 0, 4)
                                                     : row(2, 0, 2), false,
                            false);
            return join(fea(mode, reg, !word), word ? row(0, 0, 4)
                                                    : row(0, 0, 2), true, dataHit);
        }
        if (opmode >= 4u)                                        // Dn,EA
            return join(fea(mode, reg, false), row(0, 1, 3), true, dataHit);
        if (registerEa) return join(noEa, row(2, 0, 2), false, false);
        return join(fea(mode, reg, longImmediate), row(0, 0, 2), true, dataHit);
    }

    // --- line f ---
    if (line == 0xF && ((opcode >> 9) & 7u) == 0u && mmu_ != nullptr) {
        // 11.7.2, mmu instructions, with 11.7.1
        const Row ea = mmuEa(mode, reg);
        const unsigned group = second >> 13;
        const bool fromSfcOrDfc = (second & 0x1Fu) <= 1u;
        switch (group) {
            case 1u: {
                const unsigned kind = (second >> 10) & 7u;
                if (kind == 0u)                                  // PLOAD
                    return join(ea, row(0, 0, fromSfcOrDfc ? 12 : 8), false, false);
                if (kind == 1u) return join(noEa, row(0, 0, 12), false, false);
                if (kind == 4u)
                    return join(noEa, row(0, 0, fromSfcOrDfc ? 20 : 16), false,
                                false);
                return join(ea, row(0, 0, fromSfcOrDfc ? 20 : 16), false, false);
            }
            case 0u:                                             // TT0 / TT1
                return join(ea, (second & 0x0200u) ? row(0, 0, 8)
                                                   : row(0, 0, 12), false, false);
            case 2u: {
                const unsigned preg = (second >> 10) & 7u;
                const bool toMemory = (second & 0x0200u) != 0;
                if (preg == 0u) {                                // TC
                    if (toMemory) return join(ea, row(2, 0, 4), false, false);
                    if (exceptionTaken_) return join(ea, row(0, 0, 56), false, false);
                    const bool enabled =
                        (mmu_->registers().tc & Mc68030Mmu::kTcEnable) != 0;
                    return join(ea, row(0, 0, enabled ? 38 : 14), false, false);
                }
                if (toMemory) return join(ea, row(0, 0, 4), false, false);
                return join(ea, row(0, 0, exceptionTaken_ ? 28 : 12), false,
                            false);
            }
            case 3u:                                             // MMUSR
                return join(ea, (second & 0x0200u) ? row(2, 0, 4)
                                                   : row(0, 0, 6), false, false);
            case 4u: {                                           // PTEST
                // the maximum, for a six-level search
                const unsigned level = (second >> 10) & 7u;
                return join(ea, row(0, 0, level == 0u ? 22 : 88), false, false);
            }
            default: break;
        }
    }
    return Timing030{};
}

}  // namespace happymac
