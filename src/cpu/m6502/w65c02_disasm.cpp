// w65c02_disasm.cpp - the w65c02s disassembler
// references: WDC W65C02S data sheet tables 4-1, 5-2, 7-1

#include <cstdio>

#include "happymac/cpu/m6502/w65c02.hpp"

namespace happymac {

namespace {

enum Mode : uint8_t {
    Imp, Acc, Imm, Zp, Zpx, Zpy, Abs, Absx, Absy, Ind, Iax, Izx, Izy, Izp, Rel,
    ZpRel, Nop1, Nop2, Nop3,
};

struct Op { const char* name; Mode mode; };

// Table 5-2, row by row. Unassigned opcodes are table 7-1's NOPs.
constexpr Op kOps[256] = {
    // 0x
    {"BRK",Imm},{"ORA",Izx},{"NOP",Nop2},{"NOP",Nop1},{"TSB",Zp},{"ORA",Zp},{"ASL",Zp},{"RMB0",Zp},
    {"PHP",Imp},{"ORA",Imm},{"ASL",Acc},{"NOP",Nop1},{"TSB",Abs},{"ORA",Abs},{"ASL",Abs},{"BBR0",ZpRel},
    // 1x
    {"BPL",Rel},{"ORA",Izy},{"ORA",Izp},{"NOP",Nop1},{"TRB",Zp},{"ORA",Zpx},{"ASL",Zpx},{"RMB1",Zp},
    {"CLC",Imp},{"ORA",Absy},{"INC",Acc},{"NOP",Nop1},{"TRB",Abs},{"ORA",Absx},{"ASL",Absx},{"BBR1",ZpRel},
    // 2x
    {"JSR",Abs},{"AND",Izx},{"NOP",Nop2},{"NOP",Nop1},{"BIT",Zp},{"AND",Zp},{"ROL",Zp},{"RMB2",Zp},
    {"PLP",Imp},{"AND",Imm},{"ROL",Acc},{"NOP",Nop1},{"BIT",Abs},{"AND",Abs},{"ROL",Abs},{"BBR2",ZpRel},
    // 3x
    {"BMI",Rel},{"AND",Izy},{"AND",Izp},{"NOP",Nop1},{"BIT",Zpx},{"AND",Zpx},{"ROL",Zpx},{"RMB3",Zp},
    {"SEC",Imp},{"AND",Absy},{"DEC",Acc},{"NOP",Nop1},{"BIT",Absx},{"AND",Absx},{"ROL",Absx},{"BBR3",ZpRel},
    // 4x
    {"RTI",Imp},{"EOR",Izx},{"NOP",Nop2},{"NOP",Nop1},{"NOP",Nop2},{"EOR",Zp},{"LSR",Zp},{"RMB4",Zp},
    {"PHA",Imp},{"EOR",Imm},{"LSR",Acc},{"NOP",Nop1},{"JMP",Abs},{"EOR",Abs},{"LSR",Abs},{"BBR4",ZpRel},
    // 5x
    {"BVC",Rel},{"EOR",Izy},{"EOR",Izp},{"NOP",Nop1},{"NOP",Nop2},{"EOR",Zpx},{"LSR",Zpx},{"RMB5",Zp},
    {"CLI",Imp},{"EOR",Absy},{"PHY",Imp},{"NOP",Nop1},{"NOP",Nop3},{"EOR",Absx},{"LSR",Absx},{"BBR5",ZpRel},
    // 6x
    {"RTS",Imp},{"ADC",Izx},{"NOP",Nop2},{"NOP",Nop1},{"STZ",Zp},{"ADC",Zp},{"ROR",Zp},{"RMB6",Zp},
    {"PLA",Imp},{"ADC",Imm},{"ROR",Acc},{"NOP",Nop1},{"JMP",Ind},{"ADC",Abs},{"ROR",Abs},{"BBR6",ZpRel},
    // 7x
    {"BVS",Rel},{"ADC",Izy},{"ADC",Izp},{"NOP",Nop1},{"STZ",Zpx},{"ADC",Zpx},{"ROR",Zpx},{"RMB7",Zp},
    {"SEI",Imp},{"ADC",Absy},{"PLY",Imp},{"NOP",Nop1},{"JMP",Iax},{"ADC",Absx},{"ROR",Absx},{"BBR7",ZpRel},
    // 8x
    {"BRA",Rel},{"STA",Izx},{"NOP",Nop2},{"NOP",Nop1},{"STY",Zp},{"STA",Zp},{"STX",Zp},{"SMB0",Zp},
    {"DEY",Imp},{"BIT",Imm},{"TXA",Imp},{"NOP",Nop1},{"STY",Abs},{"STA",Abs},{"STX",Abs},{"BBS0",ZpRel},
    // 9x
    {"BCC",Rel},{"STA",Izy},{"STA",Izp},{"NOP",Nop1},{"STY",Zpx},{"STA",Zpx},{"STX",Zpy},{"SMB1",Zp},
    {"TYA",Imp},{"STA",Absy},{"TXS",Imp},{"NOP",Nop1},{"STZ",Abs},{"STA",Absx},{"STZ",Absx},{"BBS1",ZpRel},
    // Ax
    {"LDY",Imm},{"LDA",Izx},{"LDX",Imm},{"NOP",Nop1},{"LDY",Zp},{"LDA",Zp},{"LDX",Zp},{"SMB2",Zp},
    {"TAY",Imp},{"LDA",Imm},{"TAX",Imp},{"NOP",Nop1},{"LDY",Abs},{"LDA",Abs},{"LDX",Abs},{"BBS2",ZpRel},
    // Bx
    {"BCS",Rel},{"LDA",Izy},{"LDA",Izp},{"NOP",Nop1},{"LDY",Zpx},{"LDA",Zpx},{"LDX",Zpy},{"SMB3",Zp},
    {"CLV",Imp},{"LDA",Absy},{"TSX",Imp},{"NOP",Nop1},{"LDY",Absx},{"LDA",Absx},{"LDX",Absy},{"BBS3",ZpRel},
    // Cx
    {"CPY",Imm},{"CMP",Izx},{"NOP",Nop2},{"NOP",Nop1},{"CPY",Zp},{"CMP",Zp},{"DEC",Zp},{"SMB4",Zp},
    {"INY",Imp},{"CMP",Imm},{"DEX",Imp},{"WAI",Imp},{"CPY",Abs},{"CMP",Abs},{"DEC",Abs},{"BBS4",ZpRel},
    // Dx
    {"BNE",Rel},{"CMP",Izy},{"CMP",Izp},{"NOP",Nop1},{"NOP",Nop2},{"CMP",Zpx},{"DEC",Zpx},{"SMB5",Zp},
    {"CLD",Imp},{"CMP",Absy},{"PHX",Imp},{"STP",Imp},{"NOP",Nop3},{"CMP",Absx},{"DEC",Absx},{"BBS5",ZpRel},
    // Ex
    {"CPX",Imm},{"SBC",Izx},{"NOP",Nop2},{"NOP",Nop1},{"CPX",Zp},{"SBC",Zp},{"INC",Zp},{"SMB6",Zp},
    {"INX",Imp},{"SBC",Imm},{"NOP",Imp},{"NOP",Nop1},{"CPX",Abs},{"SBC",Abs},{"INC",Abs},{"BBS6",ZpRel},
    // Fx
    {"BEQ",Rel},{"SBC",Izy},{"SBC",Izp},{"NOP",Nop1},{"NOP",Nop2},{"SBC",Zpx},{"INC",Zpx},{"SMB7",Zp},
    {"SED",Imp},{"SBC",Absy},{"PLX",Imp},{"NOP",Nop1},{"NOP",Nop3},{"SBC",Absx},{"INC",Absx},{"BBS7",ZpRel},
};

}  // namespace

W65C02::Disassembly W65C02::disassemble(uint16_t a,
                                        uint8_t (*rd)(void*, uint16_t), void* c) {
    const Op& op = kOps[rd(c, a)];
    const uint8_t b1 = rd(c, uint16_t(a + 1));
    const uint8_t b2 = rd(c, uint16_t(a + 2));
    const unsigned w = unsigned(b1) | (unsigned(b2) << 8);
    char s[48];
    unsigned len = 1;
    switch (op.mode) {
    case Imp: std::snprintf(s, sizeof s, "%s", op.name); break;
    case Acc: std::snprintf(s, sizeof s, "%s A", op.name); break;
    case Imm: std::snprintf(s, sizeof s, "%s #$%02X", op.name, b1); len = 2; break;
    case Zp: std::snprintf(s, sizeof s, "%s $%02X", op.name, b1); len = 2; break;
    case Zpx: std::snprintf(s, sizeof s, "%s $%02X,X", op.name, b1); len = 2; break;
    case Zpy: std::snprintf(s, sizeof s, "%s $%02X,Y", op.name, b1); len = 2; break;
    case Abs: std::snprintf(s, sizeof s, "%s $%04X", op.name, w); len = 3; break;
    case Absx: std::snprintf(s, sizeof s, "%s $%04X,X", op.name, w); len = 3; break;
    case Absy: std::snprintf(s, sizeof s, "%s $%04X,Y", op.name, w); len = 3; break;
    case Ind: std::snprintf(s, sizeof s, "%s ($%04X)", op.name, w); len = 3; break;
    case Iax: std::snprintf(s, sizeof s, "%s ($%04X,X)", op.name, w); len = 3; break;
    case Izx: std::snprintf(s, sizeof s, "%s ($%02X,X)", op.name, b1); len = 2; break;
    case Izy: std::snprintf(s, sizeof s, "%s ($%02X),Y", op.name, b1); len = 2; break;
    case Izp: std::snprintf(s, sizeof s, "%s ($%02X)", op.name, b1); len = 2; break;
    case Rel:
        std::snprintf(s, sizeof s, "%s $%04X", op.name,
                      unsigned(uint16_t(a + 2 + int8_t(b1))));
        len = 2; break;
    case ZpRel:
        std::snprintf(s, sizeof s, "%s $%02X,$%04X", op.name, b1,
                      unsigned(uint16_t(a + 3 + int8_t(b2))));
        len = 3; break;
    case Nop1: std::snprintf(s, sizeof s, "NOP (undefined)"); break;
    case Nop2: std::snprintf(s, sizeof s, "NOP (undefined) $%02X", b1); len = 2; break;
    case Nop3: std::snprintf(s, sizeof s, "NOP (undefined) $%04X", w); len = 3; break;
    }
    return {s, len};
}

}  // namespace happymac
