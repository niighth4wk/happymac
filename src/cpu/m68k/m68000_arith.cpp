// m68000_arith.cpp - multiprecision, multiply, divide, bcd, chk, movep
// references: M68000PRM; MC68000 User's Manual sec. 8, tables 8-4, 8-11 to 8-14

#include "happymac/cpu/m68k/m68000.hpp"

#include "m68000_internal.hpp"

namespace happymac {

using namespace m68k;

namespace {

// placeholder; finish charges the model's own table
constexpr unsigned kUntimedCycles = 1;

uint32_t signBitOf(Size size) {
    return (size == Size::Byte)   ? 0x80u
         : (size == Size::Word)   ? 0x8000u
                                  : 0x80000000u;
}

}  // namespace

// --- addx / subx / cmpm ---

unsigned M68000::executeExtendedArithmetic(uint16_t opcode, bool subtract) {
    bool sizeOk = false;
    const Size size = decodeStandardSize((opcode >> 6) & 3u, &sizeOk);
    if (!sizeOk) return 0;

    const unsigned rx = (opcode >> 9) & 7u;      // destination
    const unsigned ry = opcode & 7u;             // source
    const bool memoryForm = ((opcode >> 3) & 1u) != 0;

    uint32_t src = 0, dst = 0;
    Address dstAddress = 0;

    if (memoryForm) {
        // -(Ay),-(Ax): source predecremented first
        const uint32_t step =
            (size == Size::Byte && ry == 7) ? 2u : static_cast<uint32_t>(size);
        s_.a[ry] -= step;
        src = readMemory(s_.a[ry], size);
        if (faulted()) return 0;

        const uint32_t dstStep =
            (size == Size::Byte && rx == 7) ? 2u : static_cast<uint32_t>(size);
        s_.a[rx] -= dstStep;
        dstAddress = s_.a[rx];
        dst = readMemory(dstAddress, size);
        if (faulted()) return 0;
    } else {
        src = truncate(s_.d[ry], size);
        dst = truncate(s_.d[rx], size);
    }

    const uint32_t x = (s_.sr & sr::kExtend) ? 1u : 0u;
    const uint32_t result = subtract ? (dst - src - x) : (dst + src + x);
    const uint32_t r = truncate(result, size);
    const uint32_t signBit = signBitOf(size);

    const bool carry = subtract
        ? (((src & ~dst) | ((src | ~dst) & r)) & signBit) != 0
        : (((src & dst) | ((src | dst) & ~r)) & signBit) != 0;
    const bool overflow = subtract
        ? (((dst ^ src) & (dst ^ r)) & signBit) != 0
        : (((src ^ r) & (dst ^ r)) & signBit) != 0;

    uint16_t ccr = s_.sr & static_cast<uint16_t>(
        ~(sr::kExtend | sr::kNegative | sr::kOverflow | sr::kCarry));
    if (r & signBit) ccr |= sr::kNegative;
    if (overflow) ccr |= sr::kOverflow;
    if (carry) ccr |= static_cast<uint16_t>(sr::kCarry | sr::kExtend);
    // a zero result leaves Z (M68000PRM)
    if (r != 0) ccr &= static_cast<uint16_t>(~sr::kZero);
    s_.sr = ccr;

    if (memoryForm) {
        writeMemory(dstAddress, size, r);
        if (faulted()) return 0;
        // table 8-11: byte/word 18, long 30
        return (size == Size::Long) ? 30u : 18u;
    }
    const uint32_t keep = (size == Size::Long) ? 0u
                        : (size == Size::Word) ? 0xFFFF0000u
                                               : 0xFFFFFF00u;
    s_.d[rx] = (s_.d[rx] & keep) | r;
    // table 8-11: byte/word 4, long 8
    return (size == Size::Long) ? 8u : 4u;
}

unsigned M68000::executeCmpm(uint16_t opcode) {
    bool sizeOk = false;
    const Size size = decodeStandardSize((opcode >> 6) & 3u, &sizeOk);
    if (!sizeOk) return 0;

    const unsigned ax = (opcode >> 9) & 7u;      // destination
    const unsigned ay = opcode & 7u;             // source
    const uint32_t stepY =
        (size == Size::Byte && ay == 7) ? 2u : static_cast<uint32_t>(size);
    const uint32_t stepX =
        (size == Size::Byte && ax == 7) ? 2u : static_cast<uint32_t>(size);

    const uint32_t src = readMemory(s_.a[ay], size);
    s_.a[ay] += stepY;
    if (faulted()) return 0;
    const uint32_t dst = readMemory(s_.a[ax], size);
    s_.a[ax] += stepX;
    if (faulted()) return 0;

    setSubFlags(src, dst, dst - src, size, false);
    // table 8-11: byte/word 12, long 20
    return (size == Size::Long) ? 20u : 12u;
}

// --- mulu / muls ---

unsigned M68000::executeMultiply(uint16_t opcode, bool isSigned) {
    const unsigned dn = (opcode >> 9) & 7u;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    const Operand src = resolve(eaMode, eaReg, Size::Word);
    if (src.mode == EaMode::AddressRegister) return 0;
    const uint32_t value = readOperand(src, Size::Word);
    if (faulted()) return 0;

    const uint16_t a = static_cast<uint16_t>(value);
    const uint16_t b = static_cast<uint16_t>(s_.d[dn]);
    const uint32_t result = isSigned
        ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(b)) *
                                static_cast<int32_t>(static_cast<int16_t>(a)))
        : static_cast<uint32_t>(b) * static_cast<uint32_t>(a);
    s_.d[dn] = result;

    // N, Z from the 32-bit result; V, C clear
    setLogicalFlags(result, Size::Long);

    // 38 + 2n clocks; n from the operand's bits (table 8-4)
    unsigned n = 0;
    if (isSigned) {
        const uint32_t pattern = static_cast<uint32_t>(a) << 1;   // 17 bits
        for (unsigned i = 0; i < 16; ++i)
            if (((pattern >> i) & 3u) == 1u || ((pattern >> i) & 3u) == 2u) ++n;
    } else {
        for (unsigned i = 0; i < 16; ++i) if (a & (1u << i)) ++n;
    }
    return 38 + 2 * n + eaTime(src.mode, Size::Word);
}

// --- chk ---

unsigned M68000::executeChk(uint16_t opcode) {
    const unsigned dn = (opcode >> 9) & 7u;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    // two sizes: 11 word, 10 long (68020 on)
    const unsigned sizeField = (opcode >> 7) & 3u;
    const bool longOperation = sizeField == 2u;
    if (longOperation && !hasControlRegisters())
        return raiseException(vec::kIllegalInstruction, true);
    const Size size = longOperation ? Size::Long : Size::Word;

    const Operand src = resolve(eaMode, eaReg, size);
    if (src.mode == EaMode::AddressRegister) return 0;
    const uint32_t bound = readOperand(src, size);
    if (faulted()) return 0;

    const int32_t value = longOperation
        ? static_cast<int32_t>(s_.d[dn])
        : static_cast<int32_t>(static_cast<int16_t>(s_.d[dn]));
    const int32_t upper = longOperation
        ? static_cast<int32_t>(bound)
        : static_cast<int32_t>(static_cast<int16_t>(bound));

    // N below zero, clear above the bound; others undefined
    if (value < 0) s_.sr |= sr::kNegative;
    else if (value > upper) s_.sr = static_cast<uint16_t>(s_.sr & ~sr::kNegative);

    if (value < 0 || value > upper) {
        // table 8-14: 40 clocks; stacks the next instruction
        raiseFormatTwo(vec::kChk);
        return 40 + eaTime(src.mode, size);
    }
    return 10 + eaTime(src.mode, size);   // Table 8-12, CHK (no trap)
}

// --- chk2 and cmp2 ---

unsigned M68000::executeChk2Cmp2(uint16_t opcode) {
    // M68000PRM 4-70 and 4-82; the bounds pair at <ea>, lower first
    const unsigned sizeField = (opcode >> 9) & 3u;  // 00 byte, 01 word, 10 long
    const Size size = sizeField == 0u ? Size::Byte
                    : sizeField == 1u ? Size::Word : Size::Long;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;
    // control modes only
    const bool control = eaMode == 2u || eaMode == 5u || eaMode == 6u ||
                         (eaMode == 7u && eaReg <= 3u);
    if (!control) return raiseException(vec::kIllegalInstruction, true);

    // D/A, register, then bit 11 for CHK2
    const uint16_t extension = fetchWord();
    if (faulted()) return 0;
    const bool chk2 = (extension & 0x0800u) != 0;
    const unsigned rn = (extension >> 12) & 7u;
    const bool addressRegister = (extension & 0x8000u) != 0;

    const Operand bounds = resolve(eaMode, eaReg, size);
    if (faulted()) return 0;
    const unsigned bytes = size == Size::Byte ? 1u : size == Size::Word ? 2u : 4u;
    uint32_t lower = readMemory(bounds.address, size);
    if (faulted()) return 0;
    uint32_t upper = readMemory(bounds.address + bytes, size);
    if (faulted()) return 0;

    // an address register takes sign-extended bounds against all 32 bits;
    // a data register's low-order part is checked at the operation size
    uint32_t value;
    if (addressRegister) {
        value = s_.a[rn];
        if (size != Size::Long) {
            lower = static_cast<uint32_t>(signExtend(lower, size));
            upper = static_cast<uint32_t>(signExtend(upper, size));
        }
    } else {
        value = truncate(s_.d[rn], size);
    }

    // unsigned compares; upper below lower is a range that wraps,
    // which is how signed bounds compare (PRM table 3-18)
    const bool outOfBounds = lower <= upper ? (value < lower || value > upper)
                                            : (value > upper && value < lower);
    const bool onABound = value == lower || value == upper;
    // N and V undefined: left as they were
    s_.sr = static_cast<uint16_t>(s_.sr & ~(sr::kZero | sr::kCarry));
    if (onABound) s_.sr |= sr::kZero;
    if (outOfBounds) s_.sr |= sr::kCarry;

    if (chk2 && outOfBounds) raiseFormatTwo(vec::kChk);
    return kUntimedCycles;
}

// --- immediate to ccr and sr ---

unsigned M68000::executeImmediateToStatus(uint16_t opcode, unsigned op) {
    const bool toStatusRegister = ((opcode >> 6) & 3u) == 1u;   // word size
    if (toStatusRegister && !supervisor())
        return raiseException(vec::kPrivilegeViolation, true);

    const uint16_t immediate = fetchWord();
    if (faulted()) return 0;

    const uint16_t mask = toStatusRegister ? statusMask() : sr::kCcrMask;
    const uint16_t operand = static_cast<uint16_t>(immediate & mask);
    const uint16_t current = static_cast<uint16_t>(s_.sr & mask);

    uint16_t updated;
    switch (op) {
        case 0: updated = static_cast<uint16_t>(current | operand); break;  // ORI
        case 1: updated = static_cast<uint16_t>(current & operand); break;  // ANDI
        case 5: updated = static_cast<uint16_t>(current ^ operand); break;  // EORI
        default: return 0;
    }

    if (toStatusRegister) {
        setStatusRegister(updated);
    } else {
        s_.sr = static_cast<uint16_t>((s_.sr & ~sr::kCcrMask) | updated);
    }
    return 20;  // table 8-12: all six forms 20 clocks
}

// --- movep ---

unsigned M68000::executeMovep(uint16_t opcode) {
    const unsigned dn = (opcode >> 9) & 7u;
    const unsigned an = opcode & 7u;
    const unsigned mode = (opcode >> 6) & 7u;    // 4 or 5 = to Dn, 6 or 7 = to memory
    const bool toMemory = (mode >= 6);
    const Size size = (mode == 5 || mode == 7) ? Size::Long : Size::Word;

    const int16_t displacement = static_cast<int16_t>(fetchWord());
    if (faulted()) return 0;
    Address a = s_.a[an] + static_cast<uint32_t>(static_cast<int32_t>(displacement));

    // alternate bytes, one per word of memory
    const unsigned bytes = (size == Size::Long) ? 4u : 2u;
    if (toMemory) {
        for (unsigned i = 0; i < bytes; ++i) {
            const unsigned shift = 8u * (bytes - 1u - i);
            writeMemory(a, Size::Byte, (s_.d[dn] >> shift) & 0xFFu);
            if (faulted()) return 0;
            a += 2;
        }
        // table 8-13: word 16, long 24
        return (size == Size::Long) ? 24u : 16u;
    }

    uint32_t value = 0;
    for (unsigned i = 0; i < bytes; ++i) {
        value = (value << 8) | (readMemory(a, Size::Byte) & 0xFFu);
        if (faulted()) return 0;
        a += 2;
    }
    if (size == Size::Long) s_.d[dn] = value;
    else s_.d[dn] = (s_.d[dn] & 0xFFFF0000u) | (value & 0xFFFFu);
    // table 8-13: word 16, long 24
    return (size == Size::Long) ? 24u : 16u;
}

// --- divu / divs ---

unsigned M68000::executeDivide(uint16_t opcode, bool isSigned) {
    const unsigned dn = (opcode >> 9) & 7u;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    const Operand src = resolve(eaMode, eaReg, Size::Word);
    if (src.mode == EaMode::AddressRegister) return 0;
    const uint32_t divisorWord = readOperand(src, Size::Word);
    if (faulted()) return 0;

    const unsigned ea = eaTime(src.mode, Size::Word);

    if ((divisorWord & 0xFFFFu) == 0) {
        // divide by zero: vector 5, operands unchanged
        raiseFormatTwo(vec::kZeroDivide);
        return 38 + ea;  // table 8-14: divide by zero 38
    }

    const uint32_t dividend = s_.d[dn];
    bool overflow = false;
    uint32_t quotient = 0, remainder = 0;

    if (isSigned) {
        const int32_t a = static_cast<int32_t>(dividend);
        const int32_t b = static_cast<int32_t>(static_cast<int16_t>(divisorWord));
        const int32_t q = a / b;
        const int32_t r = a % b;
        // the quotient must fit a signed word
        if (q > 32767 || q < -32768) overflow = true;
        quotient = static_cast<uint32_t>(q) & 0xFFFFu;
        remainder = static_cast<uint32_t>(r) & 0xFFFFu;
    } else {
        const uint32_t b = divisorWord & 0xFFFFu;
        const uint32_t q = dividend / b;
        const uint32_t r = dividend % b;
        if (q > 0xFFFFu) overflow = true;
        quotient = q & 0xFFFFu;
        remainder = r & 0xFFFFu;
    }

    if (overflow) {
        // overflow: V set, destination unchanged
        s_.sr = static_cast<uint16_t>((s_.sr | sr::kOverflow) & ~sr::kCarry);
        // overflow is caught early; the ten-clock base is derived
        return 10 + ea;
    }

    // remainder high word, quotient low word
    s_.d[dn] = (remainder << 16) | quotient;
    // N, Z from the quotient; C clear
    uint16_t ccr = s_.sr & static_cast<uint16_t>(
        ~(sr::kNegative | sr::kZero | sr::kOverflow | sr::kCarry));
    if (quotient & 0x8000u) ccr |= sr::kNegative;
    if (quotient == 0) ccr |= sr::kZero;
    s_.sr = ccr;

    // table 8-4 gives only the maximum; that is charged
    return (isSigned ? 158u : 140u) + ea;
}

// --- abcd / sbcd / nbcd ---

unsigned M68000::executeBcd(uint16_t opcode, unsigned op) {
    // N, V undefined; Z sticky; C the decimal carry
    const uint32_t x = (s_.sr & sr::kExtend) ? 1u : 0u;
    uint32_t source = 0, destination = 0;
    Address dstAddress = 0;
    bool memoryForm = false;
    unsigned dstReg = 0;

    if (op == 2) {   // NBCD <ea>: zero minus the destination
        const unsigned eaMode = (opcode >> 3) & 7u;
        const unsigned eaReg = opcode & 7u;
        const Operand dst = resolve(eaMode, eaReg, Size::Byte);
        if (dst.mode == EaMode::AddressRegister) return 0;
        destination = readOperand(dst, Size::Byte);
        if (faulted()) return 0;
        source = 0;

        // NBCD: zero minus the destination
        const uint32_t result = bcdSubtract(destination, 0, x);
        writeOperand(dst, Size::Byte, result);
        if (faulted()) return 0;
        // table 8-6, NBCD: 6 to a register, 8+ to memory
        if (dst.mode == EaMode::DataRegister) return 6;
        return 8 + eaTime(dst.mode, Size::Byte);
    }

    const unsigned rx = (opcode >> 9) & 7u;
    const unsigned ry = opcode & 7u;
    memoryForm = ((opcode >> 3) & 1u) != 0;
    dstReg = rx;

    if (memoryForm) {
        const uint32_t stepY = (ry == 7) ? 2u : 1u;
        const uint32_t stepX = (rx == 7) ? 2u : 1u;
        s_.a[ry] -= stepY;
        source = readMemory(s_.a[ry], Size::Byte);
        if (faulted()) return 0;
        s_.a[rx] -= stepX;
        dstAddress = s_.a[rx];
        destination = readMemory(dstAddress, Size::Byte);
        if (faulted()) return 0;
    } else {
        source = s_.d[ry] & 0xFFu;
        destination = s_.d[rx] & 0xFFu;
    }

    const uint32_t result = (op == 0) ? bcdAdd(source, destination, x)
                                      : bcdSubtract(source, destination, x);

    if (memoryForm) {
        writeMemory(dstAddress, Size::Byte, result);
        if (faulted()) return 0;
        return 18;  // table 8-11, memory to memory
    }
    s_.d[dstReg] = (s_.d[dstReg] & 0xFFFFFF00u) | (result & 0xFFu);
    return 6;  // table 8-11, register to register
}

uint32_t M68000::bcdAdd(uint32_t source, uint32_t destination, uint32_t extend) {
    // add, then adjust each nibble as the hardware does
    uint32_t low = (source & 0x0Fu) + (destination & 0x0Fu) + extend;
    uint32_t result = (source & 0xF0u) + (destination & 0xF0u) + low;
    if (low > 9) result += 6;
    const bool carry = (result & 0x3F0u) > 0x90u;
    if (carry) result += 0x60u;
    setBcdFlags(result & 0xFFu, carry);
    return result & 0xFFu;
}

uint32_t M68000::bcdSubtract(uint32_t source, uint32_t destination,
                             uint32_t extend) {
    // subtract, then adjust; defines invalid bcd input too
    const uint32_t low = (destination & 0x0Fu) - (source & 0x0Fu) - extend;
    uint32_t result = (destination & 0xF0u) - (source & 0xF0u) + low;
    const bool carry = (result & 0xF00u) != 0;
    if (low & 0xF0u) result -= 6;
    if (carry) result -= 0x60u;
    setBcdFlags(result & 0xFFu, carry);
    return result & 0xFFu;
}

void M68000::setBcdFlags(uint32_t result, bool carry) {
    uint16_t ccr = s_.sr & static_cast<uint16_t>(~(sr::kExtend | sr::kCarry));
    if (carry) ccr |= static_cast<uint16_t>(sr::kCarry | sr::kExtend);
    // a zero result leaves Z
    if (result != 0) ccr &= static_cast<uint16_t>(~sr::kZero);
    s_.sr = ccr;
}

}  // namespace happymac
