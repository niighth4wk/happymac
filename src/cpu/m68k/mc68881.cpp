// mc68881.cpp - the mc68881/mc68882 floating-point coprocessor
// references: MC68881/MC68882 Floating-Point Coprocessor User's Manual

#include "happymac/cpu/m68k/mc68881.hpp"

#include <cfenv>
#include <limits>
#include <cmath>

namespace happymac {

void Mc68881::reset() {
    // reset: positive nonsignalling NaNs (sec. 4.2, 6.1)
    for (auto& r : fp_) {
        r.signExponent = 0x7FFF;
        r.reserved = 0;
        r.mantissa = 0xFFFFFFFFFFFFFFFFull;
    }
    // reset zeroes FPCR, FPSR, FPIAR (sec. 6.4.2.1)
    fpcr_ = 0;
    fpsr_ = 0;
    fpiar_ = 0;
    phase_ = Phase::Reset;
    state040_ = {};
    pendingVector_ = 0;
    exceptionalOperand_ = {};
    completion_ = {};
}

void Mc68881::complete() {
    if (!completion_.active) return;
    for (unsigned i = 0; i < 8; ++i)
        if (completion_.writes & (1u << i)) fp_[i] = completion_.fp[i];
    fpsr_ = completion_.fpsr;
    pendingVector_ = completion_.pendingVector;
    exceptionalOperand_ = completion_.exceptionalOperand;
    completion_ = {};
}

bool Mc68881::evaluate(unsigned predicate, bool& signalsUnordered) const {
    const bool n = conditionN();
    const bool z = conditionZ();
    const bool nan = conditionNan();

    // table 4-22: bit 4 set signals BSUN on NaN
    const unsigned base = predicate & 0xFu;
    signalsUnordered = (predicate & 0x10u) != 0u && nan;

    switch (base) {
        case 0x0: return false;                       // F  / SF
        case 0x1: return z;                           // EQ / SEQ
        case 0x2: return !(nan || z || n);            // OGT / GT
        case 0x3: return z || !(nan || n);            // OGE / GE
        case 0x4: return n && !(nan || z);            // OLT / LT
        case 0x5: return z || (n && !nan);            // OLE / LE
        case 0x6: return !(nan || z);                 // OGL / GL
        case 0x7: return !nan;                        // OR  / GLE
        case 0x8: return nan;                         // UN  / NGLE
        case 0x9: return nan || z;                    // UEQ / NGL
        case 0xA: return nan || !(n || z);            // UGT / NLE
        case 0xB: return nan || z || !n;              // UGE / NLT
        case 0xC: return nan || (n && !z);            // ULT / NGE
        case 0xD: return nan || z || n;               // ULE / NGT
        case 0xE: return !z;                          // NE  / SNE
        default: return true;                         // T   / ST
    }
}

long double Mc68881::value(const Extended& e) {
    const bool negative = (e.signExponent & 0x8000u) != 0u;
    const unsigned exponent = e.signExponent & 0x7FFFu;
    long double v = 0.0L;
    if (exponent == 0x7FFFu) {
        // maximum exponent: infinity or NaN (sec. 3.2.4)
        const uint64_t fraction = e.mantissa & 0x7FFFFFFFFFFFFFFFull;
        v = (fraction == 0u) ? std::numeric_limits<long double>::infinity()
                             : std::numeric_limits<long double>::quiet_NaN();
    } else {
        // explicit integer bit; exponent 0 is 2^-16383 (PRM table 1-6)
        const int scale = int(exponent) - 16383 - 63;
        v = std::ldexp(static_cast<long double>(e.mantissa), scale);
    }
    return negative ? -v : v;
}

Mc68881::Extended Mc68881::fromValue(long double v) {
    Extended e;
    const bool negative = std::signbit(v);
    const uint16_t sign = negative ? 0x8000u : 0x0000u;
    if (std::isnan(v)) {
        // the part's NaN: all-ones mantissa (sec. 4.5.4)
        e.signExponent = uint16_t(sign | 0x7FFFu);
        e.mantissa = 0xFFFFFFFFFFFFFFFFull;
        return e;
    }
    if (std::isinf(v)) {
        e.signExponent = uint16_t(sign | 0x7FFFu);
        e.mantissa = 0x8000000000000000ull;
        return e;
    }
    if (v == 0.0L) {
        e.signExponent = sign;
        e.mantissa = 0;
        return e;
    }
    int exponent = 0;
    const long double fraction = std::frexp(std::fabs(v), &exponent);
    // `frexp` gives a fraction in [0.5,1); scaling by 2^64 puts the integer
    // bit at the top of the 64-bit mantissa, which is where this format keeps
    // it, and takes one off the exponent to match.
    const long double scaled = std::ldexp(fraction, 64);
    e.mantissa = static_cast<uint64_t>(scaled);
    const int biased = exponent - 1 + 16383;
    if (biased >= 0x7FFF) {
        e.signExponent = uint16_t(sign | 0x7FFFu);
        e.mantissa = 0x8000000000000000ull;
    } else if (biased < 0) {
        // underflow to denormal or zero (sec. 3.2.3); exponent 0 is normal
        e.signExponent = sign;
        e.mantissa = biased < -63 ? 0u : (e.mantissa >> unsigned(-biased));
    } else {
        e.signExponent = uint16_t(sign | unsigned(biased));
    }
    return e;
}

void Mc68881::setConditionCodes(long double result) {
    // table 4-21: N, Z, I, NaN independent
    uint32_t cc = 0;
    if (std::signbit(result)) cc |= 1u << 27;          // N
    if (result == 0.0L) cc |= 1u << 26;                // Z
    if (std::isinf(result)) cc |= 1u << 25;            // I
    if (std::isnan(result)) cc |= 1u << 24;            // NAN
    fpsr_ = (fpsr_ & ~0x0F000000u) | cc;
}

void Mc68881::setConditionCodes(const Extended& result) {
    uint32_t cc = 0;
    const unsigned exponent = result.signExponent & 0x7FFFu;
    const uint64_t fraction = result.mantissa & 0x7FFFFFFFFFFFFFFFull;
    if ((result.signExponent & 0x8000u) != 0u) cc |= 1u << 27;
    if (exponent == 0u && result.mantissa == 0u) cc |= 1u << 26;
    if (exponent == 0x7FFFu && fraction == 0u) cc |= 1u << 25;
    if (exponent == 0x7FFFu && fraction != 0u) cc |= 1u << 24;
    fpsr_ = (fpsr_ & ~0x0F000000u) | cc;
}

long double Mc68881::round(long double v) const {
    // fpcr precision bits 7-6, mode 5-4 (table 4-23)
    const unsigned precision = (fpcr_ >> 6) & 3u;
    const unsigned mode = (fpcr_ >> 4) & 3u;
    if (precision == 0u && mode == 0u) return v;

    const int host[4] = {FE_TONEAREST, FE_TOWARDZERO, FE_DOWNWARD, FE_UPWARD};
    const int previous = std::fegetround();
    std::fesetround(host[mode]);
    long double out = v;
    if (precision == 1u) out = static_cast<float>(v);
    else if (precision == 2u) out = static_cast<double>(v);
    else out = v;                   // extended: there is nothing to narrow
    std::fesetround(previous);
    return out;
}

}  // namespace happymac
