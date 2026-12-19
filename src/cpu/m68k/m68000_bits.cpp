// m68000_bits.cpp - single operand, shifts, bit operations, bit fields
// references: M68000PRM; MC68000 User's Manual sec. 8, tables 8-6 to 8-8

#include "happymac/cpu/m68k/m68000.hpp"

#include "m68000_internal.hpp"

namespace happymac {

using namespace m68k;

namespace {

uint32_t signBitOf(Size size) {
    return (size == Size::Byte)   ? 0x80u
         : (size == Size::Word)   ? 0x8000u
                                  : 0x80000000u;
}

}  // namespace

// --- single operand (line 4) ---

unsigned M68000::executeSingleOperand(uint16_t opcode, unsigned op) {
    bool sizeOk = false;
    const Size size = decodeStandardSize((opcode >> 6) & 3u, &sizeOk);
    if (!sizeOk) return 0;   // size field 11 is MOVE to/from SR/CCR, or TAS

    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;
    // legal modes decided before extension words are fetched
    // the 68020 TST adds An (word, long), #imm and pc-relative
    const bool addressRegister = eaMode == 1u;
    const bool pcOrImmediate = eaMode == 7u && eaReg >= 2u && eaReg <= 4u;
    if (eaMode == 7u && eaReg > 4u) return 0;                // no such mode
    if (op == 4 && mc68020Family()) {
        if (addressRegister && size == Size::Byte) return 0;
    } else if (addressRegister || pcOrImmediate) {
        return 0;                                            // not data alterable
    }
    const Operand dst = resolve(eaMode, eaReg, size);

    // the 68000 CLR reads its operand; the 68020 does not
    const bool readsOperand = !(op == 1 && mc68020Family());
    const uint32_t value = readsOperand ? readOperand(dst, size) : 0u;
    if (faulted()) return 0;

    const uint32_t signBit = signBitOf(size);
    uint32_t result = 0;
    bool writeBack = true;

    switch (op) {
        case 0: {   // NEGX: 0 - destination - X
            const uint32_t x = (s_.sr & sr::kExtend) ? 1u : 0u;
            result = 0u - value - x;
            const uint32_t r = truncate(result, size);
            const bool borrow = ((value | r) & signBit) != 0;
            const bool overflow = ((value & r) & signBit) != 0;
            uint16_t ccr = s_.sr & static_cast<uint16_t>(
                ~(sr::kExtend | sr::kNegative | sr::kOverflow | sr::kCarry));
            if (r & signBit) ccr |= sr::kNegative;
            if (overflow) ccr |= sr::kOverflow;
            if (borrow) ccr |= static_cast<uint16_t>(sr::kCarry | sr::kExtend);
            // a zero result leaves Z
            if (r != 0) ccr &= static_cast<uint16_t>(~sr::kZero);
            s_.sr = ccr;
            break;
        }
        case 1:     // CLR
            result = 0;
            // N, V, C clear, Z set, X kept
            s_.sr = static_cast<uint16_t>(
                (s_.sr & ~(sr::kNegative | sr::kOverflow | sr::kCarry)) | sr::kZero);
            break;
        case 2: {   // NEG: 0 - destination
            result = 0u - value;
            const uint32_t r = truncate(result, size);
            // NEG: C set unless the result is zero; X = C
            const bool overflow = ((value & r) & signBit) != 0;
            uint16_t ccr = s_.sr & static_cast<uint16_t>(
                ~(sr::kExtend | sr::kNegative | sr::kZero | sr::kOverflow | sr::kCarry));
            if (r & signBit) ccr |= sr::kNegative;
            if (r == 0) ccr |= sr::kZero;
            else ccr |= static_cast<uint16_t>(sr::kCarry | sr::kExtend);
            if (overflow) ccr |= sr::kOverflow;
            s_.sr = ccr;
            break;
        }
        case 3:     // NOT
            result = ~value;
            setLogicalFlags(result, size);
            break;
        case 4:     // TST - reads and sets flags, writes nothing
            result = value;
            setLogicalFlags(result, size);
            writeBack = false;
            break;
        default:
            return 0;
    }

    if (writeBack) {
        writeOperand(dst, size, result);
        if (faulted()) return 0;
    }

    // table 8-6: TST 4; others by size and destination
    const bool toRegister = (dst.mode == EaMode::DataRegister);
    if (op == 4) return 4 + (toRegister ? 0u : eaTime(dst.mode, size));
    if (toRegister) return (size == Size::Long) ? 6u : 4u;
    return (size == Size::Long ? 12u : 8u) + eaTime(dst.mode, size);
}

// --- shifts and rotates ---

uint32_t M68000::shiftOperand(unsigned kind, bool left, uint32_t value,
                              unsigned count, Size size) {
    // M68000PRM, ASL/ASR/LSL/LSR/ROL/ROR/ROXL/ROXR.
    const uint32_t signBit = signBitOf(size);
    uint32_t v = truncate(value, size);

    const bool isRotate = (kind == 3);          // ROL / ROR
    const bool isRotateExtend = (kind == 2);    // ROXL / ROXR
    bool carry = false;
    bool overflow = false;
    bool x = (s_.sr & sr::kExtend) != 0;

    if (count == 0) {
        // zero count: C clear, or X for ROXL/ROXR
        carry = isRotateExtend ? x : false;
    }

    for (unsigned i = 0; i < count; ++i) {
        if (left) {
            const bool msb = (v & signBit) != 0;
            carry = msb;
            v = truncate(v << 1, size);
            if (isRotate) v |= msb ? 1u : 0u;
            if (isRotateExtend) { v |= x ? 1u : 0u; x = msb; }
            // ASL: V if the msb changes during the shift
            if (kind == 0 && (((v & signBit) != 0) != msb)) overflow = true;
        } else {
            const bool lsb = (v & 1u) != 0;
            carry = lsb;
            if (kind == 0) {
                // ASR keeps the sign bit
                const uint32_t sign = v & signBit;
                v = truncate((v >> 1) | sign, size);
            } else {
                v = truncate(v >> 1, size);
                if (isRotate && lsb) v |= signBit;
                if (isRotateExtend) {
                    if (x) v |= signBit;
                    x = lsb;
                }
            }
        }
        if (!isRotate && !isRotateExtend) x = carry;   // AS and LS set X from C
    }

    uint16_t ccr = s_.sr & static_cast<uint16_t>(
        ~(sr::kNegative | sr::kZero | sr::kOverflow | sr::kCarry));
    if (v & signBit) ccr |= sr::kNegative;
    if (v == 0) ccr |= sr::kZero;
    if (overflow) ccr |= sr::kOverflow;
    if (carry) ccr |= sr::kCarry;
    // rotates keep X; others set it for nonzero counts
    if (count != 0 && !isRotate) {
        ccr = static_cast<uint16_t>(ccr & ~sr::kExtend);
        if (x) ccr |= sr::kExtend;
    } else {
        if (s_.sr & sr::kExtend) ccr |= sr::kExtend;
    }
    s_.sr = ccr;
    return v;
}

unsigned M68000::executeShift(uint16_t opcode) {
    const unsigned sizeField = (opcode >> 6) & 3u;

    if (sizeField == 3) {
        // memory form: one bit, word, memory alterable
        const unsigned kind = (opcode >> 9) & 3u;
        if ((opcode >> 11) & 1u) return 0;   // 1110 1xx is not a shift encoding
        const bool left = ((opcode >> 8) & 1u) != 0;
        const unsigned eaMode = (opcode >> 3) & 7u;
        const unsigned eaReg = opcode & 7u;
        const Operand dst = resolve(eaMode, eaReg, Size::Word);
        if (dst.mode == EaMode::DataRegister ||
            dst.mode == EaMode::AddressRegister) return 0;

        const uint32_t value = readOperand(dst, Size::Word);
        if (faulted()) return 0;
        const uint32_t result = shiftOperand(kind, left, value, 1, Size::Word);
        writeOperand(dst, Size::Word, result);
        if (faulted()) return 0;
        return 8 + eaTime(dst.mode, Size::Word);  // table 8-7, memory
    }

    bool sizeOk = false;
    const Size size = decodeStandardSize(sizeField, &sizeOk);
    if (!sizeOk) return 0;

    const bool left = ((opcode >> 8) & 1u) != 0;
    const bool countInRegister = ((opcode >> 5) & 1u) != 0;
    const unsigned kind = (opcode >> 3) & 3u;
    const unsigned dataReg = opcode & 7u;
    const unsigned countField = (opcode >> 9) & 7u;

    // immediate 0 means 8; register count modulo 64
    const unsigned count = countInRegister
        ? static_cast<unsigned>(s_.d[countField] & 63u)
        : (countField == 0 ? 8u : countField);

    const uint32_t result =
        shiftOperand(kind, left, s_.d[dataReg], count, size);
    const uint32_t keep = (size == Size::Long) ? 0u
                        : (size == Size::Word) ? 0xFFFF0000u
                                               : 0xFFFFFF00u;
    s_.d[dataReg] = (s_.d[dataReg] & keep) | truncate(result, size);

    // table 8-7: 6+2n byte/word, 8+2n long
    return (size == Size::Long ? 8u : 6u) + 2u * count;
}

// --- bit manipulation (line 0) ---

unsigned M68000::executeBitOperation(uint16_t opcode, bool dynamic) {
    const unsigned kind = (opcode >> 6) & 3u;   // 0 BTST, 1 BCHG, 2 BCLR, 3 BSET
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    // dynamic with An: that is MOVEP
    if (eaMode == 1) return 0;

    unsigned bitNumber;
    if (dynamic) {
        bitNumber = static_cast<unsigned>(s_.d[(opcode >> 9) & 7u]);
    } else {
        bitNumber = static_cast<unsigned>(fetchWord() & 0xFFu);
        if (faulted()) return 0;
    }

    // register: long, modulo 32; memory: byte, modulo 8
    const bool toRegister = (eaMode == 0);
    const Size size = toRegister ? Size::Long : Size::Byte;
    bitNumber &= toRegister ? 31u : 7u;

    const Operand dst = resolve(eaMode, eaReg, size);
    const uint32_t value = readOperand(dst, size);
    if (faulted()) return 0;

    const uint32_t mask = 1u << bitNumber;

    // Z reflects the bit before the change
    if (value & mask) s_.sr = static_cast<uint16_t>(s_.sr & ~sr::kZero);
    else s_.sr = static_cast<uint16_t>(s_.sr | sr::kZero);

    if (kind != 0) {
        const uint32_t result = (kind == 1) ? (value ^ mask)
                              : (kind == 2) ? (value & ~mask)
                                            : (value | mask);
        writeOperand(dst, size, result);
        if (faulted()) return 0;
    }

    // table 8-8 gives maxima; bit 16 up costs two more
    if (toRegister) {
        const unsigned base = (kind == 0) ? 6u    // BTST is not bit-dependent
                            : (kind == 2) ? 8u    // BCLR
                                          : 6u;   // BCHG, BSET
        const unsigned bitPenalty =
            (kind != 0 && bitNumber >= 16) ? 2u : 0u;
        return base + bitPenalty + (dynamic ? 0u : 4u);
    }
    const unsigned base = (kind == 0) ? 4u : 8u;
    return base + (dynamic ? 0u : 4u) + eaTime(dst.mode, size);
}

// --- bit fields ---

// 68020 bit fields: 1110 1ooo 11, one extension word
// BFFFO's code, $EDC0, is the one slot left
unsigned M68000::executeBitField(uint16_t opcode) {
    if (!hasControlRegisters())
        return raiseException(vec::kIllegalInstruction, true);

    const unsigned operation = (opcode >> 8) & 7u;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    const uint16_t ext = fetchWord();
    if (faulted()) return 0;
    const unsigned dn = (ext >> 12) & 7u;
    const bool offsetInRegister = (ext & 0x0800u) != 0;
    const bool widthInRegister = (ext & 0x0020u) != 0;

    int32_t offset = offsetInRegister
        ? static_cast<int32_t>(s_.d[(ext >> 6) & 7u])
        : static_cast<int32_t>((ext >> 6) & 0x1Fu);
    unsigned width = widthInRegister ? (s_.d[ext & 7u] & 0x1Fu)
                                     : (ext & 0x1Fu);
    if (width == 0) width = 32;              // "a value of zero specifies 32"

    // data register or control modes only
    const bool inRegister = eaMode == 0;
    Address base = 0;
    if (inRegister) {
        // in a register the offset is modulo 32
        offset &= 31;
        if (offset + static_cast<int32_t>(width) > 32)
            width = unsigned(32 - offset);
    } else {
        const Operand ea = resolve(eaMode, eaReg, Size::Long);
        if (ea.mode == EaMode::Invalid || ea.mode == EaMode::DataRegister ||
            ea.mode == EaMode::AddressRegister)
            return raiseException(vec::kIllegalInstruction, true);
        base = ea.address;
    }

    // read the field msb first
    uint32_t field = 0;
    if (inRegister) {
        const uint32_t reg = s_.d[eaReg];
        field = (reg << offset) >> (32 - width);
    } else {
        // only bytes holding part of the field are accessed
        const int32_t firstBit = offset;
        const Address firstByte =
            Address(int32_t(base) + (firstBit >> 3));     // arithmetic shift
        const unsigned bitInByte = unsigned(firstBit & 7);
        const unsigned bytes = (bitInByte + width + 7u) / 8u;
        uint64_t raw = 0;
        for (unsigned i = 0; i < bytes; ++i) {
            raw = (raw << 8) | (readMemory(firstByte + i, Size::Byte) & 0xFFu);
            if (faulted()) return 0;
        }
        const unsigned spare = bytes * 8u - bitInByte - width;
        field = uint32_t((raw >> spare) & (width == 32 ? 0xFFFFFFFFull
                                                       : ((1ull << width) - 1)));
    }

    // N, Z from the field; V, C clear; BFINS tests its source
    uint32_t reported = field;
    uint32_t replacement = field;
    bool writesBack = false;

    switch (operation) {
        case 0: break;                                   // BFTST
        case 1:                                          // BFEXTU
            s_.d[dn] = field;
            break;
        case 2:                                          // BFCHG
            replacement = ~field;
            writesBack = true;
            break;
        case 3: {                                        // BFEXTS
            const unsigned shift = 32u - width;
            s_.d[dn] = uint32_t(int32_t(field << shift) >> shift);
            break;
        }
        case 4:                                          // BFCLR
            replacement = 0;
            writesBack = true;
            break;
        case 5: {                                        // BFFFO
            // the offset of the first one, or offset plus width
            unsigned leading = 0;
            while (leading < width &&
                   (field & (1u << (width - 1u - leading))) == 0)
                ++leading;
            s_.d[dn] = uint32_t(offset + int32_t(leading));
            break;
        }
        case 6:                                          // BFSET
            replacement = 0xFFFFFFFFu;
            writesBack = true;
            break;
        default:                                         // BFINS
            replacement = s_.d[dn];
            reported = replacement;
            writesBack = true;
            break;
    }

    const uint32_t mask =
        width == 32 ? 0xFFFFFFFFu : uint32_t((1ull << width) - 1);
    reported &= mask;
    uint16_t ccr = 0;
    if (reported & (1u << (width - 1u))) ccr |= sr::kNegative;
    if (reported == 0) ccr |= sr::kZero;
    s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) |
                                  (s_.sr & sr::kExtend) | ccr);

    if (!writesBack) return 12;

    replacement &= mask;
    if (inRegister) {
        const uint32_t place = 32u - unsigned(offset) - width;
        const uint32_t clear = mask << place;
        s_.d[eaReg] = (s_.d[eaReg] & ~clear) | (replacement << place);
        return 12;
    }

    const int32_t firstBit = offset;
    const Address firstByte = Address(int32_t(base) + (firstBit >> 3));
    const unsigned bitInByte = unsigned(firstBit & 7);
    const unsigned bytes = (bitInByte + width + 7u) / 8u;
    uint64_t raw = 0;
    for (unsigned i = 0; i < bytes; ++i) {
        raw = (raw << 8) | (readMemory(firstByte + i, Size::Byte) & 0xFFu);
        if (faulted()) return 0;
    }
    const unsigned spare = bytes * 8u - bitInByte - width;
    const uint64_t clear = uint64_t(mask) << spare;
    raw = (raw & ~clear) | (uint64_t(replacement) << spare);
    for (unsigned i = 0; i < bytes; ++i) {
        const unsigned shift = (bytes - 1u - i) * 8u;
        writeMemory(firstByte + i, Size::Byte,
                    uint32_t((raw >> shift) & 0xFFu));
        if (faulted()) return 0;
    }
    return 12;
}

}  // namespace happymac
