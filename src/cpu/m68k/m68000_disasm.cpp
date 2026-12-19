// m68000_disasm.cpp - the 68000 family disassembler
// references: M68000PRM; MC68020 User's Manual 2.2.2

#include "happymac/cpu/m68k/m68000_disasm.hpp"

#include <cstdio>

#include "happymac/cpu/m68k/m68000_ea.hpp"

namespace happymac {
namespace {

// one instruction's words, counted as consumed
class Words {
public:
    Words(Address pc, const std::function<uint16_t(Address)>& read)
        : pc_(pc), read_(read) {}

    uint16_t next() {
        const uint16_t w = read_(pc_ + consumed_);
        consumed_ += 2;
        return w;
    }
    uint32_t nextLong() {
        const uint32_t high = next();
        return (high << 16) | next();
    }
    unsigned consumed() const { return consumed_; }
    Address pc() const { return pc_; }
    // where the next word comes from, for pc-relative
    Address here() const { return pc_ + consumed_; }

private:
    Address pc_;
    unsigned consumed_ = 0;
    const std::function<uint16_t(Address)>& read_;
};

std::string hex(uint32_t v) {
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "$%X", v);
    return buffer;
}

std::string signedHex(int32_t v) {
    if (v < 0) return "-" + hex(static_cast<uint32_t>(-v));
    return hex(static_cast<uint32_t>(v));
}

std::string dataRegister(unsigned n) { return "D" + std::to_string(n); }
std::string addressRegister(unsigned n) {
    return n == 7 ? std::string("A7") : "A" + std::to_string(n);
}

const char* sizeSuffix(Size s) {
    switch (s) {
        case Size::Byte: return ".B";
        case Size::Word: return ".W";
        default: return ".L";
    }
}

// the brief extension word's index register
std::string indexOf(uint16_t extension) {
    const unsigned reg = (extension >> 12) & 7u;
    const std::string name = (extension & 0x8000u) ? addressRegister(reg)
                                                   : dataRegister(reg);
    const unsigned scale = (extension >> 9) & 3u;   // MC68020 and later; 0 on a 68000
    return name + ((extension & 0x0800u) ? ".L" : ".W") +
           (scale ? "*" + std::to_string(1u << scale) : "");
}

// a 68020 full-format extension word (bit 8 set)
std::string fullExtension(uint16_t ext, const std::string& base, Words& w) {
    auto displacement = [&](unsigned sizeField) -> std::string {
        if (sizeField == 2) return signedHex(static_cast<int16_t>(w.next()));
        if (sizeField == 3) return hex(w.nextLong());
        return "";
    };
    const std::string bd = displacement((ext >> 4) & 3u);
    const bool baseSuppressed = (ext & 0x80u) != 0;
    const bool indexSuppressed = (ext & 0x40u) != 0;
    const unsigned iis = ext & 7u;
    std::string inner;
    auto add = [&](const std::string& part) {
        if (part.empty()) return;
        if (!inner.empty()) inner += ",";
        inner += part;
    };
    add(bd);
    add(baseSuppressed ? (base == "PC" ? "ZPC" : "") : base);
    if (iis == 0) {
        if (!indexSuppressed) add(indexOf(ext));
        return "(" + (inner.empty() ? std::string("0") : inner) + ")";
    }
    // memory indirect: preindexed 1-3, postindexed 5-7
    const bool post = (iis & 4u) != 0;
    if (!indexSuppressed && !post) add(indexOf(ext));
    std::string out = "([" + (inner.empty() ? std::string("0") : inner) + "]";
    if (!indexSuppressed && post) out += "," + indexOf(ext);
    const std::string od = displacement(iis & 3u);
    if (!od.empty()) out += "," + od;
    return out + ")";
}

// one effective address and its extension words
std::string effectiveAddress(unsigned modeField, unsigned regField, Size size,
                             Words& w) {
    switch (decodeEaMode(modeField, regField)) {
        case EaMode::DataRegister: return dataRegister(regField);
        case EaMode::AddressRegister: return addressRegister(regField);
        case EaMode::Indirect: return "(" + addressRegister(regField) + ")";
        case EaMode::PostIncrement: return "(" + addressRegister(regField) + ")+";
        case EaMode::PreDecrement: return "-(" + addressRegister(regField) + ")";
        case EaMode::Displacement: {
            const int16_t d = static_cast<int16_t>(w.next());
            return "(" + signedHex(d) + "," + addressRegister(regField) + ")";
        }
        case EaMode::Indexed: {
            const uint16_t ext = w.next();
            if (ext & 0x100u) return fullExtension(ext, addressRegister(regField), w);
            const int8_t d = static_cast<int8_t>(ext & 0xFFu);
            return "(" + signedHex(d) + "," + addressRegister(regField) + "," +
                   indexOf(ext) + ")";
        }
        case EaMode::AbsoluteShort: {
            const int16_t a = static_cast<int16_t>(w.next());
            // short absolute addresses are sign-extended
            return hex(static_cast<uint32_t>(static_cast<int32_t>(a))) + ".W";
        }
        case EaMode::AbsoluteLong: return hex(w.nextLong()) + ".L";
        case EaMode::PcDisplacement: {
            const Address at = w.here();
            const int16_t d = static_cast<int16_t>(w.next());
            return "(" + signedHex(d) + ",PC)" +
                   " {" + hex(static_cast<uint32_t>(at + d)) + "}";
        }
        case EaMode::PcIndexed: {
            const Address at = w.here();
            const uint16_t ext = w.next();
            if (ext & 0x100u) return fullExtension(ext, "PC", w) + " {from " + hex(at) + "}";
            const int8_t d = static_cast<int8_t>(ext & 0xFFu);
            return "(" + signedHex(d) + ",PC," + indexOf(ext) + ")" +
                   " {" + hex(static_cast<uint32_t>(at + d)) + "}";
        }
        case EaMode::Immediate: {
            if (size == Size::Long) return "#" + hex(w.nextLong());
            const uint16_t v = w.next();
            // a byte immediate fills a word
            return "#" + hex(size == Size::Byte ? (v & 0xFFu) : v);
        }
        default: return "???";
    }
}

const char* kConditions[16] = {"T",  "F",  "HI", "LS", "CC", "CS", "NE", "EQ",
                               "VC", "VS", "PL", "MI", "GE", "LT", "GT", "LE"};

Size standardSize(unsigned field, bool* ok) {
    *ok = true;
    switch (field) {
        case 0: return Size::Byte;
        case 1: return Size::Word;
        case 2: return Size::Long;
        default: *ok = false; return Size::Word;
    }
}

// MOVEM's list as ranges; reversed for -(An)
std::string registerList(uint16_t mask, bool predecrement) {
    std::string out;
    auto append = [&](const std::string& name) {
        if (!out.empty()) out += "/";
        out += name;
    };
    for (unsigned half = 0; half < 2; ++half) {
        unsigned run = 0;
        for (unsigned i = 0; i <= 8; ++i) {
            const unsigned bit = half * 8 + i;
            const unsigned index = predecrement ? 15 - bit : bit;
            const bool set = i < 8 && (mask & (1u << index)) != 0;
            if (set) {
                if (run == 0) run = i + 1;   // one-based so 0 means "no run"
                continue;
            }
            if (run == 0) continue;
            const unsigned first = run - 1, last = i - 1;
            const auto name = [&](unsigned n) {
                return half ? addressRegister(n) : dataRegister(n);
            };
            if (first == last) append(name(first));
            else append(name(first) + "-" + name(last));
            run = 0;
        }
    }
    return out.empty() ? std::string("<none>") : out;
}

std::string two(const std::string& mnemonic, const std::string& a,
                const std::string& b) {
    return mnemonic + " " + a + "," + b;
}

std::string decode(Words& w) {
    const uint16_t op = w.next();
    const unsigned line = (op >> 12) & 0xFu;
    const unsigned reg = (op >> 9) & 7u;
    const unsigned modeField = (op >> 3) & 7u;
    const unsigned regField = op & 7u;
    bool ok = false;

    // --- lines 1-3: move and movea ---
    if (line == 1 || line == 2 || line == 3) {
        const Size size = line == 1 ? Size::Byte
                                    : (line == 3 ? Size::Word : Size::Long);
        const std::string source = effectiveAddress(modeField, regField, size, w);
        const unsigned destMode = (op >> 6) & 7u;
        const std::string dest = effectiveAddress(destMode, reg, size, w);
        const bool movea = destMode == 1;
        return two(std::string(movea ? "MOVEA" : "MOVE") + sizeSuffix(size),
                   source, dest);
    }

    // --- line 7: moveq ---
    if (line == 7 && (op & 0x0100u) == 0)
        return two("MOVEQ", "#" + signedHex(static_cast<int8_t>(op & 0xFFu)),
                   dataRegister(reg));

    // --- line 0: immediates, bit operations, movep ---
    if (line == 0) {
        if ((op & 0x0100u) && modeField == 1u) {
            const int16_t d = static_cast<int16_t>(w.next());
            const bool toMemory = (op & 0x0080u) != 0;
            const Size size = (op & 0x0040u) ? Size::Long : Size::Word;
            const std::string mem =
                "(" + signedHex(d) + "," + addressRegister(regField) + ")";
            const std::string dn = dataRegister(reg);
            return two(std::string("MOVEP") + sizeSuffix(size),
                       toMemory ? dn : mem, toMemory ? mem : dn);
        }
        static const char* kBit[4] = {"BTST", "BCHG", "BCLR", "BSET"};
        if (op & 0x0100u) {
            const std::string name = kBit[(op >> 6) & 3u];
            const std::string ea = effectiveAddress(modeField, regField,
                                                    Size::Byte, w);
            return two(name, dataRegister(reg), ea);
        }
        if ((op & 0xFF00u) == 0x0800u) {
            const std::string name = kBit[(op >> 6) & 3u];
            const uint16_t number = w.next();
            const std::string ea = effectiveAddress(modeField, regField,
                                                    Size::Byte, w);
            return two(name, "#" + hex(number & 0xFFu), ea);
        }
        static const char* kImmediate[8] = {"ORI",  "ANDI", "SUBI", "ADDI",
                                            "???",  "EORI", "CMPI", "???"};
        const Size size = standardSize((op >> 6) & 3u, &ok);
        if (!ok) return "???";
        const std::string name = kImmediate[reg];
        if (modeField == 7u && regField == 4u &&
            (reg == 0 || reg == 1 || reg == 5)) {
            // ORI, ANDI, EORI to CCR or SR
            const bool toSr = size == Size::Word;
            const uint16_t value = w.next();
            return two(name + (toSr ? ".W" : ".B"),
                       "#" + hex(toSr ? value : (value & 0xFFu)),
                       toSr ? "SR" : "CCR");
        }
        const std::string immediate = effectiveAddress(7, 4, size, w);
        const std::string ea = effectiveAddress(modeField, regField, size, w);
        return two(name + sizeSuffix(size), immediate, ea);
    }

    // --- line 4: single operand and the rest ---
    if (line == 4) {
        // not contiguous: $4800 is NBCD
        const unsigned high = op & 0xFF00u;
        const char* single = nullptr;
        switch (high) {
            case 0x4000: single = "NEGX"; break;
            case 0x4200: single = "CLR";  break;
            case 0x4400: single = "NEG";  break;
            case 0x4600: single = "NOT";  break;
            case 0x4A00: single = "TST";  break;
            default: break;
        }
        if (single) {
            const Size size = standardSize((op >> 6) & 3u, &ok);
            if (ok) {
                const std::string ea = effectiveAddress(modeField, regField,
                                                        size, w);
                return std::string(single) + sizeSuffix(size) + " " + ea;
            }
            // size 11: MOVE from/to SR or CCR, or TAS
            if (high == 0x4000)
                return "MOVE.W SR," + effectiveAddress(modeField, regField,
                                                       Size::Word, w);
            if (high == 0x4200)     // MC68010 on (M68000PRM 4-121)
                return "MOVE.W CCR," + effectiveAddress(modeField, regField,
                                                        Size::Word, w);
            if (high == 0x4400)
                return two("MOVE.B",
                           effectiveAddress(modeField, regField, Size::Byte, w),
                           "CCR");
            if (high == 0x4600)
                return two("MOVE.W",
                           effectiveAddress(modeField, regField, Size::Word, w),
                           "SR");
            if (high == 0x4A00) {
                if ((op & 0xFFFFu) == 0x4AFCu) return "ILLEGAL";
                return "TAS " + effectiveAddress(modeField, regField,
                                                 Size::Byte, w);
            }
        }
        if ((op & 0xF1C0u) == 0x4180u)
            return two("CHK.W", effectiveAddress(modeField, regField,
                                                 Size::Word, w),
                       dataRegister(reg));
        // LINK.L sits in NBCD's pattern, mode 001
        if ((op & 0xFFF8u) == 0x4808u) {
            const int32_t d = static_cast<int32_t>(w.nextLong());
            return two("LINK.L", addressRegister(regField), "#" + signedHex(d));
        }
        if ((op & 0xFFC0u) == 0x4800u)
            return "NBCD " + effectiveAddress(modeField, regField, Size::Byte, w);
        if ((op & 0xFFF8u) == 0x4840u)
            return "SWAP " + dataRegister(regField);
        // EXTB.L before LEA, which would claim it
        if ((op & 0xFFF8u) == 0x49C0u)
            return "EXTB.L " + dataRegister(regField);
        if ((op & 0xFFB8u) == 0x4880u)
            return std::string("EXT") +
                   sizeSuffix((op & 0x0040u) ? Size::Long : Size::Word) + " " +
                   dataRegister(regField);
        if ((op & 0xFB80u) == 0x4880u) {
            const Size size = (op & 0x0040u) ? Size::Long : Size::Word;
            const uint16_t mask = w.next();
            const bool toRegisters = (op & 0x0400u) != 0;
            const std::string list =
                registerList(mask, decodeEaMode(modeField, regField) ==
                                       EaMode::PreDecrement);
            const std::string ea = effectiveAddress(modeField, regField, size, w);
            return two(std::string("MOVEM") + sizeSuffix(size),
                       toRegisters ? ea : list, toRegisters ? list : ea);
        }
        if ((op & 0xFFC0u) == 0x4840u)
            return "PEA " + effectiveAddress(modeField, regField, Size::Long, w);
        if ((op & 0xF1C0u) == 0x41C0u)
            return two("LEA", effectiveAddress(modeField, regField,
                                               Size::Long, w),
                       addressRegister(reg));
        if ((op & 0xFFC0u) == 0x4E80u)
            return "JSR " + effectiveAddress(modeField, regField, Size::Long, w);
        if ((op & 0xFFC0u) == 0x4EC0u)
            return "JMP " + effectiveAddress(modeField, regField, Size::Long, w);
        if ((op & 0xFFF0u) == 0x4E40u)
            return "TRAP #" + hex(op & 0xFu);
        if ((op & 0xFFF8u) == 0x4E50u) {
            const int16_t d = static_cast<int16_t>(w.next());
            return two("LINK", addressRegister(regField), "#" + signedHex(d));
        }
        if ((op & 0xFFF8u) == 0x4E58u)
            return "UNLK " + addressRegister(regField);
        if ((op & 0xFFF8u) == 0x4E60u)
            return two("MOVE.L", addressRegister(regField), "USP");
        if ((op & 0xFFF8u) == 0x4E68u)
            return two("MOVE.L", "USP", addressRegister(regField));
        switch (op) {
            case 0x4E70: return "RESET";
            case 0x4E71: return "NOP";
            case 0x4E72: return "STOP #" + hex(w.next());
            case 0x4E73: return "RTE";
            // RTD carries a displacement word
            case 0x4E74: return "RTD #" + hex(w.next());
            case 0x4E75: return "RTS";
            case 0x4E76: return "TRAPV";
            case 0x4E77: return "RTR";
            default: break;
        }
        return "???";
    }

    // --- line 5: addq, subq, dbcc, scc ---
    if (line == 5) {
        const unsigned condition = (op >> 8) & 0xFu;
        if (((op >> 6) & 3u) == 3u) {
            if (modeField == 1u) {
                const Address at = w.here();
                const int16_t d = static_cast<int16_t>(w.next());
                return two(std::string("DB") + kConditions[condition],
                           dataRegister(regField),
                           hex(static_cast<uint32_t>(at + d)));
            }
            return std::string("S") + kConditions[condition] + " " +
                   effectiveAddress(modeField, regField, Size::Byte, w);
        }
        const Size size = standardSize((op >> 6) & 3u, &ok);
        if (!ok) return "???";
        const unsigned count = reg == 0 ? 8 : reg;
        const std::string ea = effectiveAddress(modeField, regField, size, w);
        return two(std::string((op & 0x0100u) ? "SUBQ" : "ADDQ") +
                       sizeSuffix(size),
                   "#" + hex(count), ea);
    }

    // --- line 6: bra, bsr, bcc ---
    if (line == 6) {
        const unsigned condition = (op >> 8) & 0xFu;
        const int8_t byte = static_cast<int8_t>(op & 0xFFu);
        const Address at = w.here();
        int32_t displacement = byte;
        std::string suffix = ".S";
        if (byte == 0) {
            displacement = static_cast<int16_t>(w.next());
            suffix = ".W";
        }
        const std::string name = condition == 0   ? "BRA"
                                 : condition == 1 ? "BSR"
                                                  : std::string("B") +
                                                        kConditions[condition];
        return name + suffix + " " +
               hex(static_cast<uint32_t>(at + displacement));
    }

    // --- line e: shifts and rotates ---
    if (line == 0xE) {
        static const char* kShift[4] = {"AS", "LS", "ROX", "RO"};
        const char* direction = (op & 0x0100u) ? "L" : "R";
        if (((op >> 6) & 3u) == 3u) {
            const std::string name =
                std::string(kShift[(op >> 9) & 3u]) + direction + ".W";
            return name + " " + effectiveAddress(modeField, regField,
                                                 Size::Word, w);
        }
        const Size size = standardSize((op >> 6) & 3u, &ok);
        if (!ok) return "???";
        const std::string name =
            std::string(kShift[(op >> 3) & 3u]) + direction + sizeSuffix(size);
        const bool byRegister = (op & 0x0020u) != 0;
        const unsigned count = reg == 0 && !byRegister ? 8 : reg;
        return two(name, byRegister ? dataRegister(reg) : "#" + hex(count),
                   dataRegister(regField));
    }

    // --- lines 8-d: the alu group ---
    const unsigned opmode = (op >> 6) & 7u;
    if (line == 0xC) {
        // EXG: bits 8-3 are 101000, 101001 or 110001
        const unsigned exgMode = (op >> 3) & 0x3Fu;
        if (exgMode == 0x28)
            return two("EXG", dataRegister(reg), dataRegister(regField));
        if (exgMode == 0x29)
            return two("EXG", addressRegister(reg), addressRegister(regField));
        if (exgMode == 0x31)
            return two("EXG", dataRegister(reg), addressRegister(regField));
    }
    if ((line == 0xD || line == 0x9) && opmode >= 4 && opmode <= 6 &&
        (modeField == 0 || modeField == 1)) {
        bool sizeOk = false;
        const Size size = standardSize(opmode - 4, &sizeOk);
        if (!sizeOk) return "???";
        const std::string name =
            std::string(line == 0x9 ? "SUBX" : "ADDX") + sizeSuffix(size);
        if (modeField == 0)
            return two(name, dataRegister(regField), dataRegister(reg));
        return two(name, "-(" + addressRegister(regField) + ")",
                   "-(" + addressRegister(reg) + ")");
    }
    if (line == 0xB && opmode >= 4 && opmode <= 6 && modeField == 1u) {
        bool sizeOk = false;
        const Size size = standardSize(opmode - 4, &sizeOk);
        if (!sizeOk) return "???";
        return two(std::string("CMPM") + sizeSuffix(size),
                   "(" + addressRegister(regField) + ")+",
                   "(" + addressRegister(reg) + ")+");
    }
    if (line == 0xC && opmode == 3)
        return two("MULU.W", effectiveAddress(modeField, regField, Size::Word, w),
                   dataRegister(reg));
    if (line == 0xC && opmode == 7)
        return two("MULS.W", effectiveAddress(modeField, regField, Size::Word, w),
                   dataRegister(reg));
    if (line == 0x8 && opmode == 3)
        return two("DIVU.W", effectiveAddress(modeField, regField, Size::Word, w),
                   dataRegister(reg));
    if (line == 0x8 && opmode == 7)
        return two("DIVS.W", effectiveAddress(modeField, regField, Size::Word, w),
                   dataRegister(reg));
    if ((line == 0xC || line == 0x8) && opmode == 4 &&
        (modeField == 0 || modeField == 1)) {
        const char* name = line == 0xC ? "ABCD" : "SBCD";
        if (modeField == 0)
            return two(name, dataRegister(regField), dataRegister(reg));
        return two(name, "-(" + addressRegister(regField) + ")",
                   "-(" + addressRegister(reg) + ")");
    }
    if (line == 8 || line == 9 || line == 0xB || line == 0xC || line == 0xD) {
        static const char* kAlu[16] = {};
        const char* name = line == 8   ? "OR"
                           : line == 9 ? "SUB"
                           : line == 0xB ? "CMP"
                           : line == 0xC ? "AND"
                                         : "ADD";
        (void)kAlu;
        // opmodes 3 and 7 on lines 9, b, d: address forms
        if (opmode == 3 || opmode == 7) {
            if (line == 9 || line == 0xB || line == 0xD) {
                const Size size = opmode == 3 ? Size::Word : Size::Long;
                const std::string ea = effectiveAddress(modeField, regField,
                                                        size, w);
                return two(std::string(name) + "A" + sizeSuffix(size), ea,
                           addressRegister(reg));
            }
            return "???";
        }
        bool sizeOk = false;
        const Size size = standardSize(opmode & 3u, &sizeOk);
        if (!sizeOk) return "???";
        const bool toMemory = (opmode & 4u) != 0;
        // line b to memory is EOR
        if (line == 0xB && toMemory) {
            const std::string ea = effectiveAddress(modeField, regField, size, w);
            return two(std::string("EOR") + sizeSuffix(size), dataRegister(reg),
                       ea);
        }
        const std::string ea = effectiveAddress(modeField, regField, size, w);
        return two(std::string(name) + sizeSuffix(size),
                   toMemory ? dataRegister(reg) : ea,
                   toMemory ? ea : dataRegister(reg));
    }

    // lines a and f: emulator traps
    if (line == 0xA) return "LINE-A " + hex(op);
    if (line == 0xF) return "LINE-F " + hex(op);
    return "???";
}

}  // namespace

Disassembly disassemble(Address pc,
                        const std::function<uint16_t(Address)>& readWord) {
    Words w(pc, readWord);
    Disassembly out;
    out.text = decode(w);
    out.length = w.consumed();
    return out;
}

}  // namespace happymac
