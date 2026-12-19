// m68000_fpu040.cpp - the mc68040's floating-point unit
// references: M68040 User's Manual sec. 9, 10 ("UM"); M68000PRM sec. 4, appendix A ("PRM"); M68040FPSP sources

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/machines/machine.hpp"

#include "m68000_internal.hpp"
#include "fpu_exact.hpp"

namespace happymac {

using namespace m68k;

namespace {

using Extended = Mc68881::Extended;
using u128 = unsigned __int128;

// FPSR EXC and AEXC bytes; the FPCR ENABLE byte (figures 9-3 to 9-6)
constexpr uint32_t kBsun = 1u << 15;
constexpr uint32_t kSnan = 1u << 14;
constexpr uint32_t kOperr = 1u << 13;
constexpr uint32_t kOvfl = 1u << 12;
constexpr uint32_t kUnfl = 1u << 11;
constexpr uint32_t kDz = 1u << 10;
constexpr uint32_t kInex2 = 1u << 9;
constexpr uint32_t kInex1 = 1u << 8;
constexpr uint32_t kExcMask = 0xFF00u;
constexpr uint32_t kAexcIop = 1u << 7;
constexpr uint32_t kAexcOvfl = 1u << 6;
constexpr uint32_t kAexcUnfl = 1u << 5;
constexpr uint32_t kAexcDz = 1u << 4;
constexpr uint32_t kAexcInex = 1u << 3;

// UM table 9-9, the exception vectors
constexpr uint8_t kVectorBsun = 48;
constexpr uint8_t kVectorInex = 49;
constexpr uint8_t kVectorDz = 50;
constexpr uint8_t kVectorUnfl = 51;
constexpr uint8_t kVectorOperr = 52;
constexpr uint8_t kVectorOvfl = 53;
constexpr uint8_t kVectorSnan = 54;
constexpr uint8_t kVectorUnsupported = 55;

// NMNEXC at busy-frame $38 (fpsp.h)
constexpr uint8_t kNmnexcUnsupported = 1u << 1;

// STAG and DTAG codes (UM 9.8)
constexpr unsigned kTagNormal = 0, kTagZero = 1, kTagInfinity = 2, kTagNan = 3,
                   kTagDenormX = 4, kTagDenormSD = 5;

constexpr unsigned kFmtLong = 0, kFmtSingle = 1, kFmtExtended = 2,
                   kFmtPacked = 3, kFmtWord = 4, kFmtDouble = 5, kFmtByte = 6;
constexpr unsigned kFormatBytes[8] = {4, 4, 12, 12, 2, 8, 1, 0};

// placeholder; finish charges the 68040's own time
constexpr unsigned kFpuCycles = 1;

constexpr uint16_t kSignBit = 0x8000u;
constexpr uint16_t kExponentMask = 0x7FFFu;
constexpr int kBias = 16383;
constexpr uint64_t kIntegerBit = 1ull << 63;
constexpr uint64_t kQuietBit = 1ull << 62;

bool negative(const Extended& e) { return (e.signExponent & kSignBit) != 0u; }
unsigned exponentOf(const Extended& e) { return e.signExponent & kExponentMask; }

unsigned tagOf(const Extended& e) {
    const unsigned exponent = exponentOf(e);
    if (exponent == kExponentMask)
        return (e.mantissa & ~kIntegerBit) == 0u ? kTagInfinity : kTagNan;
    // the integer bit decides, exponent 0 included (fpsp get_op.sa mk_norm)
    if (e.mantissa & kIntegerBit) return kTagNormal;
    return e.mantissa == 0u && exponent == 0u ? kTagZero : kTagDenormX;
}

bool isSignallingNan(const Extended& e) {
    return tagOf(e) == kTagNan && (e.mantissa & kQuietBit) == 0u;
}

Extended makeZero(bool sign) {
    Extended e;
    e.signExponent = sign ? kSignBit : 0u;
    return e;
}

Extended makeInfinity(bool sign) {
    Extended e;
    e.signExponent = uint16_t((sign ? kSignBit : 0u) | kExponentMask);
    e.mantissa = 0;
    return e;
}

// a disabled operand error stores this NAN (9.7.3.1)
Extended defaultNan() {
    Extended e;
    e.signExponent = kExponentMask;
    e.mantissa = ~0ull;
    return e;
}

Extended quieted(Extended e) {
    e.mantissa |= kQuietBit;
    return e;
}

// mantissa x 2^exponent, with a sticky bit
struct Exact {
    bool sign = false;
    int exponent = 0;
    u128 mantissa = 0;
    bool sticky = false;
};

int msbOf(u128 v) {
    const uint64_t high = uint64_t(v >> 64);
    if (high != 0u) return 127 - __builtin_clzll(high);
    const uint64_t low = uint64_t(v);
    return low == 0u ? -1 : 63 - __builtin_clzll(low);
}

// a normalised extended value, exactly
Exact unpack(const Extended& e) {
    Exact x;
    x.sign = negative(e);
    const unsigned exponent = exponentOf(e);
    x.exponent = int(exponent) - kBias - 63;   // exponent 0 is 2^-16383
    x.mantissa = e.mantissa;
    return x;
}

// E15 is the complement of exponent bit 14 (fpsp bugfix.sa)
bool impliedE15(const Extended& e) { return (exponentOf(e) & 0x4000u) == 0u; }

// an operand as the conversion unit holds it, with E15
Exact unpackInternal(const Extended& e, bool e15) {
    Exact x = unpack(e);
    const unsigned exponent = exponentOf(e);
    const bool bit14 = (exponent & 0x4000u) != 0u;
    if (e15 && bit14) x.exponent = int(exponent) - 0x8000 - kBias - 63;
    else if (!e15 && !bit14) x.exponent = int(exponent) + 0x8000 - kBias - 63;
    return x;
}

// the E1 state for FSAVE (UM table 9-16)
void recordE1(Mc68881::State040& st, Mc68881::State040::Frame frame,
              uint16_t cmdreg1b, const Extended& source, unsigned stag,
              bool sourceE15, const Extended& dest, unsigned dtag,
              bool destE15, uint32_t instruction) {
    st.frame = frame;
    st.cmdreg1b = cmdreg1b;
    st.cmdreg3b = 0;
    st.e1 = true;
    st.e3 = false;
    st.t = false;
    st.fpiarcu = instruction;
    st.stag = stag;
    st.dtag = dtag;
    st.ete15 = sourceE15;
    st.fpte15 = destE15;
    st.nmnexc = 0;
    st.fptemp = dest;
    st.etemp = source;
}

Exact fromInteger(int64_t v) {
    Exact x;
    x.sign = v < 0;
    x.mantissa = x.sign ? u128(uint64_t(0) - uint64_t(v)) : u128(uint64_t(v));
    return x;
}

// a rounding precision: bits and exponent range
struct Precision {
    unsigned bits;
    int emin;
    int emax;
};
constexpr Precision kSinglePrecision{24, -126, 127};
constexpr Precision kDoublePrecision{53, -1022, 1023};
// extended's denormal threshold is biased exponent 0 (fpsp round.sa)
constexpr Precision kExtendedPrecision{64, -16383, 16383};

// round: underflow check, round, overflow check (9.7.4)
struct Rounded {
    Extended value{};
    bool sign = false;
    bool inexact = false;
    bool overflow = false;
    bool underflow = false;  // tiny, before rounding (UM 9.7.5)
    bool zero = false;
    // the intermediate result, as a frame reports it
    int exponent = 0;  // normalised, before rounding
    uint64_t unrounded = 0;       ///< the top 64 bits, before rounding
    bool guard = false;           ///< relative to 64 bits
    bool round = false;
    bool sticky = false;
    uint64_t roundedMantissa = 0; ///< to the precision, left-justified
    int roundedExponent = 0;
    bool carry = false;  // the rounding carried out
};

// any bits of m below position n
bool anyBelow(u128 m, int n) {
    if (n <= 0) return false;
    if (n >= 128) return m != 0u;
    return (m & ((u128(1) << n) - 1u)) != 0u;
}

bool bitAt(u128 m, int n) { return n >= 0 && n < 128 && ((m >> n) & 1u) != 0u; }

Rounded roundExact(const Exact& x, const Precision& p, unsigned mode) {
    Rounded r;
    r.sign = x.sign;
    if (x.mantissa == 0u) {
        // an exact zero
        r.zero = true;
        r.value = makeZero(x.sign);
        return r;
    }
    const int msb = msbOf(x.mantissa);
    const int e = x.exponent + msb;
    r.exponent = e;

    // the frame's view: 64 bits, guard, round, sticky
    const int shift64 = msb - 63;
    if (shift64 >= 0) {
        r.unrounded = uint64_t(x.mantissa >> shift64);
        r.guard = bitAt(x.mantissa, shift64 - 1);
        r.round = bitAt(x.mantissa, shift64 - 2);
        r.sticky = anyBelow(x.mantissa, shift64 - 2) || x.sticky;
    } else {
        r.unrounded = uint64_t(x.mantissa << -shift64);
        r.sticky = x.sticky;
    }

    // round to the precision's own bits
    const int shift = msb - int(p.bits) + 1;
    u128 kept = 0;
    bool g = false, rest = false;
    if (shift > 0) {
        kept = x.mantissa >> shift;
        g = bitAt(x.mantissa, shift - 1);
        rest = anyBelow(x.mantissa, shift - 1) || x.sticky;
    } else {
        kept = x.mantissa << -shift;
        rest = x.sticky;
    }
    r.inexact = g || rest;
    bool up = false;
    switch (mode & 3u) {
        case 0: up = g && (rest || (kept & 1u) != 0u); break;   // RN
        case 1: up = false; break;                               // RZ
        case 2: up = x.sign && r.inexact; break;                 // RM
        case 3: up = !x.sign && r.inexact; break;                // RP
    }
    int re = e;
    if (up) {
        kept += 1u;
        if (kept == (u128(1) << p.bits)) {
            kept >>= 1;
            ++re;
            r.carry = true;
        }
    }
    r.roundedMantissa = uint64_t(kept) << (64u - p.bits);
    r.roundedExponent = re;
    r.underflow = e < p.emin;
    r.overflow = re > p.emax;
    if (!r.overflow && !r.underflow) {
        r.value.signExponent =
            uint16_t((x.sign ? kSignBit : 0u) | unsigned(re + kBias));
        r.value.mantissa = r.roundedMantissa;
    }
    return r;
}

// WBTEMP (UM table 9-16): E15 0 for overflow, 1 underflow
void fillWriteBack(Mc68881::State040& st, const Rounded& r, bool overflow,
                   bool underflow) {
    st.wbts = r.sign;
    const int biased = (overflow ? r.roundedExponent : r.exponent) + kBias;
    st.wbte = uint16_t(biased & kExponentMask);
    if (overflow) st.wbte15 = false;
    else if (underflow) st.wbte15 = true;
    else st.wbte15 = ((unsigned(biased) >> 15) & 1u) != 0u;
    st.wbtm = overflow ? r.roundedMantissa : r.unrounded;
    st.wbtm66 = overflow && r.carry;
    st.wbtm1 = !overflow && r.guard;
    st.wbtm0 = !overflow && r.round;
    st.sbit = !overflow && r.sticky;
}

// round to an integer in the FPCR mode; fits 63 bits
bool roundToInteger(const Exact& x, unsigned mode, int64_t& out,
                    bool& inexact) {
    const int msb = msbOf(x.mantissa);
    const int e = x.exponent + msb;      // value in [2^e, 2^(e+1))
    if (e > 62) return false;
    // the bits below the binary point
    const int fractionBits = -x.exponent;
    u128 whole = 0;
    bool g = false, rest = false;
    if (fractionBits <= 0) {
        whole = x.mantissa << -fractionBits;
        rest = x.sticky;
    } else if (fractionBits >= 128) {
        g = false;
        rest = x.mantissa != 0u || x.sticky;
    } else {
        whole = x.mantissa >> fractionBits;
        g = bitAt(x.mantissa, fractionBits - 1);
        rest = anyBelow(x.mantissa, fractionBits - 1) || x.sticky;
    }
    inexact = g || rest;
    bool up = false;
    switch (mode & 3u) {
        case 0: up = g && (rest || (whole & 1u) != 0u); break;
        case 1: up = false; break;
        case 2: up = x.sign && inexact; break;
        case 3: up = !x.sign && inexact; break;
    }
    if (up) whole += 1u;
    if (whole > u128(uint64_t(1) << 63)) return false;
    const uint64_t magnitude = uint64_t(whole);
    out = x.sign ? int64_t(uint64_t(0) - magnitude) : int64_t(magnitude);
    return !(x.sign ? magnitude > (uint64_t(1) << 63)
                    : magnitude > uint64_t(INT64_MAX));
}

Exact multiplyExact(const Exact& a, const Exact& b) {
    Exact x;
    x.sign = a.sign != b.sign;
    x.mantissa = u128(uint64_t(a.mantissa)) * u128(uint64_t(b.mantissa));
    x.exponent = a.exponent + b.exponent;
    return x;
}

Exact divideExact(const Exact& a, const Exact& b) {
    // two quotient digits, then the sticky remainder
    Exact x;
    x.sign = a.sign != b.sign;
    const uint64_t d = uint64_t(b.mantissa);
    const u128 n = u128(uint64_t(a.mantissa)) << 64;
    const u128 q = n / d;
    const u128 r = n % d;
    const u128 n2 = r << 62;
    const u128 q2 = n2 / d;
    x.mantissa = (q << 62) | q2;
    x.sticky = (n2 % d) != 0u;
    x.exponent = a.exponent - b.exponent - 64 - 62;
    return x;
}

Exact sqrtExact(const Exact& a) {
    // two radicand bits a step, to 72 bits
    Exact x;
    u128 m = u128(uint64_t(a.mantissa));
    int e = a.exponent;
    if ((e & 1) != 0) { m <<= 1; --e; }
    // m followed by the zero pairs the loop needs
    const int radicandBits = msbOf(m) + 1;
    const int pairs = (radicandBits + 1) / 2;
    const int steps = 72;
    u128 root = 0, rem = 0;
    for (int i = 0; i < steps; ++i) {
        const int pair = pairs - 1 - i;
        const unsigned two = pair >= 0 ? unsigned((m >> (2 * pair)) & 3u) : 0u;
        rem = (rem << 2) | two;
        const u128 trial = (root << 2) | 1u;
        if (rem >= trial) {
            rem -= trial;
            root = (root << 1) | 1u;
        } else {
            root <<= 1;
        }
    }
    x.mantissa = root;
    x.sticky = rem != 0u;
    // the root scaled back by 2^(e/2)
    x.exponent = e / 2 - (steps - pairs);
    return x;
}

Exact addExact(const Exact& a, Exact b, bool subtract) {
    if (subtract) b.sign = !b.sign;
    u128 am = u128(uint64_t(a.mantissa)) << 62;
    u128 bm = u128(uint64_t(b.mantissa)) << 62;
    int ae = a.exponent - 62, be = b.exponent - 62;
    bool as = a.sign, bs = b.sign;
    if (ae < be || (ae == be && am < bm)) {
        std::swap(am, bm);
        std::swap(ae, be);
        std::swap(as, bs);
    }
    const int d = ae - be;
    bool sticky = false;
    if (d >= 127) {
        sticky = bm != 0u;
        bm = 0;
    } else if (d > 0) {
        sticky = anyBelow(bm, d);
        bm >>= d;
    }
    Exact x;
    x.exponent = ae;
    x.sign = as;
    if (as == bs) {
        x.mantissa = am + bm;
        x.sticky = sticky;
    } else {
        // the smaller operand's lost bits
        x.mantissa = am - bm - (sticky ? 1u : 0u);
        x.sticky = sticky;
    }
    return x;
}

// single and double images, UM 9.3
Extended fromSingle(uint32_t bits, unsigned& tag) {
    Extended e;
    const bool sign = (bits >> 31) != 0u;
    const unsigned exponent = (bits >> 23) & 0xFFu;
    const uint64_t fraction = bits & 0x7FFFFFu;
    const uint16_t s = sign ? kSignBit : 0u;
    if (exponent == 0xFFu) {
        e.signExponent = uint16_t(s | kExponentMask);
        e.mantissa = fraction == 0u ? 0u : (kIntegerBit | (fraction << 40));
        tag = fraction == 0u ? kTagInfinity : kTagNan;
    } else if (exponent == 0u) {
        // a denormal single in ETEMP: exponent 0, integer bit 0 (figure 9-9)
        e.signExponent = s;
        e.mantissa = fraction << 40;
        tag = fraction == 0u ? kTagZero : kTagDenormSD;
    } else {
        e.signExponent = uint16_t(s | unsigned(int(exponent) - 127 + kBias));
        e.mantissa = kIntegerBit | (fraction << 40);
        tag = kTagNormal;
    }
    return e;
}

Extended fromDouble(uint64_t bits, unsigned& tag) {
    Extended e;
    const bool sign = (bits >> 63) != 0u;
    const unsigned exponent = unsigned((bits >> 52) & 0x7FFu);
    const uint64_t fraction = bits & 0xFFFFFFFFFFFFFull;
    const uint16_t s = sign ? kSignBit : 0u;
    if (exponent == 0x7FFu) {
        e.signExponent = uint16_t(s | kExponentMask);
        e.mantissa = fraction == 0u ? 0u : (kIntegerBit | (fraction << 11));
        tag = fraction == 0u ? kTagInfinity : kTagNan;
    } else if (exponent == 0u) {
        e.signExponent = s;
        e.mantissa = fraction << 11;
        tag = fraction == 0u ? kTagZero : kTagDenormSD;
    } else {
        e.signExponent = uint16_t(s | unsigned(int(exponent) - 1023 + kBias));
        e.mantissa = kIntegerBit | (fraction << 11);
        tag = kTagNormal;
    }
    return e;
}

Extended fromInt(int64_t v) {
    if (v == 0) return makeZero(false);
    const Rounded r = roundExact(fromInteger(v), kExtendedPrecision, 0);
    return r.value;
}

// accrued exceptions (UM 9.2.3.4)
uint32_t accrued(uint32_t exc) {
    uint32_t a = 0;
    if (exc & (kSnan | kOperr)) a |= kAexcIop;
    if (exc & kOvfl) a |= kAexcOvfl;
    if ((exc & kUnfl) && (exc & kInex2)) a |= kAexcUnfl;
    if (exc & kDz) a |= kAexcDz;
    if (exc & (kInex1 | kInex2 | kOvfl)) a |= kAexcInex;
    return a;
}

// priority order (UM 9.7); OVFL, UNFL always taken
uint8_t vectorFor(uint32_t exc, uint32_t enable) {
    if ((exc & kSnan) && (enable & kSnan)) return kVectorSnan;
    if ((exc & kOperr) && (enable & kOperr)) return kVectorOperr;
    if (exc & kOvfl) return kVectorOvfl;
    if (exc & kUnfl) return kVectorUnfl;
    if ((exc & kDz) && (enable & kDz)) return kVectorDz;
    if ((exc & (kInex1 | kInex2)) && (enable & (kInex1 | kInex2)))
        return kVectorInex;
    return 0;
}

// CMDREG1B and CMDREG3B (UM 9.8, figure 9-11)
uint16_t cmdreg1bOf(uint16_t command) {
    if ((command & 0x7Fu) == 0x04u) return uint16_t((command & ~0x7Fu) | 0x05u);
    return command;
}

uint16_t cmdreg3bOf(uint16_t cmdreg1b) {
    const unsigned cmd = cmdreg1b & 0x7Fu;
    const unsigned mapped = (cmd & 0x43u) | ((cmd & 0x04u) << 3) |
                            ((cmd >> 1) & 0x1Cu);
    return uint16_t((cmdreg1b & 0x0380u) | mapped);
}

enum class Op { Move, Sqrt, Abs, Neg, Div, Add, Mul, Sub, Cmp, Tst, None };

// the implemented opmodes and their forced precision
Op implemented(unsigned opmode, unsigned& forced) {
    forced = 0;
    switch (opmode) {
        case 0x00: return Op::Move;
        case 0x40: forced = 1; return Op::Move;
        case 0x44: forced = 2; return Op::Move;
        case 0x04: return Op::Sqrt;
        case 0x41: forced = 1; return Op::Sqrt;
        case 0x45: forced = 2; return Op::Sqrt;
        case 0x18: return Op::Abs;
        case 0x58: forced = 1; return Op::Abs;
        case 0x5C: forced = 2; return Op::Abs;
        case 0x1A: return Op::Neg;
        case 0x5A: forced = 1; return Op::Neg;
        case 0x5E: forced = 2; return Op::Neg;
        case 0x20: return Op::Div;
        case 0x60: forced = 1; return Op::Div;
        case 0x64: forced = 2; return Op::Div;
        case 0x22: return Op::Add;
        case 0x62: forced = 1; return Op::Add;
        case 0x66: forced = 2; return Op::Add;
        case 0x23: return Op::Mul;
        case 0x63: forced = 1; return Op::Mul;
        case 0x67: forced = 2; return Op::Mul;
        case 0x28: return Op::Sub;
        case 0x68: forced = 1; return Op::Sub;
        case 0x6C: forced = 2; return Op::Sub;
        case 0x38: return Op::Cmp;
        case 0x3A: return Op::Tst;
        default: return Op::None;
    }
}

// software supported opmodes (PRM table A-1, UM table 9-10)
bool softwareSupported(unsigned opmode) {
    switch (opmode) {
        case 0x01: case 0x02: case 0x03: case 0x06: case 0x08: case 0x09:
        case 0x0A: case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x10:
        case 0x11: case 0x12: case 0x14: case 0x15: case 0x16: case 0x19:
        case 0x1C: case 0x1D: case 0x1E: case 0x1F: case 0x21: case 0x24:
        case 0x25: case 0x26: case 0x27:
            return true;
        default:
            return opmode >= 0x30u && opmode <= 0x37u;   // FSINCOS
    }
}

bool dyadic(Op op) {
    return op == Op::Div || op == Op::Add || op == Op::Mul || op == Op::Sub ||
           op == Op::Cmp;
}

// E3: OVFL, UNFL, INEX2 of the five in write-back (UM 9.8)
bool writeBackStage(Op op) {
    return op == Op::Div || op == Op::Add || op == Op::Mul || op == Op::Sub ||
           op == Op::Sqrt;
}

// the fpu's own time, half clocks (UM 10.7.3); FTST as FCMP
unsigned fpuHalfClocks(Op op, bool fromMemory, unsigned format,
                       unsigned precision, unsigned stag, unsigned dtag,
                       bool negativeSource) {
    const bool special = stag == kTagZero || stag == kTagInfinity ||
                         stag == kTagNan || dtag == kTagInfinity ||
                         dtag == kTagNan;
    const bool extendedSource = fromMemory && (format == kFmtExtended);
    const unsigned slow = extendedSource ? 2u : 0u;    // "3(4)" for X
    switch (op) {
        case Op::Add:
        case Op::Sub:
            if ((stag == kTagZero && dtag == kTagZero) || stag == kTagInfinity ||
                dtag == kTagInfinity || stag == kTagNan || dtag == kTagNan)
                return 8u + slow;
            return 14u + slow;                           // 2(3) + 3 + 2(3)
        case Op::Cmp:
        case Op::Tst:
            if ((stag == kTagZero && dtag == kTagZero) || stag == kTagInfinity ||
                dtag == kTagInfinity || stag == kTagNan || dtag == kTagNan)
                return 8u + slow;
            return 12u + slow;                           // 2(3) + 3 + 1
        case Op::Mul:
            return special || dtag == kTagZero ? 8u + slow : 18u + slow;
        case Op::Div:
            return special || dtag == kTagZero ? 8u + slow : 83u + slow;
        case Op::Sqrt:
            return special ? 8u + slow : 214u + slow;
        case Op::Move:
        case Op::Abs:
        case Op::Neg: {
            const bool nan = stag == kTagNan;
            const bool zeroInf = stag == kTagZero || stag == kTagInfinity;
            const bool toSD = precision == 1u || precision == 2u;
            if (!fromMemory) {
                if (!toSD) return nan ? 6u : 4u;
                return nan ? 8u : zeroInf ? 6u : 10u;
            }
            switch (format) {
                case kFmtSingle:
                    return nan ? 8u : 6u;
                case kFmtDouble:
                    if (precision != 1u) return nan ? 8u : 6u;
                    return nan ? 10u : zeroInf ? 8u : 10u;
                case kFmtExtended:
                    if (!toSD) return nan ? 10u : 8u;
                    return nan ? 12u : zeroInf ? 10u : 12u;
                default:                                   // B, W, L
                    return negativeSource ? 17u : 16u;     // 1.5+5+2 / 1.5+4.5+2
            }
        }
        default:
            return 0u;
    }
}

// --- the basic arithmetic, shared with the mc68881 ---

struct Outcome {
    Extended result{};
    uint32_t exc = 0;
    Rounded rounded{};
    bool rounds = false;  // rounded holds the answer
};

// the operation's special cases, or its exact result rounded
Outcome computeBasic(Op op, const Extended& source, unsigned stag,
                     const Exact& sourceExact, const Extended& dest,
                     unsigned dtag, const Exact& destExact,
                     const Precision& precision, unsigned rmode) {
    Outcome o;
    uint32_t& exc = o.exc;
    Extended& result = o.result;
    Rounded& rounded = o.rounded;
    bool& rounds = o.rounds;

    const bool srcNan = stag == kTagNan;
    const bool dstNan = dyadic(op) && dtag == kTagNan;
    if (isSignallingNan(source) && srcNan) exc |= kSnan;
    if (dyadic(op) && isSignallingNan(dest)) exc |= kSnan;

    if (srcNan || dstNan) {
        // a NAN operand, quieted; with two, the destination's
        result = quieted(dstNan ? dest : source);
        return o;
    }
    const bool sInf = stag == kTagInfinity, dInf = dtag == kTagInfinity;
    const bool sZero = stag == kTagZero, dZero = dtag == kTagZero;
    const bool sNeg = negative(source), dNeg = negative(dest);
    switch (op) {
        case Op::Move:
        case Op::Tst:
            if (sInf || sZero) result = source;
            else { rounded = roundExact(sourceExact, precision, rmode); rounds = true; }
            break;
        case Op::Abs:
        case Op::Neg: {
            Extended s = source;
            if (op == Op::Abs) s.signExponent &= kExponentMask;
            else s.signExponent ^= kSignBit;
            Exact sx = sourceExact;
            sx.sign = negative(s);
            if (sInf || sZero) result = s;
            else { rounded = roundExact(sx, precision, rmode); rounds = true; }
            break;
        }
        case Op::Sqrt:
            if (sZero) result = source;
            else if (sNeg) { exc |= kOperr; result = defaultNan(); }
            else if (sInf) result = source;
            else { rounded = roundExact(sqrtExact(sourceExact), precision, rmode); rounds = true; }
            break;
        case Op::Mul:
            if ((sInf && dZero) || (sZero && dInf)) {
                exc |= kOperr; result = defaultNan();
            } else if (sInf || dInf) {
                result = makeInfinity(sNeg != dNeg);
            } else if (sZero || dZero) {
                result = makeZero(sNeg != dNeg);
            } else {
                rounded = roundExact(multiplyExact(destExact, sourceExact), precision, rmode);
                rounds = true;
            }
            break;
        case Op::Div:
            if ((sZero && dZero) || (sInf && dInf)) {
                exc |= kOperr; result = defaultNan();
            } else if (sZero) {
                exc |= kDz; result = makeInfinity(sNeg != dNeg);
            } else if (dInf) {
                result = makeInfinity(sNeg != dNeg);
            } else if (sInf || dZero) {
                result = makeZero(sNeg != dNeg);
            } else {
                rounded = roundExact(divideExact(destExact, sourceExact), precision, rmode);
                rounds = true;
            }
            break;
        case Op::Add:
        case Op::Sub:
        case Op::Cmp: {
            const bool subtract = op != Op::Add;
            const bool effSNeg = subtract ? !sNeg : sNeg;
            if (sInf && dInf) {
                if (effSNeg != dNeg) {
                    if (op == Op::Cmp) {
                        // equal infinities compare as a zero difference
                        result = makeZero(dNeg);
                    } else {
                        exc |= kOperr;
                        result = defaultNan();
                    }
                } else {
                    result = dest;
                }
            } else if (dInf) {
                result = dest;
            } else if (sInf) {
                result = makeInfinity(effSNeg);
            } else if (sZero && dZero) {
                // opposite zeros sum to +0, except rounding to minus
                const bool sign = (dNeg == effSNeg) ? dNeg : (rmode == 2u);
                result = makeZero(sign);
            } else if (sZero) {
                rounded = roundExact(destExact, precision, rmode); rounds = true;
            } else if (dZero) {
                Exact sx = sourceExact;
                if (subtract) sx.sign = !sx.sign;
                rounded = roundExact(sx, precision, rmode); rounds = true;
            } else {
                const Exact sum = addExact(destExact, sourceExact, subtract);
                if (sum.mantissa == 0u && !sum.sticky) result = makeZero(rmode == 2u);
                else { rounded = roundExact(sum, precision, rmode); rounds = true; }
            }
            break;
        }
        case Op::None:
            break;
    }

    if (rounds) {
        if (rounded.inexact) exc |= kInex2;
        if (rounded.underflow) exc |= kUnfl;
        if (rounded.overflow) exc |= kOvfl;
        result = rounded.value;
    }
    return o;
}

// --- the mc68881's own overflow and underflow results ---

// a trap-disabled overflow: infinity, or the largest number (MC68881UM 6.1.4)
bool overflowGivesLargest(bool sign, unsigned rmode) {
    return rmode == 1u || (rmode == 2u && !sign) || (rmode == 3u && sign);
}

Extended overflowed(bool sign, const Precision& p, unsigned rmode) {
    if (!overflowGivesLargest(sign, rmode)) return makeInfinity(sign);
    Extended e;
    e.signExponent = uint16_t((sign ? kSignBit : 0u) | unsigned(p.emax + kBias));
    e.mantissa = ~0ull << (64u - p.bits);
    return e;
}

// a trap-disabled underflow: denormalised, then rounded (MC68881UM 6.1.5);
// the result in units of the smallest denormal
u128 denormalKept(const Rounded& r, const Precision& p, unsigned rmode,
                  bool& inexact) {
    // the intermediate: 64 bits, guard, round, sticky
    const u128 m = (u128(r.unrounded) << 2) | (u128(r.guard) << 1) | u128(r.round);
    const int lowest = r.exponent - 63 - 2;           // weight of m's bit 0
    const int granule = p.emin - int(p.bits) + 1;     // the smallest denormal
    const int shift = granule - lowest;
    u128 kept = m;
    bool g = false, rest = r.sticky;
    if (shift > 0) {
        kept = shift >= 128 ? 0 : m >> shift;
        g = bitAt(m, shift - 1);
        rest = rest || anyBelow(m, shift - 1);
    }
    inexact = g || rest;
    bool up = false;
    switch (rmode & 3u) {
        case 0: up = g && (rest || (kept & 1u) != 0u); break;
        case 1: up = false; break;
        case 2: up = r.sign && inexact; break;
        case 3: up = !r.sign && inexact; break;
    }
    if (up) kept += 1u;
    return kept;
}

// the same, as a register holds it
Extended denormalised(const Rounded& r, const Precision& p, unsigned rmode,
                      bool& inexact) {
    const u128 kept = denormalKept(r, p, rmode, inexact);
    if (kept == 0u) return makeZero(r.sign);
    const int granule = p.emin - int(p.bits) + 1;

    Extended e;
    if (p.bits == kExtendedPrecision.bits) {
        // an extended denormal: exponent 0 is 2^-16383
        e.signExponent = r.sign ? kSignBit : 0u;
        e.mantissa = uint64_t(kept);
        return e;
    }
    // single or double: a normal number in the register's format
    const int msb = msbOf(kept);
    e.signExponent = uint16_t((r.sign ? kSignBit : 0u) |
                              unsigned(granule + msb + kBias));
    e.mantissa = uint64_t(kept) << (63 - msb);
    return e;
}

// the intermediate rounded to 64 bits, exponent biased by
// $3FFF - $6000 for overflow, + $6000 for underflow (6.1.4, 6.1.5)
Extended wrappedIntermediate(const Rounded& r, unsigned rmode, bool overflow) {
    constexpr int kWrap = 0x6000;
    uint64_t kept = r.unrounded;
    int exponent = r.exponent;
    const bool rest = r.round || r.sticky;
    bool up = false;
    switch (rmode & 3u) {
        case 0: up = r.guard && (rest || (kept & 1u) != 0u); break;
        case 1: up = false; break;
        case 2: up = r.sign && (r.guard || rest); break;
        case 3: up = !r.sign && (r.guard || rest); break;
    }
    if (up && ++kept == 0u) {
        kept = kIntegerBit;
        ++exponent;
    }
    const int biased = exponent + kBias + (overflow ? -kWrap : kWrap);
    Extended e;
    e.signExponent = uint16_t((r.sign ? kSignBit : 0u) |
                              (unsigned(biased) & kExponentMask));
    e.mantissa = kept;
    return e;
}

// the trap-disabled overflow or underflow result, in limit's range
void terminate881(Outcome& o, const Precision& limit, unsigned rmode,
                  Extended& wrapped) {
    if (o.rounds && o.rounded.overflow) {
        wrapped = wrappedIntermediate(o.rounded, rmode, true);
        o.result = overflowed(o.rounded.sign, limit, rmode);
    } else if (o.rounds && o.rounded.underflow) {
        wrapped = wrappedIntermediate(o.rounded, rmode, false);
        bool inexact = false;
        o.result = denormalised(o.rounded, limit, rmode, inexact);
        o.exc = (o.exc & ~kInex2) | (inexact ? kInex2 : 0u);
    }
}

// --- the mc68881's other operations, exactly ---

void roundInto(Outcome& o, const Exact& x, const Precision& p, unsigned rmode) {
    o.rounded = roundExact(x, p, rmode);
    o.rounds = true;
    if (o.rounded.inexact) o.exc |= kInex2;
    if (o.rounded.underflow) o.exc |= kUnfl;
    if (o.rounded.overflow) o.exc |= kOvfl;
    o.result = o.rounded.value;
}

// the integer bit at bit 63
Exact normalised(Exact x) {
    const int msb = msbOf(x.mantissa);
    if (msb >= 0 && msb < 63) {
        x.mantissa <<= unsigned(63 - msb);
        x.exponent -= 63 - msb;
    }
    return x;
}

// the integer part, rounded in the given mode (fint 4-49)
Exact integerPart(const Exact& x, unsigned mode, bool& inexact) {
    inexact = false;
    if (x.exponent >= 0) return x;   // no bits below the point
    const int fractionBits = -x.exponent;
    u128 whole = 0;
    bool g = false, rest = false;
    if (fractionBits >= 128) {
        rest = x.mantissa != 0u || x.sticky;
    } else {
        whole = x.mantissa >> fractionBits;
        g = bitAt(x.mantissa, fractionBits - 1);
        rest = anyBelow(x.mantissa, fractionBits - 1) || x.sticky;
    }
    inexact = g || rest;
    bool up = false;
    switch (mode & 3u) {
        case 0: up = g && (rest || (whole & 1u) != 0u); break;
        case 1: up = false; break;
        case 2: up = x.sign && inexact; break;
        case 3: up = !x.sign && inexact; break;
    }
    if (up) whole += 1u;
    Exact r;
    r.sign = x.sign;
    r.mantissa = whole;
    return r;
}

// fmod and frem: dest - source x N, N chopped or rounded to nearest
// (4-61, 4-85); bits gets the low bits of |N|
Exact remainderExact(const Exact& d, const Exact& s, bool nearest,
                     unsigned& bits) {
    const Exact a = normalised(d), b = normalised(s);
    const int diff = a.exponent - b.exponent;
    const u128 m = b.mantissa;
    u128 r = a.mantissa;
    int exponent = a.exponent;
    unsigned q = 0;
    if (diff >= 0) {
        // one quotient bit a step; r stays below 2m
        for (int k = 0; k <= diff; ++k) {
            q <<= 1;
            if (r >= m) { r -= m; q |= 1u; }
            if (k < diff) r <<= 1;
        }
        exponent = b.exponent;
    }
    Exact x;
    x.sign = d.sign;
    if (nearest) {
        // past half the divisor, or half with N odd, takes N up
        bool up = false;
        if (diff >= 0) {
            const u128 twice = r << 1;
            up = twice > m || (twice == m && (q & 1u) != 0u);
            if (up) r = m - r;
        } else if (diff == -1) {
            up = a.mantissa > m;
            if (up) r = (m << 1) - a.mantissa;   // at the dividend's weight
        }
        if (up) {
            ++q;
            x.sign = !x.sign;
        }
    }
    x.mantissa = r;
    x.exponent = exponent;
    bits = q;
    return x;
}

// fsglmul, fsgldiv: a single mantissa, extended's range (4.5.5.2)
constexpr Precision kSingleExtendedRange{24, -16383, 16383};
// the operands' mantissas cut to 24 bits (4.5.5.2)
constexpr u128 kBelowSingle = (u128(1) << 40) - 1u;
// a scale of 2^14 or more always overflows or underflows (fscale 4-93)
constexpr u128 kScaleLimit = u128(1) << 14;
// beyond any extended exponent, denormals included
constexpr int kScaleBeyond = 1 << 16;

}  // namespace

uint8_t mc68881Vector(uint32_t exc, uint32_t enable) {
    // the highest enabled, BSUN first (2.2.1, table 6-1)
    const uint32_t hit = exc & enable;
    if (hit & kBsun) return kVectorBsun;
    if (hit & kSnan) return kVectorSnan;
    if (hit & kOperr) return kVectorOperr;
    if (hit & kOvfl) return kVectorOvfl;
    if (hit & kUnfl) return kVectorUnfl;
    if (hit & kDz) return kVectorDz;
    if (hit & (kInex2 | kInex1)) return kVectorInex;
    // a disabled overflow takes an enabled inexact trap (6.1.7)
    if ((exc & kOvfl) && (enable & (kInex2 | kInex1))) return kVectorInex;
    return 0;
}

bool mc68881Withholds(uint32_t exc, uint32_t enable) {
    return (exc & enable & (kSnan | kOperr | kDz)) != 0u;
}

bool mc68881Arithmetic(unsigned opmode, const Mc68881::Extended& source,
                       const Mc68881::Extended& dest, uint32_t fpcr,
                       Mc68881::Extended& result, uint32_t& exc,
                       Mc68881::Extended& wrapped) {
    // the 68881's own opmodes are below $40
    unsigned forced = 0;
    const Op op = opmode < 0x40u ? implemented(opmode, forced) : Op::None;
    if (op == Op::None) return false;
    const unsigned rmode = (fpcr >> 4) & 3u;
    const unsigned precisionCode = (fpcr >> 6) & 3u;
    const Precision& precision = precisionCode == 1u ? kSinglePrecision
                               : precisionCode == 2u ? kDoublePrecision
                                                     : kExtendedPrecision;
    Outcome o = computeBasic(op, source, tagOf(source), unpack(source), dest,
                             tagOf(dest), unpack(dest), precision, rmode);
    if (op == Op::Cmp || op == Op::Tst) {
        // only SNAN; the codes come from the exact difference (4-32, 4-121)
        o.exc &= kSnan;
        if (o.rounds) {
            Extended e;
            e.signExponent = uint16_t((o.rounded.sign ? kSignBit : 0u) | kBias);
            e.mantissa = kIntegerBit;
            o.result = op == Op::Tst && !o.rounded.overflow && !o.rounded.underflow
                           ? o.rounded.value : e;
        }
    } else {
        terminate881(o, precision, rmode, wrapped);
    }
    result = o.result;
    exc = o.exc;
    return true;
}

bool mc68881Exact(unsigned opmode, const Mc68881::Extended& source,
                  const Mc68881::Extended& dest, uint32_t fpcr,
                  Mc68881::Extended& result, uint32_t& exc,
                  Mc68881::Extended& wrapped, int& quotient) {
    quotient = -1;
    const bool twoOperands = opmode == 0x21 || opmode == 0x24 ||
                             opmode == 0x25 || opmode == 0x26 || opmode == 0x27;
    const bool oneOperand = opmode == 0x01 || opmode == 0x03 ||
                            opmode == 0x1E || opmode == 0x1F;
    if (!twoOperands && !oneOperand) return false;
    const unsigned rmode = (fpcr >> 4) & 3u;
    const unsigned precisionCode = (fpcr >> 6) & 3u;
    const Precision& precision = precisionCode == 1u ? kSinglePrecision
                               : precisionCode == 2u ? kDoublePrecision
                                                     : kExtendedPrecision;
    const unsigned stag = tagOf(source), dtag = tagOf(dest);
    const bool sNeg = negative(source), dNeg = negative(dest);
    const bool remainder = opmode == 0x21 || opmode == 0x25;
    // the quotient's sign is the operands' signs exclusive-ored (4-62)
    if (remainder) quotient = sNeg != dNeg ? 0x80 : 0;

    Outcome o;
    // a nan operand, quieted; with two, the destination's (4.5.4)
    const bool srcNan = stag == kTagNan;
    const bool dstNan = twoOperands && dtag == kTagNan;
    if (srcNan && isSignallingNan(source)) o.exc |= kSnan;
    if (dstNan && isSignallingNan(dest)) o.exc |= kSnan;
    if (srcNan || dstNan) {
        result = quieted(dstNan ? dest : source);
        exc = o.exc;
        return true;
    }
    const bool sInf = stag == kTagInfinity, dInf = dtag == kTagInfinity;
    const bool sZero = stag == kTagZero, dZero = dtag == kTagZero;
    const Exact sx = unpack(source), dx = unpack(dest);
    const Precision* limit = &precision;

    switch (opmode) {
        case 0x01:      // FINT
        case 0x03: {    // FINTRZ, always toward zero
            if (sInf || sZero) { o.result = source; break; }
            bool inexact = false;
            const Exact whole = integerPart(sx, opmode == 0x03 ? 1u : rmode, inexact);
            if (whole.mantissa == 0u) o.result = makeZero(sNeg);
            else roundInto(o, whole, precision, rmode);
            if (inexact) o.exc |= kInex2;
            break;
        }
        case 0x1E:      // FGETEXP, the unbiased exponent
        case 0x1F:      // FGETMAN, the mantissa in [1, 2)
            if (sInf) {
                o.exc |= kOperr;
                o.result = defaultNan();
            } else if (sZero) {
                o.result = source;
            } else if (opmode == 0x1E) {
                roundInto(o, fromInteger(sx.exponent + msbOf(sx.mantissa)),
                          precision, rmode);
            } else {
                Exact m = sx;
                m.exponent = -msbOf(sx.mantissa);
                roundInto(o, m, precision, rmode);
            }
            break;
        case 0x21:      // FMOD
        case 0x25:      // FREM
            if (sZero || dInf) {
                o.exc |= kOperr;
                o.result = defaultNan();
            } else if (dZero) {
                o.result = dest;
            } else if (sInf) {
                roundInto(o, dx, precision, rmode);   // fpn, rounded
            } else {
                unsigned bits = 0;
                const Exact r = remainderExact(dx, sx, opmode == 0x25, bits);
                quotient |= int(bits & 0x7Fu);
                if (r.mantissa == 0u) o.result = makeZero(dNeg);
                else roundInto(o, r, precision, rmode);
            }
            break;
        case 0x26: {    // FSCALE
            if (sInf) {
                o.exc |= kOperr;
                o.result = defaultNan();
            } else if (dInf || dZero) {
                o.result = dest;
            } else if (sZero) {
                roundInto(o, dx, precision, rmode);
            } else {
                // the scale chopped to an integer
                bool chopped = false;
                const Exact n = integerPart(sx, 1u, chopped);
                const bool large = n.exponent > 0 || n.mantissa >= kScaleLimit;
                const int magnitude = large ? kScaleBeyond : int(n.mantissa);
                Exact scaled = dx;
                scaled.exponent += sNeg ? -magnitude : magnitude;
                roundInto(o, scaled, precision, rmode);
            }
            break;
        }
        case 0x24:      // FSGLDIV
        case 0x27: {    // FSGLMUL
            // an overflow or underflow returns an extended number (4.5.5.2)
            limit = &kExtendedPrecision;
            Exact s24 = normalised(sx), d24 = normalised(dx);
            s24.mantissa &= ~kBelowSingle;
            d24.mantissa &= ~kBelowSingle;
            o = computeBasic(opmode == 0x24 ? Op::Div : Op::Mul, source, stag,
                             s24, dest, dtag, d24, kSingleExtendedRange, rmode);
            break;
        }
    }
    terminate881(o, *limit, rmode, wrapped);
    result = o.result;
    exc = o.exc;
    return true;
}

uint32_t mc68881Accrued(uint32_t exc) { return accrued(exc); }

bool mc68881MoveOut(unsigned format, const Mc68881::Extended& source,
                    uint32_t fpcr, uint64_t& image, Mc68881::Extended& imageX,
                    uint32_t& exc) {
    exc = 0;
    image = 0;
    imageX = {};
    const unsigned rmode = (fpcr >> 4) & 3u;
    const unsigned stag = tagOf(source);
    const bool sign = negative(source);
    const bool zero = stag == kTagZero || (stag != kTagNan &&
                      stag != kTagInfinity && source.mantissa == 0u);

    if (format == kFmtByte || format == kFmtWord || format == kFmtLong) {
        // rounded in the fpcr's mode; out of range is OPERR, the
        // largest integer of the sign (6.1.3); a NAN gives its top bits
        const int bits = format == kFmtByte ? 8 : format == kFmtWord ? 16 : 32;
        const int64_t lo = -(int64_t(1) << (bits - 1));
        const int64_t hi = (int64_t(1) << (bits - 1)) - 1;
        const uint64_t mask = (uint64_t(1) << bits) - 1u;
        if (stag == kTagNan) {
            exc |= isSignallingNan(source) ? kSnan : kOperr;
            image = (quieted(source).mantissa >> (64 - bits)) & mask;
        } else if (stag == kTagInfinity) {
            exc |= kOperr;
            image = uint64_t(sign ? lo : hi) & mask;
        } else if (!zero) {
            int64_t v = 0;
            bool inexact = false;
            if (!roundToInteger(unpack(source), rmode, v, inexact) ||
                v < lo || v > hi) {
                exc |= kOperr;
                v = sign ? lo : hi;
            } else if (inexact) {
                exc |= kInex2;
            }
            image = uint64_t(v) & mask;
        }
        return true;
    }
    if (format != kFmtSingle && format != kFmtDouble && format != kFmtExtended)
        return false;

    // the destination format is the precision (6.1.4, 6.1.5)
    const bool single = format == kFmtSingle;
    const Precision& p = single ? kSinglePrecision
                       : format == kFmtDouble ? kDoublePrecision
                                              : kExtendedPrecision;
    const unsigned fraction = p.bits - 1u;
    const uint64_t signBit = single ? (1ull << 31) : (1ull << 63);
    const uint64_t exponentAll = single ? 0xFFull : 0x7FFull;
    const int bias = single ? 127 : 1023;
    const uint64_t fractionMask = (1ull << fraction) - 1u;
    const uint64_t s = sign ? signBit : 0u;
    const bool extended = format == kFmtExtended;

    if (stag == kTagNan) {
        // quieted, the rest truncated (6.1.2)
        if (isSignallingNan(source)) exc |= kSnan;
        const Extended q = quieted(source);
        if (extended) imageX = q;
        else image = s | (exponentAll << fraction) |
                     ((q.mantissa >> (63u - fraction)) & fractionMask);
        return true;
    }
    if (stag == kTagInfinity || zero) {
        if (extended) imageX = zero ? makeZero(sign) : source;
        else image = s | (stag == kTagInfinity ? exponentAll << fraction : 0u);
        return true;
    }

    const Rounded r = roundExact(unpack(source), p, rmode);
    if (r.inexact) exc |= kInex2;
    if (r.overflow) {
        exc |= kOvfl;
        if (extended) imageX = overflowed(sign, p, rmode);
        else if (overflowGivesLargest(sign, rmode))
            image = s | ((exponentAll - 1u) << fraction) | fractionMask;
        else
            image = s | (exponentAll << fraction);
    } else if (r.underflow) {
        exc |= kUnfl;
        bool inexact = false;
        if (extended) {
            imageX = denormalised(r, p, rmode, inexact);
        } else {
            // a denormal's bits are its count of the smallest one
            image = s | uint64_t(denormalKept(r, p, rmode, inexact));
        }
        exc = (exc & ~kInex2) | (inexact ? kInex2 : 0u);
    } else if (extended) {
        imageX = r.value;
    } else {
        image = s | (uint64_t(r.roundedExponent + bias) << fraction) |
                ((r.roundedMantissa >> (63u - fraction)) & fractionMask);
    }
    return true;
}

// --- dispatcher ---

unsigned M68000::executeFpu040(uint16_t opcode) {
    Mc68881& fpu = *fpu_;
    const unsigned type = (opcode >> 6) & 7u;
    // neither implemented nor recognised: F-line (9.6.1)
    if (type >= 6u) return raiseException(vec::kLineF, true);

    if (type == 4u || type == 5u) {
        if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
        return type == 4u ? fsave040(opcode) : frestore040(opcode);
    }

    // a pending exception is taken first (UM 9.7.1, 9.8)
    if (fpu.state040().pendingVector != 0u)
        return raiseException(fpu.state040().pendingVector, true);

    if (type == 0u) return fpuGeneral040(opcode);
    return fpuConditional040(opcode, type);
}

// --- conditions ---

unsigned M68000::fpuConditional040(uint16_t opcode, unsigned type) {
    Mc68881& fpu = *fpu_;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    unsigned predicate = 0;
    if (type == 1u) {
        const uint16_t command = fetchWord();
        if (faulted()) return 0;
        predicate = command & 0x3Fu;
    } else {
        predicate = opcode & 0x3Fu;
    }

    // BSUN on NAN with a nonaware predicate (9.7.1)
    bool unordered = false;
    const bool taken = fpu.evaluate(predicate, unordered);
    fpuConditionTrue040_ = taken;
    if (unordered) {
        fpu.setStatusRegister(fpu.statusRegister() | kBsun | kAexcIop);
        if (fpu.controlRegister() & kBsun) {
            // rewound: the instruction is restarted
            return raiseException(kVectorBsun, true);
        }
    }

    if (type == 2u || type == 3u) {                        // FBcc
        const uint32_t base = s_.pc;
        const int32_t displacement = type == 2u
            ? int32_t(int16_t(fetchWord())) : int32_t(fetchLong());
        if (faulted()) return 0;
        if (taken) jumpTo(uint32_t(base + displacement));
        return kFpuCycles;
    }
    if (mode == 1u) {                                      // FDBcc
        const uint32_t base = s_.pc;
        const int32_t displacement = int16_t(fetchWord());
        if (faulted()) return 0;
        if (taken) return kFpuCycles;
        const uint16_t counter = uint16_t((s_.d[reg] & 0xFFFFu) - 1u);
        s_.d[reg] = (s_.d[reg] & 0xFFFF0000u) | counter;
        if (counter != 0xFFFFu) jumpTo(uint32_t(base + displacement));
        return kFpuCycles;
    }
    if (mode == 7u && (reg == 2u || reg == 3u || reg == 4u)) {   // FTRAPcc
        if (reg == 2u) fetchWord();
        else if (reg == 3u) fetchLong();
        if (faulted()) return 0;
        if (taken) return raiseFormatTwo(vec::kTrapv);
        return kFpuCycles;
    }
    const Operand op = resolve(mode, reg, Size::Byte);     // FScc
    if (op.mode == EaMode::AddressRegister || op.mode == EaMode::Immediate ||
        op.mode == EaMode::Invalid)
        return raiseException(vec::kLineF, true);
    writeOperand(op, Size::Byte, taken ? 0xFFu : 0x00u);
    if (faulted()) return 0;
    return kFpuCycles;
}

// --- operands ---

bool M68000::fpuSource040(uint16_t opcode, unsigned format, Extended& out,
                          unsigned& tag, Address& ea, bool& packed,
                          uint32_t& packedHigh) {
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    packed = false;
    ea = 0;
    auto integer = [&](int64_t v) {
        out = fromInt(v);
        tag = v == 0 ? kTagZero : kTagNormal;
        return true;
    };
    if (mode == 0u) {
        const uint32_t v = s_.d[reg];
        switch (format) {
            case kFmtByte: return integer(int8_t(v));
            case kFmtWord: return integer(int16_t(v));
            case kFmtLong: return integer(int32_t(v));
            case kFmtSingle: out = fromSingle(v, tag); return true;
            default: return false;
        }
    }
    if (mode == 1u) return false;
    const unsigned bytes = kFormatBytes[format];
    if (mode == 7u && reg == 4u) {
        // immediate: its address is the pc
        ea = s_.pc;
        switch (format) {
            case kFmtByte: { const uint16_t w = fetchWord(); if (faulted()) return false; return integer(int8_t(w)); }
            case kFmtWord: { const uint16_t w = fetchWord(); if (faulted()) return false; return integer(int16_t(w)); }
            case kFmtLong: { const uint32_t l = fetchLong(); if (faulted()) return false; return integer(int32_t(l)); }
            case kFmtSingle: { const uint32_t l = fetchLong(); if (faulted()) return false; out = fromSingle(l, tag); return true; }
            case kFmtDouble: {
                const uint64_t hi = fetchLong();
                const uint64_t lo = fetchLong();
                if (faulted()) return false;
                out = fromDouble((hi << 32) | lo, tag);
                return true;
            }
            case kFmtExtended:
            case kFmtPacked: {
                const uint32_t first = fetchLong();
                const uint64_t hi = fetchLong();
                const uint64_t lo = fetchLong();
                if (faulted()) return false;
                if (format == kFmtPacked) {
                    packed = true;
                    packedHigh = first;
                    out.signExponent = 0;
                    out.mantissa = (hi << 32) | lo;
                    return true;
                }
                out.signExponent = uint16_t(first >> 16);
                out.reserved = uint16_t(first);
                out.mantissa = (hi << 32) | lo;
                tag = tagOf(out);
                return true;
            }
            default: return false;
        }
    }
    Address address = 0;
    if (!coprocessorOperandAddress(opcode, bytes, address)) return false;
    if (faulted()) return false;
    ea = address;
    switch (format) {
        case kFmtByte: { const uint32_t v = readMemory(address, Size::Byte); if (faulted()) return false; return integer(int8_t(v)); }
        case kFmtWord: { const uint32_t v = readMemory(address, Size::Word); if (faulted()) return false; return integer(int16_t(v)); }
        case kFmtLong: { const uint32_t v = readMemory(address, Size::Long); if (faulted()) return false; return integer(int32_t(v)); }
        case kFmtSingle: { const uint32_t v = readMemory(address, Size::Long); if (faulted()) return false; out = fromSingle(v, tag); return true; }
        case kFmtDouble: {
            const uint64_t hi = readMemory(address, Size::Long);
            const uint64_t lo = readMemory(address + 4, Size::Long);
            if (faulted()) return false;
            out = fromDouble((hi << 32) | lo, tag);
            return true;
        }
        case kFmtExtended:
        case kFmtPacked: {
            const uint32_t first = readMemory(address, Size::Long);
            const uint64_t hi = readMemory(address + 4, Size::Long);
            const uint64_t lo = readMemory(address + 8, Size::Long);
            if (faulted()) return false;
            if (format == kFmtPacked) {
                packed = true;
                packedHigh = first;
                out.signExponent = 0;
                out.mantissa = (hi << 32) | lo;
                return true;
            }
            out.signExponent = uint16_t(first >> 16);
            out.reserved = uint16_t(first);
            out.mantissa = (hi << 32) | lo;
            tag = tagOf(out);
            return true;
        }
        default: return false;
    }
}

// --- general ---

unsigned M68000::fpuGeneral040(uint16_t opcode) {
    Mc68881& fpu = *fpu_;
    Mc68881::State040& st = fpu.state040();
    const uint16_t command = fetchWord();
    if (faulted()) return 0;
    const unsigned opclass = command >> 13;

    // FMOVEM of registers ends the null state (UM 9.8)
    if (opclass >= 4u) {
        const unsigned cycles = executeCoprocessorGeneral(opcode, command);
        if (!faulted()) fpu.markExecuted();
        // UM 10.7.3: 2 + 2 or 3 per register
        unsigned n = 0;
        if (opclass <= 5u) {
            for (unsigned b = 10; b < 13; ++b) n += (command >> b) & 1u;
            fpuHalfClocks040_ = 2u * (2u + 2u * n);
        } else {
            const bool dynamicList = ((command >> 11) & 1u) != 0u;
            const unsigned list = dynamicList ? (s_.d[(command >> 4) & 7u] & 0xFFu)
                                              : (command & 0xFFu);
            for (unsigned b = 0; b < 8; ++b) n += (list >> b) & 1u;
            fpuHalfClocks040_ = 2u * (2u + 3u * n);
        }
        return cycles;
    }
    if (opclass == 3u) return fpuMoveOut040(opcode, command);
    if (opclass == 1u) return raiseException(vec::kLineF, true);

    const bool fromMemory = opclass == 2u;
    const unsigned specifier = (command >> 10) & 7u;
    const unsigned destination = (command >> 7) & 7u;
    const unsigned opmode = command & 0x7Fu;
    auto& fp = fpu.dataRegisters();

    unsigned forced = 0;
    const Op op = implemented(opmode, forced);
    const bool movecr = fromMemory && specifier == 7u;
    if (!movecr && op == Op::None && !softwareSupported(opmode))
        return raiseException(vec::kLineF, true);

    // the source, converted exactly (9.6.1)
    Extended source{};
    unsigned stag = kTagZero;
    Address ea = 0;
    bool packed = false;
    uint32_t packedHigh = 0;
    if (movecr) {
        // FMOVECR has no operand
    } else if (fromMemory) {
        if (!fpuSource040(opcode, specifier, source, stag, ea, packed, packedHigh)) {
            if (faulted()) return 0;
            return raiseException(vec::kLineF, true);
        }
    } else {
        source = fp[specifier];
        stag = tagOf(source);
    }
    const Extended dest = fp[destination];
    const unsigned dtag = tagOf(dest);

    fpu.markExecuted();
    fpu.setInstructionAddress(s_.instructionStart);

    auto recordConversion = [&](Mc68881::State040::Frame frame) {
        recordE1(st, frame, cmdreg1bOf(command), source, packed ? 0u : stag,
                 impliedE15(source), dest, dtag, impliedE15(dest),
                 s_.instructionStart);
        if (packed) {
            // packed: bits 63-0 in ETM, 95-64 in FPTM (UM 9.8)
            st.fptemp = Extended{};
            st.fptemp.mantissa = packedHigh;
        }
    };

    // unimplemented: format $2, vector 11 (9.6.1)
    if (movecr || op == Op::None) {
        recordConversion(Mc68881::State040::Frame::Unimplemented);
        return raiseFloatingPointUnimplemented040(ea);
    }

    // unsupported operand: vector 55, format $0 (9.6.2)
    // the next instruction restarts; fpsp completes in software
    if (packed || stag == kTagDenormX || stag == kTagDenormSD ||
        (dyadic(op) && dtag == kTagDenormX)) {
        recordConversion(Mc68881::State040::Frame::Busy);
        st.nmnexc = kNmnexcUnsupported;
        st.pendingVector = kVectorUnsupported;
        fpuHalfClocks040_ = 0;
        return kFpuCycles;
    }
    return fpuArithmetic040(command, source, stag, impliedE15(source), dest,
                            dtag, impliedE15(dest), s_.instructionStart);
}

unsigned M68000::fpuArithmetic040(uint16_t command, const Extended& source,
                                  unsigned stag, bool sourceE15,
                                  const Extended& dest, unsigned dtag,
                                  bool destE15, uint32_t instruction) {
    Mc68881& fpu = *fpu_;
    Mc68881::State040& st = fpu.state040();
    auto& fp = fpu.dataRegisters();
    const bool fromMemory = (command >> 13) == 2u;
    const unsigned specifier = (command >> 10) & 7u;
    const unsigned destination = (command >> 7) & 7u;
    unsigned forced = 0;
    const Op op = implemented(command & 0x7Fu, forced);
    const Exact sourceExact = unpackInternal(source, sourceE15);
    const Exact destExact = unpackInternal(dest, destE15);

    // the EXC byte is this instruction's alone
    uint32_t exc = 0;
    const unsigned rmode = (fpu.controlRegister() >> 4) & 3u;
    const unsigned precisionField = (fpu.controlRegister() >> 6) & 3u;
    const unsigned precisionCode = forced != 0u ? forced : precisionField;
    const Precision& precision = precisionCode == 1u ? kSinglePrecision
                               : precisionCode == 2u ? kDoublePrecision
                                                     : kExtendedPrecision;

    const Outcome outcome = computeBasic(op, source, stag, sourceExact, dest,
                                         dtag, destExact, precision, rmode);
    exc |= outcome.exc;
    const Extended result = outcome.result;
    const Rounded& rounded = outcome.rounded;
    const bool rounds = outcome.rounds;

    // a disabled SNAN is quieted (9.7.2.1)
    const uint32_t enable = fpu.controlRegister() & kExcMask;
    uint32_t fpsr = (fpu.statusRegister() & ~kExcMask) | exc;
    fpsr |= accrued(exc);
    fpu.setStatusRegister(fpsr);
    const uint8_t vector = vectorFor(exc, enable);
    fpuHalfClocks040_ = fpuHalfClocks(op, fromMemory, specifier, precisionCode,
                                      stag, dtag, negative(source));

    // whether the destination is written (UM 9.7)
    const bool store = op != Op::Cmp && op != Op::Tst &&
        !(exc & (kOvfl | kUnfl)) &&
        !((exc & kSnan) && (enable & kSnan)) &&
        !((exc & kOperr) && (enable & kOperr)) &&
        !((exc & kDz) && (enable & kDz));
    if (store) fp[destination] = result;
    if (!(exc & (kOvfl | kUnfl))) fpu.setConditionCodes(result);

    if (vector != 0u) {
        // posted for the next instruction (9.7.4.2): E3 or E1
        recordE1(st, Mc68881::State040::Frame::Busy, cmdreg1bOf(command),
                 source, stag, sourceE15, dest, dtag, destE15, instruction);
        const bool e3 = writeBackStage(op) && rounds &&
                        (vector == kVectorOvfl || vector == kVectorUnfl ||
                         vector == kVectorInex);
        if (e3) {
            st.e1 = false;
            st.e3 = true;
            st.cmdreg3b = cmdreg3bOf(st.cmdreg1b);
            fillWriteBack(st, rounded, vector == kVectorOvfl,
                          vector == kVectorUnfl);
        } else if (rounds && (vector == kVectorOvfl || vector == kVectorUnfl ||
                              vector == kVectorInex)) {
            // FPTEMP: rounded for OVFL, unrounded otherwise
            Extended im{};
            im.signExponent = uint16_t((rounded.sign ? kSignBit : 0u) |
                                       (unsigned((vector == kVectorOvfl
                                                      ? rounded.roundedExponent
                                                      : rounded.exponent) + kBias) &
                                        kExponentMask));
            im.mantissa = vector == kVectorOvfl ? rounded.roundedMantissa
                                                : rounded.unrounded;
            st.fptemp = im;
            st.stag = kTagNormal;
        }
        st.pendingVector = vector;
    }
    return kFpuCycles;
}

// --- fmove to <ea> ---

unsigned M68000::fpuMoveOut040(uint16_t opcode, uint16_t command) {
    Mc68881& fpu = *fpu_;
    Mc68881::State040& st = fpu.state040();
    const unsigned format = (command >> 10) & 7u;
    const unsigned sourceReg = (command >> 7) & 7u;
    const Extended source = fpu.dataRegisters()[sourceReg];
    const unsigned stag = tagOf(source);
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    if (format == 7u) return raiseException(vec::kLineF, true);
    // a data register takes only formats that fit
    if (mode == 0u && format != kFmtByte && format != kFmtWord &&
        format != kFmtLong && format != kFmtSingle)
        return raiseException(vec::kLineF, true);
    if (mode == 1u) return raiseException(vec::kLineF, true);

    fpu.markExecuted();
    fpu.setInstructionAddress(s_.instructionStart);

    Address ea = 0;
    if (mode != 0u) {
        if (!coprocessorOperandAddress(opcode, kFormatBytes[format], ea)) {
            if (faulted()) return 0;
            return raiseException(vec::kLineF, true);
        }
        if (faulted()) return 0;
    }

    // post-instruction exception, format $3 (UM 9.7)
    auto post = [&](uint8_t vector, bool etemp, const Rounded* r) {
        st.frame = Mc68881::State040::Frame::Busy;
        st.cmdreg1b = cmdreg1bOf(command);
        st.cmdreg3b = 0;
        st.e1 = true;
        st.e3 = false;
        st.t = true;
        st.fpiarcu = s_.instructionStart;
        st.stag = etemp ? stag : kTagNormal;
        st.dtag = 0;
        st.etemp = etemp ? source : Extended{};
        st.fptemp = Extended{};
        if (r != nullptr) {
            Extended im{};
            const bool ovfl = vector == kVectorOvfl;
            im.signExponent = uint16_t((r->sign ? kSignBit : 0u) |
                (unsigned((ovfl ? r->roundedExponent : r->exponent) + kBias) &
                 kExponentMask));
            im.mantissa = ovfl ? r->roundedMantissa : r->unrounded;
            st.fptemp = im;
        }
        st.pendingVector = 0;
        return raiseFloatingPointPost040(vector, ea);
    };

    // unsupported data type: posted at once (9.6.2)
    if (format == kFmtPacked || stag == kTagDenormX) {
        fpu.setStatusRegister(fpu.statusRegister() & ~kExcMask);
        return post(kVectorUnsupported, true, nullptr);
    }

    const unsigned rmode = (fpu.controlRegister() >> 4) & 3u;
    const uint32_t enable = fpu.controlRegister() & kExcMask;
    uint32_t exc = 0;
    uint32_t image = 0;       // byte, word, long, single
    uint64_t image64 = 0;     // double
    Extended imageX{};        // extended
    Rounded rounded{};
    bool rounds = false;
    bool nonmaskable = false;

    if (format == kFmtByte || format == kFmtWord || format == kFmtLong) {
        const int bits = format == kFmtByte ? 8 : format == kFmtWord ? 16 : 32;
        const int64_t lo = -(int64_t(1) << (bits - 1));
        const int64_t hi = (int64_t(1) << (bits - 1)) - 1;
        if (stag == kTagNan || stag == kTagInfinity) {
            // integer overflow, NAN, infinity: operand error (9.7.3.2)
            exc |= isSignallingNan(source) ? kSnan : kOperr;
            nonmaskable = true;
        } else if (stag == kTagZero) {
            image = 0;
        } else {
            int64_t v = 0;
            bool inexact = false;
            if (!roundToInteger(unpack(source), rmode, v, inexact) ||
                v < lo || v > hi) {
                exc |= kOperr;
                nonmaskable = true;
            } else if (v == lo) {
                // the largest negative integer also traps (9.7.3.2)
                exc |= kOperr;
                nonmaskable = true;
            }
            if (inexact) exc |= kInex2;
            image = uint32_t(v);
        }
    } else if (stag == kTagNan) {
        if (isSignallingNan(source)) exc |= kSnan;
        const Extended q = quieted(source);
        const bool sign = negative(q);
        if (format == kFmtSingle)
            image = (sign ? 0x80000000u : 0u) | 0x7F800000u |
                    uint32_t((q.mantissa >> 40) & 0x7FFFFFu);
        else if (format == kFmtDouble)
            image64 = (sign ? (1ull << 63) : 0u) | (0x7FFull << 52) |
                      ((q.mantissa >> 11) & 0xFFFFFFFFFFFFFull);
        else
            imageX = q;
    } else if (stag == kTagInfinity || stag == kTagZero) {
        const bool sign = negative(source);
        const bool inf = stag == kTagInfinity;
        if (format == kFmtSingle)
            image = (sign ? 0x80000000u : 0u) | (inf ? 0x7F800000u : 0u);
        else if (format == kFmtDouble)
            image64 = (sign ? (1ull << 63) : 0u) | (inf ? (0x7FFull << 52) : 0u);
        else
            imageX = source;
    } else {
        // the destination format sets the precision (9.7.7)
        const Precision& p = format == kFmtSingle ? kSinglePrecision
                           : format == kFmtDouble ? kDoublePrecision
                                                  : kExtendedPrecision;
        rounded = roundExact(unpack(source), p, rmode);
        rounds = true;
        if (rounded.inexact) exc |= kInex2;
        if (rounded.underflow) exc |= kUnfl;
        if (rounded.overflow) exc |= kOvfl;
        const bool sign = rounded.sign;
        if (!rounded.overflow && !rounded.underflow) {
            const int e = rounded.roundedExponent;
            if (format == kFmtSingle)
                image = (sign ? 0x80000000u : 0u) | (uint32_t(e + 127) << 23) |
                        uint32_t((rounded.roundedMantissa >> 40) & 0x7FFFFFu);
            else if (format == kFmtDouble)
                image64 = (sign ? (1ull << 63) : 0u) |
                          (uint64_t(e + 1023) << 52) |
                          ((rounded.roundedMantissa >> 11) & 0xFFFFFFFFFFFFFull);
            else
                imageX = rounded.value;
        }
    }

    uint32_t fpsr = (fpu.statusRegister() & ~kExcMask) | exc;
    fpsr |= accrued(exc);
    fpu.setStatusRegister(fpsr);
    // UM 10.7.3, FMOVE opclass 3
    if (format == kFmtSingle || format == kFmtDouble) fpuHalfClocks040_ = 6;
    else if (format == kFmtExtended) fpuHalfClocks040_ = 8;
    else fpuHalfClocks040_ = negative(source) ? 18u : 16u;

    // OVFL or UNFL to memory: nothing stored
    const bool overflowOrUnderflow = (exc & (kOvfl | kUnfl)) != 0u;
    const uint8_t vector = nonmaskable
        ? ((exc & kSnan) ? kVectorSnan : kVectorOperr)
        : vectorFor(exc, enable);
    const bool write = !nonmaskable && !overflowOrUnderflow &&
        !((exc & kSnan) && (enable & kSnan));
    if (write) {
        if (mode == 0u) {
            uint32_t& d = s_.d[reg];
            if (format == kFmtByte) d = (d & 0xFFFFFF00u) | (image & 0xFFu);
            else if (format == kFmtWord) d = (d & 0xFFFF0000u) | (image & 0xFFFFu);
            else d = image;
        } else {
            switch (format) {
                case kFmtByte: writeMemory(ea, Size::Byte, image & 0xFFu); break;
                case kFmtWord: writeMemory(ea, Size::Word, image & 0xFFFFu); break;
                case kFmtLong:
                case kFmtSingle: writeMemory(ea, Size::Long, image); break;
                case kFmtDouble:
                    writeMemory(ea, Size::Long, uint32_t(image64 >> 32));
                    writeMemory(ea + 4, Size::Long, uint32_t(image64));
                    break;
                default:
                    writeMemory(ea, Size::Long,
                                uint32_t(imageX.signExponent) << 16);
                    writeMemory(ea + 4, Size::Long, uint32_t(imageX.mantissa >> 32));
                    writeMemory(ea + 8, Size::Long, uint32_t(imageX.mantissa));
                    break;
            }
            if (faulted()) return 0;
        }
    }
    if (vector != 0u) {
        const bool intermediate = rounds &&
            (vector == kVectorOvfl || vector == kVectorUnfl ||
             vector == kVectorInex);
        return post(vector, !intermediate, intermediate ? &rounded : nullptr);
    }
    return kFpuCycles;
}

// --- the frames ---

unsigned M68000::raiseFloatingPointUnimplemented040(Address ea) {
    // format $2, next pc, vector 11 (9.6.1)
    ++exceptions_[vec::kLineF];
    if (exceptionObserver_) exceptionObserver_(vec::kLineF, s_.pc, ea);
    exceptionTaken_ = true;
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    pushLong(ea);
    pushWord(static_cast<uint16_t>(0x2000u | (vec::kLineF * 4u)));
    pushLong(s_.pc);
    pushWord(savedSr);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    const uint32_t handler = readMemory(vectorAddress(vec::kLineF), Size::Long);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    jumpTo(handler);
    return kTrapCycles;
}

unsigned M68000::raiseFloatingPointPost040(uint8_t vector, Address ea) {
    // format $3: sr, next pc, ea (UM 8.4.4)
    ++exceptions_[vector];
    if (exceptionObserver_) exceptionObserver_(vector, s_.pc, ea);
    exceptionTaken_ = true;
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    pushLong(ea);
    pushWord(static_cast<uint16_t>(0x3000u | (unsigned(vector) * 4u)));
    pushLong(s_.pc);
    pushWord(savedSr);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    const uint32_t handler = readMemory(vectorAddress(vector), Size::Long);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    jumpTo(handler);
    return kTrapCycles;
}

unsigned M68000::fsave040(uint16_t opcode) {
    // null, idle $41/$00, unimplemented $41/$30, busy $41/$60
    Mc68881& fpu = *fpu_;
    Mc68881::State040& st = fpu.state040();
    const bool null = fpu.phase() == Mc68881::Phase::Reset;
    unsigned size = 0;
    if (!null) {
        if (st.frame == Mc68881::State040::Frame::Unimplemented) size = 0x30;
        else if (st.frame == Mc68881::State040::Frame::Busy) size = 0x60;
    }
    fpuFrame040_ = size == 0x60u ? 2u : size == 0x30u ? 1u : 0u;
    Address a = 0;
    if (!coprocessorFrameAddress(opcode, 4u + size, true, a))
        return raiseException(vec::kLineF, true);
    if (faulted()) return 0;

    auto ext = [](const Extended& e, uint32_t out[3]) {
        out[0] = uint32_t(e.signExponent) << 16;
        out[1] = uint32_t(e.mantissa >> 32);
        out[2] = uint32_t(e.mantissa);
    };
    // tag words, figure 9-10; bit 28 holds E15 (fpsp.h)
    const uint32_t tagWord = (uint32_t(st.stag & 7u) << 29) |
        (st.ete15 ? (1u << 28) : 0u) |
        (st.wbtm66 ? (1u << 26) : 0u) | (st.wbtm1 ? (1u << 25) : 0u) |
        (st.wbtm0 ? (1u << 24) : 0u) | (st.sbit ? (1u << 23) : 0u);
    const uint32_t dtagWord = (uint32_t(st.dtag & 7u) << 29) |
        (st.fpte15 ? (1u << 28) : 0u) | (st.wbte15 ? (1u << 20) : 0u);
    const uint32_t nmnexcWord = uint32_t(st.nmnexc & 3u) << 24;
    const uint32_t flagWord = (st.e1 ? (1u << 26) : 0u) |
        (st.e3 ? (1u << 25) : 0u) | (st.t ? (1u << 20) : 0u);
    uint32_t fpt[3], et[3];
    ext(st.fptemp, fpt);
    ext(st.etemp, et);

    std::array<uint32_t, 25> w{};
    unsigned n = 1;
    if (null) {
        w[0] = 0;  // undefined
    } else if (size == 0u) {
        w[0] = 0x41000000u;
    } else if (size == 0x30u) {
        n = 13;
        w[0] = 0x41300000u;
        w[1] = uint32_t(st.cmdreg3b & 0x7FFu) << 16;              // $04
        w[2] = nmnexcWord;                                        // $08
        w[3] = tagWord;                                           // $0C
        w[4] = uint32_t(st.cmdreg1b) << 16;                       // $10
        w[5] = dtagWord;                                          // $14
        w[6] = flagWord;                                          // $18
        w[7] = fpt[0]; w[8] = fpt[1]; w[9] = fpt[2];              // $1C
        w[10] = et[0]; w[11] = et[1]; w[12] = et[2];              // $28
    } else {
        n = 25;
        w[0] = 0x41600000u;
        w[2] = uint32_t(st.cuSavepc & 0x7Fu) << 25;               // $08
        w[6] = (st.wbts ? 0x80000000u : 0u) |
               (uint32_t(st.wbte & kExponentMask) << 16);        // $18
        w[7] = uint32_t(st.wbtm >> 32);                           // $1C
        w[8] = uint32_t(st.wbtm);                                 // $20
        w[10] = st.fpiarcu;                                       // $28
        w[13] = uint32_t(st.cmdreg3b & 0x7FFu) << 16;             // $34
        w[14] = nmnexcWord;                                       // $38
        w[15] = tagWord;                                          // $3C
        w[16] = uint32_t(st.cmdreg1b) << 16;                      // $40
        w[17] = dtagWord;                                         // $44
        w[18] = flagWord;                                         // $48
        w[19] = fpt[0]; w[20] = fpt[1]; w[21] = fpt[2];           // $4C
        w[22] = et[0]; w[23] = et[1]; w[24] = et[2];              // $58
    }
    for (unsigned i = 0; i < n; ++i) {
        writeMemory(a + 4u * i, Size::Long, w[i]);
        if (faulted()) return 0;
    }
    // the unit is idle afterwards
    st = {};
    return kFpuCycles;
}

unsigned M68000::frestore040(uint16_t opcode) {
    Mc68881& fpu = *fpu_;
    Address a = 0;
    if (!coprocessorFrameAddress(opcode, 0, false, a))
        return raiseException(vec::kLineF, true);
    if (faulted()) return 0;
    const uint32_t header = readMemory(a, Size::Long);
    if (faulted()) return 0;
    const unsigned version = header >> 24;
    const unsigned size = (header >> 16) & 0xFFu;
    fpuFrame040_ = size == 0x60u ? 2u : size == 0x30u ? 1u : 0u;
    const bool postIncrement = ((opcode >> 3) & 7u) == 3u;
    const unsigned reg = opcode & 7u;

    if (version == 0u) {
        // a null restore resets the unit (UM 9.8)
        fpu.reset();
        if (postIncrement) s_.a[reg] = a + 4u;
        return kFpuCycles;
    }
    // FRESTORE checks the version (UM 8.2.7)
    if (version != 0x41u || (size != 0u && size != 0x30u && size != 0x60u))
        return raiseException(vec::kFormatError, true);

    std::array<uint32_t, 25> w{};
    const unsigned n = 1u + size / 4u;
    for (unsigned i = 1; i < n; ++i) {
        w[i] = readMemory(a + 4u * i, Size::Long);
        if (faulted()) return 0;
    }
    Mc68881::State040 st{};
    auto ext = [](uint32_t a0, uint32_t a1, uint32_t a2) {
        Extended e;
        e.signExponent = uint16_t(a0 >> 16);
        e.mantissa = (uint64_t(a1) << 32) | a2;
        return e;
    };
    auto readCommon = [&](uint32_t tagW, uint32_t cmd1, uint32_t dtagW,
                          uint32_t flagW) {
        st.stag = (tagW >> 29) & 7u;
        st.ete15 = ((tagW >> 28) & 1u) != 0u;
        st.fpte15 = ((dtagW >> 28) & 1u) != 0u;
        st.wbtm66 = ((tagW >> 26) & 1u) != 0u;
        st.wbtm1 = ((tagW >> 25) & 1u) != 0u;
        st.wbtm0 = ((tagW >> 24) & 1u) != 0u;
        st.sbit = ((tagW >> 23) & 1u) != 0u;
        st.cmdreg1b = uint16_t(cmd1 >> 16);
        st.dtag = (dtagW >> 29) & 7u;
        st.wbte15 = ((dtagW >> 20) & 1u) != 0u;
        st.e1 = ((flagW >> 26) & 1u) != 0u;
        st.e3 = ((flagW >> 25) & 1u) != 0u;
        st.t = ((flagW >> 20) & 1u) != 0u;
    };
    if (size == 0x30u) {
        st.frame = Mc68881::State040::Frame::Unimplemented;
        st.cmdreg3b = uint16_t((w[1] >> 16) & 0x7FFu);
        st.nmnexc = uint8_t((w[2] >> 24) & 3u);
        readCommon(w[3], w[4], w[5], w[6]);
        st.fptemp = ext(w[7], w[8], w[9]);
        st.etemp = ext(w[10], w[11], w[12]);
    } else if (size == 0x60u) {
        st.frame = Mc68881::State040::Frame::Busy;
        st.cuSavepc = uint8_t((w[2] >> 25) & 0x7Fu);
        st.wbts = (w[6] >> 31) != 0u;
        st.wbte = uint16_t((w[6] >> 16) & kExponentMask);
        st.wbtm = (uint64_t(w[7]) << 32) | w[8];
        st.fpiarcu = w[10];
        st.cmdreg3b = uint16_t((w[13] >> 16) & 0x7FFu);
        st.nmnexc = uint8_t((w[14] >> 24) & 3u);
        readCommon(w[15], w[16], w[17], w[18]);
        st.fptemp = ext(w[19], w[20], w[21]);
        st.etemp = ext(w[22], w[23], w[24]);
        // a busy frame with E1 or E3 carries a live exception
        if (st.e1 && (st.nmnexc & kNmnexcUnsupported))
            st.pendingVector = kVectorUnsupported;
        else if (st.e1 || st.e3)
            st.pendingVector = vectorFor(fpu.statusRegister() & kExcMask,
                                         fpu.controlRegister() & kExcMask);
    }
    fpu.state040() = st;
    fpu.markExecuted();
    if (postIncrement) s_.a[reg] = a + 4u + size;

    // a busy frame mid-instruction: the pipeline carries on
    if (st.frame == Mc68881::State040::Frame::Busy && !st.e1 && !st.e3 &&
        st.cuSavepc != 0u) {
        const unsigned opclass = st.cmdreg1b >> 13;
        uint16_t command = st.cmdreg1b;
        if ((command & 0x7Fu) == 0x05u) command = uint16_t((command & ~0x7Fu) | 0x04u);
        unsigned forced = 0;
        if ((opclass == 0u || opclass == 2u) &&
            implemented(command & 0x7Fu, forced) != Op::None) {
            fpu.state040() = {};
            fpuArithmetic040(command, st.etemp, st.stag, st.ete15, st.fptemp,
                             st.dtag, st.fpte15, st.fpiarcu);
        }
    }
    return kFpuCycles;
}

}  // namespace happymac
