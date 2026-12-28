// ppc_float.hpp - floating-point arithmetic the powerpc cores share: exact values, one rounding
// references: PowerPC 601 RISC Microprocessor User's Manual ("601UM"), 2.5 and 5.4.7;
// PowerPC Microprocessor Family: The Programming Environments (32-bit), 3.3 and appendix D

#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <utility>

#include "ppc601_internal.hpp"

namespace happymac::ppc {

using Wide = unsigned __int128;

// --- the double format ---
inline constexpr uint64_t kSign = 1ull << 63;
inline constexpr unsigned kFractionBits = 52;
inline constexpr uint64_t kFraction = (1ull << kFractionBits) - 1;
inline constexpr uint64_t kQuietBit = 1ull << 51;                  // the fraction's high bit (601UM 2.5.2.7)
inline constexpr uint64_t kExponentAll = 0x7FFull << kFractionBits;
inline constexpr uint64_t kGeneratedQnan = 0x7FF8000000000000ull;  // figure 2-49
inline constexpr int kDoubleBias = 1023;
// a single held in an fpr: the low 29 fraction bits are zero (figure 2-50)
inline constexpr uint64_t kSingleLowBits = (1ull << 29) - 1;
// fctiw's bits 0-31 on the 601 (601UM 2.5.2.7)
inline constexpr uint64_t kConvertHigh = 0xFFF80000ull << 32;

inline bool isNan(uint64_t x) { return (x & kExponentAll) == kExponentAll && (x & kFraction); }
inline bool isSnan(uint64_t x) { return isNan(x) && !(x & kQuietBit); }
inline bool isInfinity(uint64_t x) { return (x & ~kSign) == kExponentAll; }
inline bool isZero(uint64_t x) { return (x & ~kSign) == 0; }
inline bool negative(uint64_t x) { return (x & kSign) != 0; }

// --- result classes, for fprf (601UM table 2-2) ---
enum class Class { Qnan, Infinity, Normal, Denormal, Zero };
inline uint32_t fprfCode(Class c, bool sign) {
    switch (c) {
    case Class::Qnan: return 0x11;
    case Class::Infinity: return sign ? 0x09 : 0x05;
    case Class::Normal: return sign ? 0x08 : 0x04;
    case Class::Denormal: return sign ? 0x18 : 0x14;
    default: return sign ? 0x12 : 0x02;
    }
}

// --- the two formats a result can take (601UM 2.5.1, table 2-32) ---
struct Format {
    unsigned precision;  // significand bits
    int minExponent, maxExponent;
    int adjust;          // the enabled overflow and underflow adjustment (5.4.7.4.1, 5.4.7.5.1)
};
inline constexpr Format kDouble{53, -1022, 1023, 1536};
inline constexpr Format kSingle{24, -126, 127, 192};

// a finite value as significand times a power of two; denormals need no prenormalizing here
struct Value {
    bool sign = false;
    Wide m = 0;  // zero for a zero
    int e = 0;   // value = m * 2^e
};
inline Value unpack(uint64_t x) {
    const unsigned biased = unsigned(x >> kFractionBits) & 0x7FF;
    Value v;
    v.sign = negative(x);
    v.m = (x & kFraction) | (biased ? (1ull << kFractionBits) : 0);
    v.e = (biased ? int(biased) : 1) - kDoubleBias - int(kFractionBits);
    return v;
}

inline unsigned topBit(Wide m) {
    const uint64_t high = uint64_t(m >> 64);
    return high ? 127u - unsigned(std::countl_zero(high)) : 63u - unsigned(std::countl_zero(uint64_t(m)));
}

// shift right, the bits shifted out ored into bit 0: the sticky bit (2.5.1)
inline Wide shiftSticky(Wide m, unsigned n) {
    if (n == 0) return m;
    if (n >= 127) return m ? 1 : 0;
    return (m >> n) | ((m & ((Wide(1) << n) - 1)) ? 1 : 0);
}

inline constexpr unsigned kTowardMinusInfinity = 3;

// a sum, exact but for a sticky bit far below any rounding point
inline Value add(Value a, Value b, unsigned mode) {
    if (a.m == 0 && b.m == 0) {
        // equal signs keep theirs; otherwise +0, or -0 toward minus infinity (601UM 2.5.3)
        Value z;
        z.sign = a.sign == b.sign ? a.sign : mode == kTowardMinusInfinity;
        return z;
    }
    if (a.m == 0) return b;
    if (b.m == 0) return a;
    // both up to bit 125; the smaller exponent's shifted right with sticky
    constexpr unsigned kTop = 125;
    for (Value* v : {&a, &b}) {
        const unsigned up = kTop - topBit(v->m);
        v->m <<= up;
        v->e -= int(up);
    }
    if (a.e < b.e) std::swap(a, b);
    b.m = shiftSticky(b.m, unsigned(std::min(a.e - b.e, 127)));
    Value r;
    r.e = a.e;
    if (a.sign == b.sign) {
        r.m = a.m + b.m;
        r.sign = a.sign;
    } else {
        r.m = a.m >= b.m ? a.m - b.m : b.m - a.m;
        r.sign = a.m >= b.m ? a.sign : b.sign;
    }
    if (r.m == 0) r.sign = mode == kTowardMinusInfinity;
    return r;
}

inline Value multiply(const Value& a, const Value& b) {
    Value r;
    r.sign = a.sign != b.sign;
    r.m = a.m * b.m;  // 53 by 53 bits: exact
    r.e = a.e + b.e;
    return r;
}

inline Value divide(Value a, const Value& b) {
    Value r;
    r.sign = a.sign != b.sign;
    if (a.m == 0) return r;
    // the dividend up to bit 126: over 70 quotient bits, the remainder sticky
    const unsigned up = 126 - topBit(a.m);
    a.m <<= up;
    r.m = (a.m / b.m) | ((a.m % b.m) ? 1 : 0);
    r.e = a.e - int(up) - b.e;
    return r;
}

// drop the low n bits of m by mode: the kept part, and whether it was inexact or incremented
struct Kept {
    Wide q = 0;
    bool inexact = false, incremented = false;
};
inline Kept keep(Wide m, bool sign, unsigned n, unsigned mode) {
    Kept k;
    if (n == 0) {
        k.q = m;
        return k;
    }
    Wide rem, half;
    if (n >= 128) {
        // all of m is below half an lsb
        k.q = 0;
        rem = m;
        half = Wide(1) << 127;
    } else {
        k.q = m >> n;
        rem = m & ((Wide(1) << n) - 1);
        half = Wide(1) << (n - 1);
    }
    k.inexact = rem != 0;
    if (k.inexact) {
        switch (mode) {
        case 0: k.incremented = rem > half || (rem == half && (k.q & 1)); break;  // nearest, even
        case 1: break;                                                              // toward zero
        case 2: k.incremented = !sign; break;                                       // toward +inf
        default: k.incremented = sign; break;                                       // toward -inf
        }
    }
    if (k.incremented) ++k.q;
    return k;
}

// sign, q * 2^x as a double; the value fits the double format
inline uint64_t encode(bool sign, Wide q, int x) {
    const uint64_t s = sign ? kSign : 0;
    if (q == 0) return s;
    const unsigned t = topBit(q);
    const int lead = x + int(t);
    if (lead >= 1 - kDoubleBias) {
        const uint64_t fraction = t >= kFractionBits ? uint64_t(q >> (t - kFractionBits))
                                                     : uint64_t(q << (kFractionBits - t));
        return s | (uint64_t(lead + kDoubleBias) << kFractionBits) | (fraction & kFraction);
    }
    // a double denormal: its lsb weighs 2^-1074
    const int shift = x - (1 - kDoubleBias - int(kFractionBits));
    return s | uint64_t(shift >= 0 ? (q << shift) : (q >> -shift));
}

// --- one rounding of an infinitely precise result (2.5.1, 2.5.6, 5.4.7.4, 5.4.7.5) ---
struct Rounded {
    uint64_t bits = 0;
    uint32_t flags = 0;  // exception bits raised
    Class cls = Class::Zero;
    bool fr = false, fi = false;
};
inline Rounded roundResult(const Value& v, const Format& f, uint32_t fpscr) {
    const unsigned mode = fpscr & kRnMask;
    Rounded r;
    if (v.m == 0) {
        r.bits = v.sign ? kSign : 0;
        return r;
    }
    // tiny: below the format's smallest normal, before rounding (5.4.7.5)
    const bool tiny = v.e + int(topBit(v.m)) < f.minExponent;
    const bool underflowEnabled = (fpscr & kUe) != 0;
    int e = v.e;
    if (tiny && underflowEnabled) e += f.adjust;
    // the lsb kept: precision bits below the leading one, or a denormal's fixed lsb
    const int lsb = (tiny && !underflowEnabled) ? f.minExponent - int(f.precision) + 1
                                                : e + int(topBit(v.m)) - int(f.precision) + 1;
    Kept k;
    if (lsb > e) {
        k = keep(v.m, v.sign, unsigned(std::min(lsb - e, 200)), mode);
        e = lsb;
    } else {
        k.q = v.m;
    }
    // overflow: the rounded magnitude past the largest finite number (5.4.7.4)
    const bool overflow = k.q != 0 && e + int(topBit(k.q)) > f.maxExponent;
    if (overflow && !(fpscr & kOe)) {
        r.flags = kOx | kXx;
        const bool toInfinity = mode == 0 || (mode == 2 && !v.sign) || (mode == kTowardMinusInfinity && v.sign);
        if (toInfinity) {
            r.bits = (v.sign ? kSign : 0) | kExponentAll;
            r.cls = Class::Infinity;
        } else {
            r.bits = encode(v.sign, (Wide(1) << f.precision) - 1, f.maxExponent - int(f.precision) + 1);
            r.cls = Class::Normal;
        }
        // fi records a disabled overflow (table 5-17); fr is cleared (5.4.7.4.1)
        r.fi = true;
        return r;
    }
    if (overflow) {
        r.flags |= kOx;
        e -= f.adjust;
    }
    if (tiny && (underflowEnabled || k.inexact)) r.flags |= kUx;  // enabled: tiny; disabled: and inexact
    if (k.inexact) r.flags |= kXx;
    r.fi = k.inexact;
    r.fr = k.incremented;
    r.bits = encode(v.sign, k.q, e);
    // an enabled underflow's adjusted result is a normal number (5.4.7.5.1)
    if (k.q != 0)
        r.cls = !(tiny && underflowEnabled) && e + int(topBit(k.q)) < f.minExponent ? Class::Denormal
                                                                                     : Class::Normal;
    return r;
}

// a value a single holds exactly: what single-precision arithmetic requires of its operands (2.5.5)
inline bool singleHolds(uint64_t x) {
    if (isNan(x)) return (x & kSingleLowBits) == 0;
    if (isInfinity(x) || isZero(x)) return true;
    Value v = unpack(x);
    const unsigned low = unsigned(std::countr_zero(uint64_t(v.m)));
    v.m >>= low;
    v.e += int(low);
    return topBit(v.m) < kSingle.precision && v.e + int(topBit(v.m)) <= kSingle.maxExponent &&
           v.e >= kSingle.minExponent - int(kSingle.precision) + 1;
}

enum : unsigned { kFdiv = 18, kFsub = 20, kFadd = 21, kFmul = 25, kFmsub = 28, kFmadd = 29, kFnmsub = 30,
                  kFnmadd = 31 };

// --- an instruction's outcome: what it writes, and the fpscr before its summary bits ---
struct FloatOutcome {
    bool write = true;
    uint64_t bits = 0;
    uint32_t fpscr = 0;
};

// a result delivered: fr, fi and fprf replaced, exception bits added
inline FloatOutcome delivered(uint32_t fpscr, uint64_t bits, uint32_t flags, uint32_t fprf, bool fr, bool fi) {
    uint32_t v = (fpscr & ~(kFr | kFi | kFprf)) | flags | (fprf << kFprfShift);
    if (fr) v |= kFr;
    if (fi) v |= kFi;
    return {true, bits, v};
}
// an enabled invalid or zero divide: frD and fprf left alone (5.4.7.2.1, 5.4.7.3.1)
inline FloatOutcome suppressed(uint32_t fpscr, uint32_t flags) {
    return {false, 0, (fpscr | flags) & ~(kFr | kFi)};
}

// operands must be singles (2.5.5), except a sum's: compilers convert integers by fsubs from 2^52
inline bool singleOperands(unsigned xo, uint64_t a, uint64_t b, uint64_t c) {
    if (xo == kFadd || xo == kFsub) return true;
    const bool usesB = xo != kFmul, product = xo == kFmul || xo >= kFmsub;
    return singleHolds(a) && (!usesB || singleHolds(b)) && (!product || singleHolds(c));
}

// --- the arithmetic instructions (a-form, opcodes 59 and 63) ---
inline FloatOutcome floatArithmetic(unsigned xo, uint64_t a, uint64_t b, uint64_t c, uint32_t fpscr,
                                    bool singleFormat) {
    const bool usesB = xo != kFmul, product = xo == kFmul || xo >= kFmsub;
    const bool negateResult = xo == kFnmadd || xo == kFnmsub;
    const unsigned mode = fpscr & kRnMask;
    const uint64_t narrow = singleFormat ? ~kSingleLowBits : ~0ull;

    auto invalidResult = [&](uint32_t which, uint64_t quiet) -> FloatOutcome {
        if (fpscr & kVe) return suppressed(fpscr, which);
        return delivered(fpscr, quiet & narrow, which, fprfCode(Class::Qnan, false), false, false);
    };
    auto infinite = [&](bool sign, uint32_t flags = 0) -> FloatOutcome {
        const bool s = sign != negateResult;
        return delivered(fpscr, (s ? kSign : 0) | kExponentAll, flags, fprfCode(Class::Infinity, s), false, false);
    };

    // --- nans: frA, then frB, then frC (2.5.2.7); an snan is quieted ---
    uint32_t invalid = 0;
    if (isSnan(a) || (usesB && isSnan(b)) || (product && isSnan(c))) invalid |= kVxSnan;
    const uint64_t factor = product ? c : b;
    // inf * 0 is invalid with an snan beside it too (5.4.7.1)
    if (product && ((isInfinity(a) && isZero(factor)) || (isZero(a) && isInfinity(factor)))) invalid |= kVxImz;
    uint64_t nan = 0;
    if (isNan(a)) nan = a;
    else if (usesB && isNan(b)) nan = b;
    else if (product && isNan(c)) nan = c;
    if (nan && !invalid)
        return delivered(fpscr, (nan | kQuietBit) & narrow, 0, fprfCode(Class::Qnan, false), false, false);
    if (invalid) return invalidResult(invalid, nan ? (nan | kQuietBit) : kGeneratedQnan);

    // --- infinities and zero divides ---
    const bool subtractB = xo == kFsub || xo == kFmsub || xo == kFnmsub;
    const uint64_t addend = usesB ? (subtractB ? b ^ kSign : b) : 0;
    if (xo == kFdiv) {
        if (isInfinity(a) && isInfinity(b)) return invalidResult(kVxIdi, kGeneratedQnan);
        if (isZero(a) && isZero(b)) return invalidResult(kVxZdz, kGeneratedQnan);
        if (isZero(b) && !isInfinity(a)) {
            if (fpscr & kZe) return suppressed(fpscr, kZx);
            return infinite(negative(a) != negative(b), kZx);
        }
        if (isInfinity(a)) return infinite(negative(a) != negative(b));
    } else if (product) {
        if (isInfinity(a) || isInfinity(c)) {
            const bool productSign = negative(a) != negative(c);
            if (xo != kFmul && isInfinity(addend) && negative(addend) != productSign)
                return invalidResult(kVxIsi, kGeneratedQnan);
            return infinite(productSign);
        }
        if (xo != kFmul && isInfinity(addend)) return infinite(negative(addend));
    } else {
        if (isInfinity(a) && isInfinity(addend) && negative(a) != negative(addend))
            return invalidResult(kVxIsi, kGeneratedQnan);
        if (isInfinity(a)) return infinite(negative(a));
        if (isInfinity(addend)) return infinite(negative(addend));
    }

    // --- finite: the infinitely precise result, then one rounding (2.5.1, 2.5.1.1) ---
    Value v;
    switch (xo) {
    case kFdiv:
        if (isInfinity(b)) v.sign = negative(a) != negative(b);  // finite / infinity: a zero
        else v = divide(unpack(a), unpack(b));
        break;
    case kFadd:
    case kFsub: v = add(unpack(a), unpack(addend), mode); break;
    case kFmul: v = multiply(unpack(a), unpack(c)); break;
    default: v = add(multiply(unpack(a), unpack(c)), unpack(addend), mode); break;
    }
    Rounded r = roundResult(v, singleFormat ? kSingle : kDouble, fpscr);
    // fnmadd and fnmsub: rounded, then negated (601UM fnmadd)
    if (negateResult) r.bits ^= kSign;
    return delivered(fpscr, r.bits, r.flags, fprfCode(r.cls, negative(r.bits)), r.fr, r.fi);
}

// --- frsp (appendix D.4.1 of the programming environments manual) ---
inline FloatOutcome floatRoundToSingle(uint64_t b, uint32_t fpscr) {
    if (isSnan(b)) {
        if (fpscr & kVe) return suppressed(fpscr, kVxSnan);
        return delivered(fpscr, (b | kQuietBit) & ~kSingleLowBits, kVxSnan, fprfCode(Class::Qnan, false), false, false);
    }
    if (isNan(b)) return delivered(fpscr, b & ~kSingleLowBits, 0, fprfCode(Class::Qnan, false), false, false);
    // the model's infinity path sets frD and fprf and leaves fr and fi
    if (isInfinity(b))
        return {true, b, (fpscr & ~kFprf) | (fprfCode(Class::Infinity, negative(b)) << kFprfShift)};
    const Rounded r = roundResult(unpack(b), kSingle, fpscr);
    return delivered(fpscr, r.bits, r.flags, fprfCode(r.cls, negative(r.bits)), r.fr, r.fi);
}

// --- fctiw and fctiwz (appendix D.4.2 of the programming environments manual) ---
inline FloatOutcome floatConvertToInteger(uint64_t b, uint32_t fpscr, bool towardZero) {
    const unsigned mode = towardZero ? 1u : (fpscr & kRnMask);
    constexpr uint32_t kLargest = 0x7FFFFFFFu, kMostNegative = 0x80000000u;
    // fprf is undefined after a conversion: it is left as it was
    auto invalidConvert = [&](uint32_t which, uint32_t low) -> FloatOutcome {
        return {!(fpscr & kVe), kConvertHigh | low, (fpscr | which | kVxCvi) & ~(kFr | kFi)};
    };
    if (isNan(b)) return invalidConvert(isSnan(b) ? kVxSnan : 0, kMostNegative);
    const uint32_t outOfRange = negative(b) ? kMostNegative : kLargest;
    if (isInfinity(b)) return invalidConvert(0, outOfRange);
    // the model's large operand: a biased exponent past 1054, 2^32 and up
    constexpr unsigned kLargeExponent = 1054;
    if ((unsigned(b >> kFractionBits) & 0x7FF) > kLargeExponent) return invalidConvert(0, outOfRange);
    const Value v = unpack(b);
    Kept k;
    if (v.e < 0) k = keep(v.m, v.sign, unsigned(std::min(-v.e, 200)), mode);
    else k.q = v.m << v.e;
    if (k.q > (v.sign ? Wide(kMostNegative) : Wide(kLargest))) return invalidConvert(0, outOfRange);
    uint32_t value = fpscr & ~(kFr | kFi);
    if (k.incremented) value |= kFr;
    if (k.inexact) value |= kFi | kXx;
    return {true, kConvertHigh | (v.sign ? uint32_t(0u - uint32_t(k.q)) : uint32_t(k.q)), value};
}

// --- fcmpu and fcmpo (601UM ch. 10): the condition code, and the fpscr with its fpcc ---
inline uint32_t floatCompare(uint64_t a, uint64_t b, bool ordered, uint32_t& fpscr) {
    uint32_t v = fpscr;
    uint32_t cc;
    if (isNan(a) || isNan(b)) {
        cc = 1;  // unordered
        const bool signaling = isSnan(a) || isSnan(b);
        if (signaling) v |= kVxSnan;
        // fcmpo: vxvc for a qnan, or an snan with invalid operation disabled
        if (ordered && (!signaling || !(fpscr & kVe))) v |= kVxVc;
    } else {
        const double x = std::bit_cast<double>(a), y = std::bit_cast<double>(b);
        cc = x < y ? 8u : x > y ? 4u : 2u;
    }
    fpscr = (v & ~kFpcc) | (cc << kFprfShift);
    return cc;
}

// --- lfs and stfs: a single's word and the double an fpr holds (601UM 3.5.9.1, 3.5.10.1) ---
// a single's word[2-31] sits at bits 5-34 of a double
inline constexpr unsigned kSingleLowShift = 29;
inline constexpr uint32_t kSingleLow = 0x3FFFFFFFu;
// stfs stores without denormalizing above this exponent, and denormalizes from the next up to it
inline constexpr uint32_t kStoreNormalExponent = 896, kStoreDenormalExponent = 874;
inline constexpr int kSingleMinExponent = -126;

// lfs: a single as the 601 converts it to double (601UM 3.5.9.1)
inline uint64_t singleToDouble(uint32_t word) {
    const uint64_t top = word >> 30;  // word[0-1]
    const uint32_t exponent = (word >> 23) & 0xFF;
    const uint64_t low = uint64_t(word & kSingleLow) << kSingleLowShift;
    if (exponent > 0 && exponent < 255) {
        // word[1] then three copies of its complement
        const uint64_t notBit1 = ((word >> 30) & 1) ? 0 : 7;
        return (top << 62) | (notBit1 << 59) | low;
    }
    if (exponent == 255 || (word & 0x7FFFFF) == 0) {
        // infinity, nan and zero: three copies of word[1]
        const uint64_t bit1 = ((word >> 30) & 1) ? 7 : 0;
        return (top << 62) | (bit1 << 59) | low;
    }
    // a denormalized single, normalized
    int exp = kSingleMinExponent;
    uint64_t fraction = word & 0x7FFFFF;  // 0.word[9-31], binary point above bit 22
    while (!(fraction & (1u << 23))) {
        fraction <<= 1;
        --exp;
    }
    fraction &= 0x7FFFFF;
    return (uint64_t(word >> 31) << 63) | (uint64_t(exp + kDoubleBias) << kFractionBits) |
           (fraction << (kFractionBits - 23));
}

// the word stfs stores; false for a value below any single, which the manuals leave undefined
inline bool doubleToSingle(uint64_t x, uint32_t& word) {
    const uint32_t exponent = uint32_t(x >> kFractionBits) & 0x7FFu;
    if (exponent > kStoreNormalExponent || isZero(x)) {
        // word[0-1] = frS[0-1], word[2-31] = frS[5-34]
        word = (uint32_t(x >> 62) << 30) | (uint32_t(x >> kSingleLowShift) & kSingleLow);
        return true;
    }
    if (exponent < kStoreDenormalExponent) return false;
    // word[1-8] = 0, word[9-31] = frac[1-23]
    const uint64_t fraction = ((1ull << kFractionBits) | (x & kFraction)) >>
                              unsigned(kSingleMinExponent - (int(exponent) - kDoubleBias));
    word = (uint32_t(x >> 63) << 31) | (uint32_t(fraction >> (kFractionBits - 23)) & 0x7FFFFFu);
    return true;
}

}  // namespace happymac::ppc
