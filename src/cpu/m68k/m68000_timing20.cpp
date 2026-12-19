// m68000_timing20.cpp - mc68020 instruction timing
// references: MC68020 User's Manual sec. 8.2, read from the rendered pages

#include "happymac/cpu/m68k/m68000.hpp"

#include "m68000_internal.hpp"

namespace happymac {

namespace {

/// The eight destination columns of the MOVE tables, section 8.2.6.
enum MoveDestination : unsigned {
    kDestAn, kDestDn, kDestIndirect, kDestPostIncrement, kDestPreDecrement,
    kDestDisplacement, kDestAbsoluteShort, kDestAbsoluteLong, kDestColumns
};

// source rows reachable here; memory indirect not yet
enum MoveSource : unsigned {
    kSrcRegister, kSrcImmediateWord, kSrcImmediateLong, kSrcIndirect,
    kSrcPostIncrement, kSrcPreDecrement, kSrcDisplacement, kSrcAbsoluteShort,
    kSrcAbsoluteLong, kSrcIndexed, kSrcRows
};

// 8.2.6, MOVE, cache case (page 8-23)
constexpr unsigned kMoveCacheCase[kSrcRows][kDestColumns] = {
    //  An  Dn (An) (An)+ -(An) (d16,An) (xxx).W (xxx).L
    {    2,  2,  4,   4,    5,     5,       4,      6 },  // Rn
    {    4,  4,  6,   6,    7,     7,       6,      8 },  // #<data>.B,W
    {    6,  6,  8,   8,    9,     9,       8,     10 },  // #<data>.L
    {    6,  6,  7,   7,    7,     7,       7,      9 },  // (An)
    {    6,  6,  7,   7,    7,     7,       7,      9 },  // (An)+
    {    7,  7,  8,   8,    8,     8,       8,     10 },  // -(An)
    {    7,  7,  8,   8,    8,     8,       8,     10 },  // (d16,An), (d16,PC)
    {    6,  6,  7,   7,    7,     7,       7,      9 },  // (xxx).W
    {    6,  6,  7,   7,    7,     7,       7,      9 },  // (xxx).L
    {    9,  9, 10,  10,   10,    10,      10,     12 },  // (d8,An,Xn), PC form
};

// 8.2.1, fetch effective address, cache case
unsigned fetchEa(unsigned mode, unsigned reg, bool longImmediate) {
    switch (mode) {
        case 0: return 0;                       // Dn
        case 1: return 0;                       // An
        case 2: return 4;                       // (An)
        case 3: return 4;                       // (An)+
        case 4: return 5;                       // -(An)
        case 5: return 5;                       // (d16,An)
        case 6: return 7;                       // (d8,An,Xn)
        default: break;
    }
    switch (reg) {
        case 0: return 4;                       // (xxx).W
        case 1: return 4;                       // (xxx).L
        case 2: return 5;                       // (d16,PC)
        case 3: return 7;                       // (d8,PC,Xn)
        case 4: return longImmediate ? 4u : 2u; // #<data>
        default: return 0;
    }
}

// 8.2.3, calculate effective address, cache case
unsigned calculateEa(unsigned mode, unsigned reg) {
    switch (mode) {
        case 0: return 0;                       // Dn
        case 1: return 0;                       // An
        case 2: return 2;                       // (An)
        case 3: return 2;                       // (An)+
        case 4: return 2;                       // -(An)
        case 5: return 2;                       // (d16,An)
        case 6: return 4;                       // (d8,An,Xn)
        default: break;
    }
    switch (reg) {
        case 0: return 2;                       // (xxx).W
        case 1: return 4;                       // (xxx).L
        case 2: return 2;                       // (d16,PC)
        case 3: return 4;                       // (d8,PC,Xn)
        default: return 0;
    }
}

// 8.2.4, calculate immediate ea, #<data>.W rows
// no -(An) row: charged as (An)+
unsigned calculateImmediateEa(unsigned mode, unsigned reg) {
    switch (mode) {
        case 0: return 2;                       // Dn
        case 1: return 2;                       // An
        case 2: return 2;                       // (An)
        case 3: return 4;                       // (An)+
        case 4: return 4;  // -(An), as (An)+
        case 5: return 4;                       // (d16,An)
        case 6: return 6;                       // (d8,An,Xn)
        default: break;
    }
    switch (reg) {
        case 0: return 4;                       // (xxx).W
        case 1: return 4;                       // (xxx).L
        case 2: return 4;                       // (d16,PC)
        case 3: return 6;                       // (d8,PC,Xn)
        default: return 2;
    }
}

// 8.2.5, jump effective address, cache case
unsigned jumpEa(unsigned mode, unsigned reg) {
    switch (mode) {
        case 2: return 2;                       // (An)
        case 5: return 4;                       // (d16,An)
        case 6: return 6;                       // (d8,An,Xn)
        default: break;
    }
    if (mode != 7) return 2;
    switch (reg) {
        case 0: return 2;                       // (xxx).W
        case 1: return 2;                       // (xxx).L
        case 2: return 4;                       // (d16,PC)
        case 3: return 6;                       // (d8,PC,Xn)
        default: return 2;
    }
}

// the MOVE table row for a source mode
unsigned moveSourceRow(unsigned mode, unsigned reg, bool longSize) {
    switch (mode) {
        case 0: case 1: return kSrcRegister;
        case 2: return kSrcIndirect;
        case 3: return kSrcPostIncrement;
        case 4: return kSrcPreDecrement;
        case 5: return kSrcDisplacement;
        case 6: return kSrcIndexed;
        default: break;
    }
    switch (reg) {
        case 0: return kSrcAbsoluteShort;
        case 1: return kSrcAbsoluteLong;
        case 2: return kSrcDisplacement;        // (d16,PC), same row
        case 3: return kSrcIndexed;             // (d8,PC,Xn), same row
        case 4: return longSize ? kSrcImmediateLong : kSrcImmediateWord;
        default: return kSrcRegister;
    }
}

// no column for indexed destinations: the widest
unsigned moveDestinationColumn(unsigned mode, unsigned reg) {
    switch (mode) {
        case 0: return kDestDn;
        case 1: return kDestAn;
        case 2: return kDestIndirect;
        case 3: return kDestPostIncrement;
        case 4: return kDestPreDecrement;
        case 5: return kDestDisplacement;
        case 6: return kDestAbsoluteLong;
        default: break;
    }
    return reg == 0 ? kDestAbsoluteShort : kDestAbsoluteLong;
}

}  // namespace

unsigned M68000::mc68020CacheCaseCycles() const {
    const uint16_t opcode = s_.instructionRegister;
    const unsigned line = (opcode >> 12) & 0xFu;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const unsigned sizeField = (opcode >> 6) & 3u;
    const bool longSize = sizeField == 2u;

    // --- move, 8.2.6 ---
    if (line == 1 || line == 2 || line == 3) {
        // MOVE's size, bits 13-12: 01 byte, 11 word, 10 long
        const bool moveLong = line == 2;
        const unsigned row = moveSourceRow(mode, reg, moveLong);
        const unsigned column = moveDestinationColumn((opcode >> 6) & 7u,
                                                      (opcode >> 9) & 7u);
        return kMoveCacheCase[row][column];
    }

    // MOVEQ, 8.2.9
    if (line == 7) return 2;

    // --- shifts and rotates, 8.2.12 ---
    if (line == 0xE) {
        // bit fields, 8.2.14 worst case, under five bytes
        if ((opcode & 0xF8C0u) == 0xE8C0u) {
            const unsigned kind = (opcode >> 8) & 7u;
            const bool toRegister = mode == 0;
            unsigned base = 0;
            switch (kind) {
                case 0: base = toRegister ? 6u : 11u; break;   // BFTST
                case 1: base = toRegister ? 8u : 13u; break;   // BFEXTU
                case 2: base = toRegister ? 12u : 16u; break;  // BFCHG
                case 3: base = toRegister ? 8u : 13u; break;   // BFEXTS
                case 4: base = toRegister ? 12u : 16u; break;  // BFCLR
                case 5: base = toRegister ? 18u : 24u; break;  // BFFFO
                case 6: base = toRegister ? 12u : 16u; break;  // BFSET
                default: base = toRegister ? 10u : 14u; break; // BFINS
            }
            // add calculate immediate address time
            return base + (toRegister ? 0u : calculateImmediateEa(mode, reg));
        }
        if (sizeField == 3u) {
            // memory shifts, one bit, 8.2.12 worst case
            const unsigned kind = (opcode >> 9) & 3u;
            const bool left = (opcode & 0x0100u) != 0;
            unsigned base = 5;
            if (kind == 1u) base = left ? 6u : 5u;   // ASL / ASR
            else if (kind == 3u) base = 7u;          // ROL / ROR
            else base = 5u;                          // LSL / LSR, ROXL / ROXR
            return base + fetchEa(mode, reg, false);
        }
        // register forms: bit 5 dynamic, bit 8 direction
        const unsigned kind = (opcode >> 3) & 3u;
        const bool dynamic = (opcode & 0x0020u) != 0;
        const bool left = (opcode & 0x0100u) != 0;
        switch (kind) {
            case 0: return left ? 8u : 6u;           // ASL Dn 8, ASR Dn 6
            case 1: return dynamic ? 6u : 4u;        // LSL / LSR Dn
            case 2: return 12u;                      // ROXL / ROXR Dn
            default: return 8u;                      // ROL / ROR Dn
        }
    }

    // --- line 0: immediates ---
    if (line == 0) {
        // bit instructions, 8.2.13: four plus address time
        if ((opcode & 0x0100u) || (opcode & 0xFF00u) == 0x0800u) {
            const bool staticForm = (opcode & 0x0100u) == 0;
            // MOVEP, 8.2.7: 11 and 17 out, 12 and 18 in
            if (mode == 1u) {
                const bool toMemory = (opcode & 0x0080u) != 0;
                const bool longForm = (opcode & 0x0040u) != 0;
                if (toMemory) return longForm ? 17u : 11u;
                return longForm ? 18u : 12u;
            }
            if (mode == 0) return 4;
            return 4 + (staticForm ? calculateImmediateEa(mode, reg)
                                   : fetchEa(mode, reg, false));
        }
        // CALLM and RTM, 8.2.16: by type and stack change, as they ran;
        // CALLM's footnote is CHK2's. none: a format error's own time
        if ((opcode & 0xFFC0u) == 0x06C0u && model_ == Model::Mc68020) {
            if (moduleCycles_ == 0 || mode <= 1u) return moduleCycles_;
            return moduleCycles_ + fetchEa(mode, reg, true);
        }
        // CMP2 8.2.8, CHK2 8.2.16: eighteen plus fetch (a trap adds its own)
        if ((opcode & 0xF9C0u) == 0x00C0u && (opcode & 0x0600u) != 0x0600u)
            return 18 + fetchEa(mode, reg, true);
        // to CCR or SR, 8.2.16: twelve
        if (mode == 7u && reg == 4u) {
            const unsigned op = (opcode >> 9) & 7u;
            if (op == 0 || op == 1 || op == 5) return 12;
        }
        // 8.2.9: 2 to a register, 4 to memory, plus fetch
        return (mode == 0 || mode == 1 ? 2u : 4u) +
               fetchEa(mode, reg, longSize);
    }

    // --- line 4 ---
    if (line == 4) {
        switch (opcode & 0xFF00u) {
            case 0x4000: case 0x4200: case 0x4400: case 0x4600: case 0x4A00: {
                if (sizeField == 3u) break;          // MOVE from SR, TAS, ...
                // 8.2.11: CLR, NEG, NEGX, NOT 2 or 4; TST 2 plus fetch
                const bool isTst = (opcode & 0xFF00u) == 0x4A00u;
                if (isTst) return 2 + fetchEa(mode, reg, longSize);
                if (mode == 0) return 2;
                const bool isClr = (opcode & 0xFF00u) == 0x4200u;
                return 4 + (isClr ? calculateEa(mode, reg)
                                  : fetchEa(mode, reg, longSize));
            }
            default: break;
        }
        // long multiply and divide, 8.2.8: 43, 78, 90
        if ((opcode & 0xFF80u) == 0x4C00u) {
            const uint16_t extension = s_.secondWord;
            const bool isSigned = (extension & 0x0800u) != 0;
            const bool divide = (opcode & 0x0040u) != 0;
            const unsigned base = !divide ? 43u : (isSigned ? 90u : 78u);
            return base + fetchEa(mode, reg, true);
        }
        // CHK, 8.2.16: eight plus fetch
        if ((opcode & 0xF140u) == 0x4100u && ((opcode >> 7) & 3u) >= 2u)
            return 8 + fetchEa(mode, reg, longSize);
        // LEA, 8.2.16: two plus calculate
        if ((opcode & 0xF1C0u) == 0x41C0u) return 2 + calculateEa(mode, reg);
        // PEA: five plus calculate
        if ((opcode & 0xFFC0u) == 0x4840u) return 5 + calculateEa(mode, reg);
        // SWAP and EXT: four
        if ((opcode & 0xFFF8u) == 0x4840u) return 4;
        if ((opcode & 0xFEB8u) == 0x4880u) return 4;
        // LINK.L: 6; before NBCD, whose pattern it shares
        if ((opcode & 0xFFF8u) == 0x4808u) return 6;
        // NBCD, 8.2.11
        if ((opcode & 0xFFC0u) == 0x4800u)
            return mode == 0 ? 6u : 6u + calculateEa(mode, reg);
        // MOVEM, 8.2.7: 8+4n in, 4+3n out, plus calculate
        if ((opcode & 0xFB80u) == 0x4880u) {
            const uint16_t mask = s_.secondWord;
            unsigned registers = 0;
            for (unsigned b = 0; b < 16; ++b)
                if (mask & (1u << b)) ++registers;
            const bool toRegisters = (opcode & 0x0400u) != 0;
            const unsigned base = toRegisters ? 8u + 4u * registers
                                              : 4u + 3u * registers;
            return base + calculateImmediateEa(mode, reg);
        }
        // 8.2.16-8.2.18 for the rest of line 4
        switch (opcode) {
            case 0x4E70: return 518;                 // RESET, section 8.2.17
            case 0x4E71: return 2;                   // NOP
            case 0x4E72: return 8;                   // STOP
            case 0x4E73: return 21;                  // RTE (Normal), 8.2.18
            case 0x4E74: return 10;                  // RTD
            case 0x4E75: return 10;                  // RTS
            case 0x4E76: return 4;                   // TRAPV, no trap
            case 0x4E77: return 14;                  // RTR
            default: break;
        }
        if ((opcode & 0xFFF8u) == 0x4E50u) return 5;   // LINK.W
        if ((opcode & 0xFFF8u) == 0x4E58u) return 6;   // UNLK
        if ((opcode & 0xFFC0u) == 0x4E80u) return 5 + jumpEa(mode, reg);  // JSR
        if ((opcode & 0xFFC0u) == 0x4EC0u) return 4 + jumpEa(mode, reg);  // JMP
        if ((opcode & 0xFFF0u) == 0x4E40u) return 20;  // TRAP #n, section 8.2.17
        // MOVE to and from SR and CCR, 8.2.7
        if ((opcode & 0xFFC0u) == 0x40C0u || (opcode & 0xFFC0u) == 0x42C0u)
            return mode == 0 ? 4u : 5u + calculateEa(mode, reg);
        if ((opcode & 0xFFC0u) == 0x44C0u) return 4 + fetchEa(mode, reg, false);
        if ((opcode & 0xFFC0u) == 0x46C0u) return 8 + fetchEa(mode, reg, false);
        if ((opcode & 0xFFC0u) == 0x4AC0u)             // TAS
            return mode == 0 ? 4u : 12u + calculateEa(mode, reg);
        return 4;
    }

    // --- line 5: addq, subq, scc ---
    if (line == 5) {
        if (sizeField == 3u) {
            // DBcc, 8.2.15; Scc, 8.2.11
            if (mode == 1u) {
                // 6 false, 10 expired, 6 true; the counter tells them apart
                const bool fellThrough = s_.pc == s_.instructionStart + 4u;
                if (!fellThrough) return 6;
                return ((s_.d[reg] & 0xFFFFu) == 0xFFFFu) ? 10u : 6u;
            }
            if (mode == 0) return 4;
            return 6 + calculateEa(mode, reg);
        }
        // 8.2.9
        return (mode == 0 || mode == 1 ? 2u : 4u) + fetchEa(mode, reg, longSize);
    }

    // --- line 6: bra, bsr, bcc ---
    if (line == 6) {
        const unsigned condition = (opcode >> 8) & 0xFu;
        const uint8_t displacement = static_cast<uint8_t>(opcode & 0xFFu);
        const unsigned length = displacement == 0x00u ? 4u
                              : displacement == 0xFFu ? 6u : 2u;
        if (condition == 1u) return 7;               // BSR, section 8.2.16
        // 8.2.15: taken 6; untaken 4 byte, 6 word or long
        const bool taken = s_.pc != s_.instructionStart + length;
        if (taken) return 6;
        return length == 2u ? 4u : 6u;
    }

    // --- lines 8-d: the alu group ---
    if (line == 8 || line == 9 || line == 0xB || line == 0xC || line == 0xD) {
        const unsigned opmode = (opcode >> 6) & 7u;
        const unsigned eaMode = (opcode >> 3) & 7u;

        // DIVx.W and MULx.W, 8.2.8
        if (line == 8 && (opmode == 3u || opmode == 7u))
            return (opmode == 3u ? 44u : 56u) + fetchEa(mode, reg, false);
        if (line == 0xC && (opmode == 3u || opmode == 7u))
            return 27 + fetchEa(mode, reg, false);

        // BCD and extended forms, 8.2.10
        const bool memoryForm = eaMode == 1u;
        if (line == 8 && opmode == 4u && (eaMode == 0u || eaMode == 1u))
            return memoryForm ? 16u : 4u;            // SBCD
        if (line == 0xC && opmode == 4u && (eaMode == 0u || eaMode == 1u))
            return memoryForm ? 16u : 4u;            // ABCD
        if ((line == 9 || line == 0xD) && opmode >= 4u && opmode <= 6u &&
            (eaMode == 0u || eaMode == 1u))
            return memoryForm ? 12u : 2u;            // SUBX / ADDX
        if (line == 0xB && opmode >= 4u && opmode <= 6u && eaMode == 1u)
            return 9;                                // CMPM

        // EXG, 8.2.7: two
        if (line == 0xC && (opmode == 5u || opmode == 6u) &&
            (eaMode == 0u || eaMode == 1u))
            return 2;

        // 8.2.8: 2 to Dn, 4 to memory, CMPA 4
        const bool addressDestination = opmode == 3u || opmode == 7u;
        const bool toMemory = opmode >= 4u && opmode <= 6u && line != 0xB;
        if (line == 0xB && addressDestination)
            return 4 + fetchEa(mode, reg, opmode == 7u);
        if (addressDestination) return 2 + fetchEa(mode, reg, opmode == 7u);
        return (toMemory ? 4u : 2u) + fetchEa(mode, reg, longSize);
    }

    // coprocessor instructions keep the executor's figure
    return 0;
}

}  // namespace happymac
