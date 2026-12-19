// m740_disasm.cpp - the melps 740 disassembler
// references: Series 740 User's Manual (Software) 3.1, appendix 3

#include "happymac/cpu/m740/m740.hpp"

#include <cstdio>

namespace happymac {

namespace {

// Addressing modes, 740 manual 3.1.
enum class Mode {
    None, Imp, Acc, Imm, Zp, Zpx, Zpy, Abs, Absx, Absy, Indx, Indy, Ind,
    Zpind, Rel, Sp, Ldm, BitA, BitZp, BitARel, BitZpRel,
};

struct Entry { const char* mnemonic; Mode mode; };

// The rows of Appendix 3's hexadecimal code table, less the bit columns
// (3, 7, B, F), which `disassemble` decodes arithmetically.
Entry entry(uint8_t op) {
    switch (op) {
    case 0x00: return {"BRK", Mode::Imp};  case 0x01: return {"ORA", Mode::Indx};
    case 0x02: return {"JSR", Mode::Zpind}; case 0x05: return {"ORA", Mode::Zp};
    case 0x06: return {"ASL", Mode::Zp};   case 0x08: return {"PHP", Mode::Imp};
    case 0x09: return {"ORA", Mode::Imm};  case 0x0A: return {"ASL", Mode::Acc};
    case 0x0D: return {"ORA", Mode::Abs};  case 0x0E: return {"ASL", Mode::Abs};
    case 0x10: return {"BPL", Mode::Rel};  case 0x11: return {"ORA", Mode::Indy};
    case 0x12: return {"CLT", Mode::Imp};  case 0x15: return {"ORA", Mode::Zpx};
    case 0x16: return {"ASL", Mode::Zpx};  case 0x18: return {"CLC", Mode::Imp};
    case 0x19: return {"ORA", Mode::Absy}; case 0x1A: return {"DEC", Mode::Acc};
    case 0x1D: return {"ORA", Mode::Absx}; case 0x1E: return {"ASL", Mode::Absx};
    case 0x20: return {"JSR", Mode::Abs};  case 0x21: return {"AND", Mode::Indx};
    case 0x22: return {"JSR", Mode::Sp};   case 0x24: return {"BIT", Mode::Zp};
    case 0x25: return {"AND", Mode::Zp};   case 0x26: return {"ROL", Mode::Zp};
    case 0x28: return {"PLP", Mode::Imp};  case 0x29: return {"AND", Mode::Imm};
    case 0x2A: return {"ROL", Mode::Acc};  case 0x2C: return {"BIT", Mode::Abs};
    case 0x2D: return {"AND", Mode::Abs};  case 0x2E: return {"ROL", Mode::Abs};
    case 0x30: return {"BMI", Mode::Rel};  case 0x31: return {"AND", Mode::Indy};
    case 0x32: return {"SET", Mode::Imp};  case 0x35: return {"AND", Mode::Zpx};
    case 0x36: return {"ROL", Mode::Zpx};  case 0x38: return {"SEC", Mode::Imp};
    case 0x39: return {"AND", Mode::Absy}; case 0x3A: return {"INC", Mode::Acc};
    case 0x3C: return {"LDM", Mode::Ldm};  case 0x3D: return {"AND", Mode::Absx};
    case 0x3E: return {"ROL", Mode::Absx}; case 0x40: return {"RTI", Mode::Imp};
    case 0x41: return {"EOR", Mode::Indx}; case 0x42: return {"STP", Mode::Imp};
    case 0x44: return {"COM", Mode::Zp};   case 0x45: return {"EOR", Mode::Zp};
    case 0x46: return {"LSR", Mode::Zp};   case 0x48: return {"PHA", Mode::Imp};
    case 0x49: return {"EOR", Mode::Imm};  case 0x4A: return {"LSR", Mode::Acc};
    case 0x4C: return {"JMP", Mode::Abs};  case 0x4D: return {"EOR", Mode::Abs};
    case 0x4E: return {"LSR", Mode::Abs};  case 0x50: return {"BVC", Mode::Rel};
    case 0x51: return {"EOR", Mode::Indy}; case 0x55: return {"EOR", Mode::Zpx};
    case 0x56: return {"LSR", Mode::Zpx};  case 0x58: return {"CLI", Mode::Imp};
    case 0x59: return {"EOR", Mode::Absy}; case 0x5D: return {"EOR", Mode::Absx};
    case 0x5E: return {"LSR", Mode::Absx}; case 0x60: return {"RTS", Mode::Imp};
    case 0x61: return {"ADC", Mode::Indx}; case 0x64: return {"TST", Mode::Zp};
    case 0x65: return {"ADC", Mode::Zp};   case 0x66: return {"ROR", Mode::Zp};
    case 0x68: return {"PLA", Mode::Imp};  case 0x69: return {"ADC", Mode::Imm};
    case 0x6A: return {"ROR", Mode::Acc};  case 0x6C: return {"JMP", Mode::Ind};
    case 0x6D: return {"ADC", Mode::Abs};  case 0x6E: return {"ROR", Mode::Abs};
    case 0x70: return {"BVS", Mode::Rel};  case 0x71: return {"ADC", Mode::Indy};
    case 0x75: return {"ADC", Mode::Zpx};  case 0x76: return {"ROR", Mode::Zpx};
    case 0x78: return {"SEI", Mode::Imp};  case 0x79: return {"ADC", Mode::Absy};
    case 0x7D: return {"ADC", Mode::Absx}; case 0x7E: return {"ROR", Mode::Absx};
    case 0x80: return {"BRA", Mode::Rel};  case 0x81: return {"STA", Mode::Indx};
    case 0x82: return {"RRF", Mode::Zp};   case 0x84: return {"STY", Mode::Zp};
    case 0x85: return {"STA", Mode::Zp};   case 0x86: return {"STX", Mode::Zp};
    case 0x88: return {"DEY", Mode::Imp};  case 0x8A: return {"TXA", Mode::Imp};
    case 0x8C: return {"STY", Mode::Abs};  case 0x8D: return {"STA", Mode::Abs};
    case 0x8E: return {"STX", Mode::Abs};  case 0x90: return {"BCC", Mode::Rel};
    case 0x91: return {"STA", Mode::Indy}; case 0x94: return {"STY", Mode::Zpx};
    case 0x95: return {"STA", Mode::Zpx};  case 0x96: return {"STX", Mode::Zpy};
    case 0x98: return {"TYA", Mode::Imp};  case 0x99: return {"STA", Mode::Absy};
    case 0x9A: return {"TXS", Mode::Imp};  case 0x9D: return {"STA", Mode::Absx};
    case 0xA0: return {"LDY", Mode::Imm};  case 0xA1: return {"LDA", Mode::Indx};
    case 0xA2: return {"LDX", Mode::Imm};  case 0xA4: return {"LDY", Mode::Zp};
    case 0xA5: return {"LDA", Mode::Zp};   case 0xA6: return {"LDX", Mode::Zp};
    case 0xA8: return {"TAY", Mode::Imp};  case 0xA9: return {"LDA", Mode::Imm};
    case 0xAA: return {"TAX", Mode::Imp};  case 0xAC: return {"LDY", Mode::Abs};
    case 0xAD: return {"LDA", Mode::Abs};  case 0xAE: return {"LDX", Mode::Abs};
    case 0xB0: return {"BCS", Mode::Rel};  case 0xB1: return {"LDA", Mode::Indy};
    case 0xB2: return {"JMP", Mode::Zpind}; case 0xB4: return {"LDY", Mode::Zpx};
    case 0xB5: return {"LDA", Mode::Zpx};  case 0xB6: return {"LDX", Mode::Zpy};
    case 0xB8: return {"CLV", Mode::Imp};  case 0xB9: return {"LDA", Mode::Absy};
    case 0xBA: return {"TSX", Mode::Imp};  case 0xBC: return {"LDY", Mode::Absx};
    case 0xBD: return {"LDA", Mode::Absx}; case 0xBE: return {"LDX", Mode::Absy};
    case 0xC0: return {"CPY", Mode::Imm};  case 0xC1: return {"CMP", Mode::Indx};
    case 0xC2: return {"WIT", Mode::Imp};  case 0xC4: return {"CPY", Mode::Zp};
    case 0xC5: return {"CMP", Mode::Zp};   case 0xC6: return {"DEC", Mode::Zp};
    case 0xC8: return {"INY", Mode::Imp};  case 0xC9: return {"CMP", Mode::Imm};
    case 0xCA: return {"DEX", Mode::Imp};  case 0xCC: return {"CPY", Mode::Abs};
    case 0xCD: return {"CMP", Mode::Abs};  case 0xCE: return {"DEC", Mode::Abs};
    case 0xD0: return {"BNE", Mode::Rel};  case 0xD1: return {"CMP", Mode::Indy};
    case 0xD5: return {"CMP", Mode::Zpx};  case 0xD6: return {"DEC", Mode::Zpx};
    case 0xD8: return {"CLD", Mode::Imp};  case 0xD9: return {"CMP", Mode::Absy};
    case 0xDD: return {"CMP", Mode::Absx}; case 0xDE: return {"DEC", Mode::Absx};
    case 0xE0: return {"CPX", Mode::Imm};  case 0xE1: return {"SBC", Mode::Indx};
    case 0xE4: return {"CPX", Mode::Zp};   case 0xE5: return {"SBC", Mode::Zp};
    case 0xE6: return {"INC", Mode::Zp};   case 0xE8: return {"INX", Mode::Imp};
    case 0xE9: return {"SBC", Mode::Imm};  case 0xEA: return {"NOP", Mode::Imp};
    case 0xEC: return {"CPX", Mode::Abs};  case 0xED: return {"SBC", Mode::Abs};
    case 0xEE: return {"INC", Mode::Abs};  case 0xF0: return {"BEQ", Mode::Rel};
    case 0xF1: return {"SBC", Mode::Indy}; case 0xF5: return {"SBC", Mode::Zpx};
    case 0xF6: return {"INC", Mode::Zpx};  case 0xF8: return {"SED", Mode::Imp};
    case 0xF9: return {"SBC", Mode::Absy}; case 0xFD: return {"SBC", Mode::Absx};
    case 0xFE: return {"INC", Mode::Absx};
    default: break;
    }
    const unsigned low = op & 0x0Fu;
    const bool clear = (op & 0x10u) != 0;
    if (low == 0x3) return {clear ? "BBC" : "BBS", Mode::BitARel};
    if (low == 0x7) return {clear ? "BBC" : "BBS", Mode::BitZpRel};
    if (low == 0xB) return {clear ? "CLB" : "SEB", Mode::BitA};
    if (low == 0xF) return {clear ? "CLB" : "SEB", Mode::BitZp};
    return {"???", Mode::None};
}

}  // namespace

M740::Disassembly M740::disassemble(uint16_t address,
                                    uint8_t (*read)(void*, uint16_t),
                                    void* ctx) {
    const uint8_t op = read(ctx, address);
    const Entry e = entry(op);
    auto b = [&](unsigned i) { return read(ctx, uint16_t(address + i)); };
    auto rel = [&](unsigned length, uint8_t offset) {
        return unsigned(uint16_t(address + length + int8_t(offset)));
    };
    const unsigned bit = op >> 5;
    char text[64];
    unsigned length = 1;
    switch (e.mode) {
    case Mode::None: std::snprintf(text, sizeof text, "??? ($%02X)", op); break;
    case Mode::Imp: std::snprintf(text, sizeof text, "%s", e.mnemonic); break;
    case Mode::Acc: std::snprintf(text, sizeof text, "%s A", e.mnemonic); break;
    case Mode::Imm: length = 2; std::snprintf(text, sizeof text, "%s #$%02X", e.mnemonic, b(1)); break;
    case Mode::Zp: length = 2; std::snprintf(text, sizeof text, "%s $%02X", e.mnemonic, b(1)); break;
    case Mode::Zpx: length = 2; std::snprintf(text, sizeof text, "%s $%02X,X", e.mnemonic, b(1)); break;
    case Mode::Zpy: length = 2; std::snprintf(text, sizeof text, "%s $%02X,Y", e.mnemonic, b(1)); break;
    case Mode::Indx: length = 2; std::snprintf(text, sizeof text, "%s ($%02X,X)", e.mnemonic, b(1)); break;
    case Mode::Indy: length = 2; std::snprintf(text, sizeof text, "%s ($%02X),Y", e.mnemonic, b(1)); break;
    case Mode::Zpind: length = 2; std::snprintf(text, sizeof text, "%s ($%02X)", e.mnemonic, b(1)); break;
    case Mode::Sp: length = 2; std::snprintf(text, sizeof text, "%s \\$FF%02X", e.mnemonic, b(1)); break;
    case Mode::Rel: length = 2; std::snprintf(text, sizeof text, "%s $%04X", e.mnemonic, rel(2, b(1))); break;
    case Mode::Abs: length = 3; std::snprintf(text, sizeof text, "%s $%02X%02X", e.mnemonic, b(2), b(1)); break;
    case Mode::Absx: length = 3; std::snprintf(text, sizeof text, "%s $%02X%02X,X", e.mnemonic, b(2), b(1)); break;
    case Mode::Absy: length = 3; std::snprintf(text, sizeof text, "%s $%02X%02X,Y", e.mnemonic, b(2), b(1)); break;
    case Mode::Ind: length = 3; std::snprintf(text, sizeof text, "%s ($%02X%02X)", e.mnemonic, b(2), b(1)); break;
    case Mode::Ldm: length = 3; std::snprintf(text, sizeof text, "%s #$%02X,$%02X", e.mnemonic, b(1), b(2)); break;
    case Mode::BitA: std::snprintf(text, sizeof text, "%s %u,A", e.mnemonic, bit); break;
    case Mode::BitZp: length = 2; std::snprintf(text, sizeof text, "%s %u,$%02X", e.mnemonic, bit, b(1)); break;
    case Mode::BitARel: length = 2; std::snprintf(text, sizeof text, "%s %u,A,$%04X", e.mnemonic, bit, rel(2, b(1))); break;
    case Mode::BitZpRel: length = 3; std::snprintf(text, sizeof text, "%s %u,$%02X,$%04X", e.mnemonic, bit, b(1), rel(3, b(2))); break;
    }
    return {text, length};
}

}  // namespace happymac
