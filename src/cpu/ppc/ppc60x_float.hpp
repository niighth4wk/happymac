// ppc60x_float.hpp - the 603's and 604's floating-point instructions and fpscr
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD, "603UM"), 2.3.4.2,
// 4.5.7 and table 6-5; PowerPC Microprocessor Family: The Programming Environments (32-bit)
// ("PEM"), 2.1.4, 3.3 and ch. 8

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

#include <bit>
#include <cmath>

#include "ppc_float.hpp"

namespace happymac {

using namespace ppc;

namespace {
// the 601 lacks vxsoft, vxsqrt and ni; only bit 20 is reserved here (PEM table 2-4)
constexpr uint32_t kVxSoft = fpscrBit(21), kVxSqrt = fpscrBit(22), kNi = fpscrBit(29);
constexpr uint32_t kReserved = fpscrBit(20);
constexpr uint32_t kInvalid60x = kInvalidBits | kVxSoft | kVxSqrt;
constexpr uint32_t kExceptions60x = kExceptionBits | kVxSoft | kVxSqrt;
constexpr uint64_t kOne = 0x3FF0000000000000ull;
}  // namespace

// fx when an exception bit goes 0 to 1; fex and vx are sums (PEM table 2-4)
template <class Model>
void Ppc60x<Model>::setFpscr(uint32_t v, uint32_t before) {
    v &= ~kReserved;
    if (v & ~before & kExceptions60x) v |= kFx;
    v &= ~(kFex | kVx);
    if (v & kInvalid60x) v |= kVx;
    // ox, ux, zx, xx sit three bits above their enables, vx five
    if (((v & kVx) && (v & kVe)) || ((v & kOx) && (v & kOe)) || ((v & kUx) && (v & kUe)) ||
        ((v & kZx) && (v & kZe)) || ((v & kXx) && (v & kXe)))
        v |= kFex;
    fpscr_ = v;
    // any of fe0, fe1: the precise mode (603UM 4.5.7); the 604 may be imprecise with fe1 alone
    if ((v & kFex) && (msr_ & (msr60x::kFE0 | msr60x::kFE1))) floatEnabled_ = kFloatEnabled;
}

template <class Model>
void Ppc60x<Model>::checkFloatEnabledByMsr() {
    if ((fpscr_ & kFex) && (msr_ & (msr60x::kFE0 | msr60x::kFE1))) floatEnabled_ = kFloatEnabled | kNextAddress;
}

template <class Model>
void Ppc60x<Model>::finishFloat(uint32_t w, const FloatOutcome& o) {
    const uint32_t before = fpscr_;
    uint64_t bits = o.bits;
    uint32_t v = o.fpscr;
    // the non-ieee mode: a denormalized result becomes a zero of its sign (603UM 2.3.4.2)
    if ((before & kNi) && o.write && !isZero(bits)) {
        const uint32_t exponent = uint32_t(bits >> kFractionBits) & 0x7FFu;
        const uint32_t least = opcode(w) == 59 || (opcode(w) == 63 && xo10(w) == 12) ? 897u : 1u;
        // rounded up to the smallest normal number, it was denormalized before (fr is set)
        const bool roundedUp = exponent == least && (bits & kFraction) == 0 && (v & kFr);
        // an enabled underflow delivers its adjusted exponent instead
        if ((exponent < least || roundedUp) && !((before & kUe) && (v & kUx))) {
            bits &= kSign;
            // an inexact underflow, truncated, as recorded on a 604
            v = (v & ~(kFprf | kFr)) | (fprfCode(Class::Zero, negative(bits)) << kFprfShift) | kUx | kXx | kFi;
        }
    }
    if (o.write) f_[rD(w)] = bits;
    setFpscr(v, before);
    if (rc(w)) setCr1();
}

// fres and frsqrte: the architecture bounds the error (1/256, 1/32) and neither chip's table is
// published, so the estimate is the rounded result itself (PEM fresx, frsqrtex)
template <class Model>
void Ppc60x<Model>::floatEstimate(uint32_t w, bool reciprocal) {
    const uint64_t b = f_[rB(w)];
    if (reciprocal) {
        if (!singleHolds(b)) notBuilt("single-precision arithmetic on an operand a single cannot hold");
        FloatOutcome o = floatArithmetic(kFdiv, kOne, b, 0, fpscr_, true);
        // xx is not altered, fr and fi are undefined: left clear
        o.fpscr = (o.fpscr & ~(kFr | kFi | kXx)) | (fpscr_ & kXx);
        finishFloat(w, o);
        return;
    }
    const bool snan = isSnan(b), belowZero = !isNan(b) && !isZero(b) && negative(b);
    if (snan || belowZero) {
        const uint32_t which = snan ? kVxSnan : kVxSqrt;
        if (fpscr_ & kVe) finishFloat(w, suppressed(fpscr_, which));
        else finishFloat(w, delivered(fpscr_, snan ? b | kQuietBit : 0x7FF8000000000000ull, which, fprfCode(Class::Qnan, false), false, false));
        return;
    }
    if (isNan(b)) {
        finishFloat(w, delivered(fpscr_, b, 0, fprfCode(Class::Qnan, false), false, false));
        return;
    }
    if (isZero(b)) {
        if (fpscr_ & kZe) finishFloat(w, suppressed(fpscr_, kZx));
        else finishFloat(w, delivered(fpscr_, (b & kSign) | kExponentAll, kZx, fprfCode(Class::Infinity, negative(b)), false, false));
        return;
    }
    if (isInfinity(b)) {
        finishFloat(w, delivered(fpscr_, 0, 0, fprfCode(Class::Zero, false), false, false));
        return;
    }
    const uint64_t v = std::bit_cast<uint64_t>(1.0 / std::sqrt(std::bit_cast<double>(b)));
    finishFloat(w, delivered(fpscr_, v, 0, fprfCode(Class::Normal, false), false, false));
}

// opcode 63's fpscr instructions
template <class Model>
void Ppc60x<Model>::floatControl(uint32_t w) {
    const uint32_t before = fpscr_;
    switch (xo10(w)) {
    case 583:  // mffs: the high word is undefined, and left as fctiw's
        f_[rD(w)] = kConvertHigh | fpscr_;
        break;
    case 64: {  // mcrfs
        const unsigned shift = 28 - 4 * crfS(w);
        setCrField(crfD(w), fpscr_ >> shift);
        setFpscr(fpscr_ & ~((0xFu << shift) & (kExceptions60x | kFx)), before);
        return;
    }
    case 134: {  // mtfsfi: the bits as given, fx among them only in field 0
        const unsigned shift = 28 - 4 * crfD(w);
        const uint32_t v = (fpscr_ & ~(0xFu << shift)) | ((w >> 12) & 15u) << shift;
        setFpscr(v, v | kExceptions60x);
        break;
    }
    case 711: {  // mtfsf
        uint32_t fields = 0;
        for (unsigned i = 0; i < 8; ++i)
            if ((w >> (24 - i)) & 1u) fields |= 0xF0000000u >> (4 * i);
        const uint32_t v = (fpscr_ & ~fields) | (uint32_t(f_[rB(w)]) & fields);
        setFpscr(v, v | kExceptions60x);
        break;
    }
    default: {  // mtfsb0, mtfsb1; fex and vx are not theirs to change
        const uint32_t bit = fpscrBit(rD(w));
        if (bit == kFex || bit == kVx) break;
        setFpscr(xo10(w) == 38 ? fpscr_ | bit : fpscr_ & ~bit, before);
        break;
    }
    }
    if (rc(w)) setCr1();
}

template <class Model>
typename Ppc60x<Model>::Op Ppc60x<Model>::decodeFloat(uint32_t w) {
    Op op;
    op.word = w;
    op.unit = Unit::Float;
    op.latency = 3;
    op.flags = kAlone;
    const bool single = opcode(w) == 59;
    const uint8_t d = uint8_t(kFpr + rD(w)), a = uint8_t(kFpr + rA(w)), b = uint8_t(kFpr + rB(w)),
                  c = uint8_t(kFpr + ((w >> 6) & 31));
    op.to = {d, rc(w) ? kCr : kNone, kNone};

    // --- a-form ---
    switch ((w >> 1) & 31) {
    case kFdiv: case kFsub: case kFadd: case kFmul: case kFmsub: case kFmadd: case kFnmsub: case kFnmadd: {
        const unsigned xo = (w >> 1) & 31;
        op.from = {a, xo == kFmul ? kNone : b, xo == kFmul || xo >= kFmsub ? c : kNone, kNone};
        if (xo == kFdiv) {
            op.latency = op.throughput = single ? 18 : 33;
        } else if (!single && xo >= kFmul) {
            op.latency = 4;
            op.throughput = 2;
        }
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            const unsigned form = (x >> 1) & 31;
            const uint64_t p = cpu.f_[rA(x)], q = cpu.f_[rB(x)], r = cpu.f_[(x >> 6) & 31];
            const bool narrow = opcode(x) == 59;
            if (narrow && !singleOperands(form, p, q, r))
                cpu.notBuilt("single-precision arithmetic on an operand a single cannot hold");
            cpu.finishFloat(x, floatArithmetic(form, p, q, r, cpu.fpscr_, narrow));
        };
        return op;
    }
    case 24:  // fres
        if (!single) break;
        op.from[0] = b;
        op.latency = op.throughput = 18;
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            cpu.floatEstimate(x, true);
        };
        return op;
    case 26:  // frsqrte
        if (single) break;
        op.from[0] = b;
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            cpu.floatEstimate(x, false);
        };
        return op;
    case 23:  // fsel: frA not below zero takes frC; the fpscr is left alone
        if (single) break;
        op.from = {a, b, c, kNone};
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            const uint64_t p = cpu.f_[rA(x)];
            const bool takesC = !isNan(p) && (isZero(p) || !negative(p));
            cpu.f_[rD(x)] = cpu.f_[takesC ? (x >> 6) & 31 : rB(x)];
            if (rc(x)) cpu.setCr1();
        };
        return op;
    default: break;
    }
    if (single) return illegalOp();

    // --- x-form ---
    op.from[0] = b;
    switch (xo10(w)) {
    case 72: case 40: case 264: case 136:  // fmr, fneg, fabs, fnabs
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            const uint64_t v = cpu.f_[rB(x)];
            const unsigned xo = xo10(x);
            cpu.f_[rD(x)] = xo == 72 ? v : xo == 40 ? v ^ kSign : xo == 264 ? v & ~kSign : v | kSign;
            if (rc(x)) cpu.setCr1();
        };
        return op;
    case 12:  // frsp; an infinity clears fr and fi, as recorded on a 604
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            const uint64_t v = cpu.f_[rB(x)];
            FloatOutcome o = floatRoundToSingle(v, cpu.fpscr_);
            if (isInfinity(v)) o.fpscr &= ~(kFr | kFi);
            cpu.finishFloat(x, o);
        };
        return op;
    case 14: case 15:  // fctiw, fctiwz
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            const FloatOutcome o = floatConvertToInteger(cpu.f_[rB(x)], cpu.fpscr_, xo10(x) == 15);
            const uint32_t before = cpu.fpscr_;
            if (o.write) cpu.f_[rD(x)] = o.bits;
            cpu.setFpscr(o.fpscr, before);
            if (rc(x)) cpu.setCr1();
        };
        return op;
    case 0: case 32:  // fcmpu, fcmpo
        op.from = {a, b, kNone, kNone};
        op.to = {kCr, kNone, kNone};
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            const uint32_t before = cpu.fpscr_;
            uint32_t v = before;
            const uint32_t cc = floatCompare(cpu.f_[rA(x)], cpu.f_[rB(x)], xo10(x) == 32, v);
            cpu.setFpscr(v, before);
            cpu.setCrField(crfD(x), cc);
        };
        return op;
    case 583: case 64: case 134: case 711: case 70: case 38:
        op.flags = kSerial | kAlone;
        if (xo10(w) == 64) op.to = {kCr, kNone, kNone};
        op.run = [](Ppc60x& cpu, uint32_t x) {
            cpu.requireFloat();
            cpu.floatControl(x);
        };
        return op;
    default: return illegalOp();
    }
}

}  // namespace happymac
