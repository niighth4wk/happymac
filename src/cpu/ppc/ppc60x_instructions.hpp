// ppc60x_instructions.hpp - the 603's and 604's instruction decode, integer, branch and system instructions
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD, "603UM"), 2.3,
// tables 6-1 to 6-6 and appendix C; PowerPC Microprocessor Family: The Programming Environments
// (32-bit) ("PEM") ch. 8

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>

#include "happymac/cpu/ppc/ppc601.hpp"
#include "ppc60x_internal.hpp"
#include "ppc_float.hpp"

namespace happymac {

using namespace ppc;

namespace {
// TO bits of tw and twi (PEM tw)
constexpr unsigned kToLessSigned = 0x10, kToGreaterSigned = 0x08, kToEqual = 0x04, kToLessUnsigned = 0x02,
                   kToGreaterUnsigned = 0x01;
// BO bits (PEM table 4-20)
constexpr unsigned kBoIgnoreCondition = 0x10, kBoConditionTrue = 0x08, kBoKeepCtr = 0x04, kBoCtrZero = 0x02;
// ear: external access enable (PEM 2.3.12), and its dsisr bit
constexpr uint32_t kEarEnable = 1u << 31, kDsiExternalAccess = 1u << 20;

int32_t extend(uint32_t v, unsigned bytes) { return bytes == 1 ? int8_t(v) : bytes == 2 ? int16_t(v) : int32_t(v); }
uint32_t reversed(uint32_t v, unsigned bytes) { return bytes == 2 ? __builtin_bswap16(uint16_t(v)) : __builtin_bswap32(v); }

// a multiply's cycles: two, and one for each further byte the signed factor needs (603UM table 6-4)
unsigned multiplyCycles(uint32_t factor, bool isSigned) {
    const uint32_t m = isSigned && (factor >> 31) ? ~factor : factor;
    return 2u + (m >> 7 ? 1u : 0u) + (m >> 15 ? 1u : 0u) + (m >> 23 ? 1u : 0u) + (m >> 31 ? 1u : 0u);
}
}  // namespace

// --- results ---

template <class Model>
void Ppc60x<Model>::addForm(uint32_t w, uint32_t x, uint32_t y, uint32_t carryIn, bool setsCa) {
    const uint64_t sum = uint64_t(x) + y + carryIn;
    const uint32_t v = uint32_t(sum);
    r_[rD(w)] = v;
    if (setsCa) setCarry((sum >> 32) != 0);
    if (oe(w)) setOverflow((((x ^ v) & (y ^ v)) >> 31) != 0);
    if (rc(w)) setCr0(v);
}

// by zero and -2^31 / -1 are undefined (PEM divw); the result is what a one-bit-a-step divider leaves
template <class Model>
void Ppc60x<Model>::divide(uint32_t w, bool isSigned) {
    const uint32_t a = r_[rA(w)], b = r_[rB(w)];
    const bool minByMinusOne = isSigned && a == 0x80000000u && b == 0xFFFFFFFFu;
    uint32_t v = 0;
    if (b == 0) v = isSigned && (a >> 31) ? 1u : 0xFFFFFFFFu;
    else if (minByMinusOne) v = 0x80000000u;
    else v = isSigned ? uint32_t(int32_t(a) / int32_t(b)) : a / b;
    r_[rD(w)] = v;
    if (oe(w)) setOverflow(b == 0 || minByMinusOne);
    if (rc(w)) setCr0(v);
}

template <class Model>
void Ppc60x<Model>::trapIf(uint32_t w, uint32_t a, uint32_t b) {
    const unsigned to = rD(w);
    const int32_t sa = int32_t(a), sb = int32_t(b);
    if (((to & kToLessSigned) && sa < sb) || ((to & kToGreaterSigned) && sa > sb) || ((to & kToEqual) && a == b) ||
        ((to & kToLessUnsigned) && a < b) || ((to & kToGreaterUnsigned) && a > b))
        leave(Ppc60xVector::Program, pc_, kTrap);
}

template <class Model>
bool Ppc60x<Model>::conditionPasses(unsigned bo, unsigned bi) {
    bool ctrOk = true;
    if (!(bo & kBoKeepCtr)) {
        --ctr_;
        ctrOk = (ctr_ != 0) != ((bo & kBoCtrZero) != 0);
    }
    const bool bit = ((cr_ >> (31 - bi)) & 1u) != 0;
    return ctrOk && ((bo & kBoIgnoreCondition) || bit == ((bo & kBoConditionTrue) != 0));
}

template <class Model>
void Ppc60x<Model>::branchTo(uint32_t w, uint32_t target, bool taken) {
    if (lk(w)) lr_ = pc_ + 4;
    if (taken) nextPc_ = target;
}

// --- decode ---

template <class Model>
typename Ppc60x<Model>::Op Ppc60x<Model>::illegalOp() {
    Op op;
    op.run = [](Ppc60x& c, uint32_t) { c.illegal(); };
    return op;
}

// loads and stores, d-form and x-form (603UM tables 2-19 to 2-26, 6-6)
template <class Model>
template <unsigned Bytes, bool Signed, bool Update, bool Indexed>
typename Ppc60x<Model>::Op Ppc60x<Model>::loadOp(uint32_t w) {
    Op op;
    op.unit = Unit::Load;
    op.latency = 2;
    // an update form with rA = 0 is valid, and names r0 (603UM 2.3.4.3.9)
    if (Update || rA(w)) op.from[0] = uint8_t(rA(w));
    if (Indexed) op.from[1] = uint8_t(rB(w));
    op.to[0] = uint8_t(rD(w));
    if (Update) op.to[1] = uint8_t(rA(w));
    op.run = [](Ppc60x& c, uint32_t word) {
        const uint32_t ea = c.address<Update, Indexed>(word);
        uint32_t v = 0;
        if (!c.loadWord(ea, Bytes, v)) return;
        c.r_[rD(word)] = Signed ? uint32_t(extend(v, Bytes)) : v;
        if (Update) c.r_[rA(word)] = ea;
    };
    return op;
}

template <class Model>
template <unsigned Bytes, bool Update, bool Indexed>
typename Ppc60x<Model>::Op Ppc60x<Model>::storeOp(uint32_t w) {
    Op op;
    op.unit = Unit::Load;
    op.latency = op.throughput = 2;  // 603UM C.3
    op.flags = kAlone;
    if (Update || rA(w)) op.from[0] = uint8_t(rA(w));
    if (Indexed) op.from[1] = uint8_t(rB(w));
    op.from[2] = uint8_t(rD(w));
    if (Update) op.to[0] = uint8_t(rA(w));
    op.run = [](Ppc60x& c, uint32_t word) {
        const uint32_t ea = c.address<Update, Indexed>(word);
        if (!c.storeWord(ea, Bytes, Bytes == 4 ? c.r_[rD(word)] : c.r_[rD(word)] & ((1u << (8 * (Bytes & 3))) - 1)))
            return;
        if (Update) c.r_[rA(word)] = ea;
    };
    return op;
}

// kind: 0 lfs, 1 lfd, 2 stfs, 3 stfd
template <class Model>
template <unsigned Kind, bool Update, bool Indexed>
typename Ppc60x<Model>::Op Ppc60x<Model>::floatMemoryOp(uint32_t w) {
    constexpr bool kStores = Kind >= 2;
    Op op;
    op.unit = Unit::Load;
    op.latency = 2;
    op.throughput = kStores ? 2 : 1;
    op.flags = kStores ? kAlone : 0;
    if (Update || rA(w)) op.from[0] = uint8_t(rA(w));
    if (Indexed) op.from[1] = uint8_t(rB(w));
    (kStores ? op.from[2] : op.to[0]) = uint8_t(kFpr + rD(w));
    if (Update) op.to[1] = uint8_t(rA(w));
    op.run = [](Ppc60x& c, uint32_t word) {
        c.requireFloat();
        const uint32_t ea = c.address<Update, Indexed>(word);
        uint64_t& f = c.f_[rD(word)];
        if (Kind == 0) {
            c.checkFloatAccess(ea, 4);
            f = singleToDouble(c.load(ea, 4));
        } else if (Kind == 1) {
            f = c.loadDouble(ea);
        } else if (Kind == 2) {
            c.checkFloatAccess(ea, 4);
            uint32_t v = 0;
            if (!doubleToSingle(f, v)) c.notBuilt("stfs of a value too small for a single");
            c.store(ea, 4, v);
        } else {
            c.storeDouble(ea, f);
        }
        if (Update) c.r_[rA(word)] = ea;
    };
    return op;
}

template <class Model>
typename Ppc60x<Model>::Op Ppc60x<Model>::decode(uint32_t w) {
    Op op;
    const unsigned d = rD(w), a = rA(w), b = rB(w);
    const uint8_t base = a ? uint8_t(a) : kNone;
    auto uses = [&](uint8_t x, uint8_t y = kNone) { op.from[0] = x; op.from[1] = y; };
    // logical and rotate forms: rA from rS
    auto toA = [&](uint8_t second = kNone) {
        uses(uint8_t(d), second);
        op.to[0] = uint8_t(a);
        if (rc(w)) op.to[1] = kCr;
    };
    switch (opcode(w)) {
    case 3:  // twi
        uses(uint8_t(a));
        op.latency = op.throughput = 2;
        op.run = [](Ppc60x& c, uint32_t x) { c.trapIf(x, c.r_[rA(x)], uint32_t(simm(x))); };
        break;
    case 7:  // mulli
        uses(uint8_t(a));
        op.to[0] = uint8_t(d);
        op.latency = op.throughput = uint8_t(multiplyCycles(uint32_t(simm(w)), true));
        op.run = [](Ppc60x& c, uint32_t x) { c.r_[rD(x)] = c.r_[rA(x)] * uint32_t(simm(x)); };
        break;
    case 8:  // subfic
        uses(uint8_t(a));
        op.to = {uint8_t(d), kXer, kNone};
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint64_t sum = uint64_t(~c.r_[rA(x)]) + uint32_t(simm(x)) + 1;
            c.r_[rD(x)] = uint32_t(sum);
            c.setCarry((sum >> 32) != 0);
        };
        break;
    case 10:  // cmpli
        if (w & (1u << 21)) return illegalOp();  // l=1 is 64-bit
        uses(uint8_t(a));
        op.to[0] = kCr;
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t v = c.r_[rA(x)], i = uimm(x);
            c.setCrField(crfD(x), (v < i ? 8u : v > i ? 4u : 2u) | (c.xer_ >> 31));
        };
        break;
    case 11:  // cmpi
        if (w & (1u << 21)) return illegalOp();
        uses(uint8_t(a));
        op.to[0] = kCr;
        op.run = [](Ppc60x& c, uint32_t x) {
            const int32_t v = int32_t(c.r_[rA(x)]), i = simm(x);
            c.setCrField(crfD(x), (v < i ? 8u : v > i ? 4u : 2u) | (c.xer_ >> 31));
        };
        break;
    case 12: case 13:  // addic, addic.
        uses(uint8_t(a));
        op.to = {uint8_t(d), kXer, opcode(w) == 13 ? kCr : kNone};
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint64_t sum = uint64_t(c.r_[rA(x)]) + uint32_t(simm(x));
            c.r_[rD(x)] = uint32_t(sum);
            c.setCarry((sum >> 32) != 0);
            if (opcode(x) == 13) c.setCr0(uint32_t(sum));
        };
        break;
    case 14:  // addi
        uses(base);
        op.to[0] = uint8_t(d);
        op.run = [](Ppc60x& c, uint32_t x) { c.r_[rD(x)] = (rA(x) ? c.r_[rA(x)] : 0u) + uint32_t(simm(x)); };
        break;
    case 15:  // addis
        uses(base);
        op.to[0] = uint8_t(d);
        op.run = [](Ppc60x& c, uint32_t x) { c.r_[rD(x)] = (rA(x) ? c.r_[rA(x)] : 0u) + (uimm(x) << 16); };
        break;
    case 16:  // bc
        op.unit = Unit::Branch;
        uses(d & kBoIgnoreCondition ? kNone : kCr, d & kBoKeepCtr ? kNone : kCtr);
        op.to = {lk(w) ? kLr : kNone, d & kBoKeepCtr ? kNone : kCtr, kNone};
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t to = uint32_t(int32_t(int16_t(x & 0xFFFC)));
            c.branchTo(x, aa(x) ? to : c.pc_ + to, c.conditionPasses(rD(x), rA(x)));
        };
        break;
    case 17:  // sc
        if (!(w & 2)) return illegalOp();
        op.unit = Unit::System;
        op.latency = op.throughput = 3;
        op.flags = kSerial | kDispatchSerial | kAlone;
        op.run = [](Ppc60x& c, uint32_t) { c.leave(Ppc60xVector::SystemCall, c.pc_ + 4, 0); };
        break;
    case 18:  // b
        op.unit = Unit::Branch;
        if (lk(w)) op.to[0] = kLr;
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t to = uint32_t(int32_t((x & 0x03FFFFFCu) << 6) >> 6);
            c.branchTo(x, aa(x) ? to : c.pc_ + to, true);
        };
        break;
    case 19: return decode19(w);
    case 20:  // rlwimi
        toA(uint8_t(a));
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t m = mask(mb(x), me(x));
            c.logic(x, (rotl(c.r_[rD(x)], rB(x)) & m) | (c.r_[rA(x)] & ~m));
        };
        break;
    case 21:  // rlwinm
        toA();
        op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, rotl(c.r_[rD(x)], rB(x)) & mask(mb(x), me(x))); };
        break;
    case 23:  // rlwnm
        toA(uint8_t(b));
        op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, rotl(c.r_[rD(x)], c.r_[rB(x)] & 31) & mask(mb(x), me(x))); };
        break;
    case 24: case 25: case 26: case 27: case 28: case 29:
        uses(uint8_t(d));
        op.to[0] = uint8_t(a);
        if (opcode(w) >= 28) op.to[1] = kCr;
        switch (opcode(w)) {
        case 24: op.run = [](Ppc60x& c, uint32_t x) { c.r_[rA(x)] = c.r_[rD(x)] | uimm(x); }; break;
        case 25: op.run = [](Ppc60x& c, uint32_t x) { c.r_[rA(x)] = c.r_[rD(x)] | uimm(x) << 16; }; break;
        case 26: op.run = [](Ppc60x& c, uint32_t x) { c.r_[rA(x)] = c.r_[rD(x)] ^ uimm(x); }; break;
        case 27: op.run = [](Ppc60x& c, uint32_t x) { c.r_[rA(x)] = c.r_[rD(x)] ^ uimm(x) << 16; }; break;
        case 28: op.run = [](Ppc60x& c, uint32_t x) { c.setCr0(c.r_[rA(x)] = c.r_[rD(x)] & uimm(x)); }; break;
        default: op.run = [](Ppc60x& c, uint32_t x) { c.setCr0(c.r_[rA(x)] = c.r_[rD(x)] & uimm(x) << 16); }; break;
        }
        break;
    case 31: return decode31(w);
    case 32: op = loadOp<4, false, false, false>(w); break;
    case 33: op = loadOp<4, false, true, false>(w); break;
    case 34: op = loadOp<1, false, false, false>(w); break;
    case 35: op = loadOp<1, false, true, false>(w); break;
    case 36: op = storeOp<4, false, false>(w); break;
    case 37: op = storeOp<4, true, false>(w); break;
    case 38: op = storeOp<1, false, false>(w); break;
    case 39: op = storeOp<1, true, false>(w); break;
    case 40: op = loadOp<2, false, false, false>(w); break;
    case 41: op = loadOp<2, false, true, false>(w); break;
    case 42: op = loadOp<2, true, false, false>(w); break;
    case 43: op = loadOp<2, true, true, false>(w); break;
    case 44: op = storeOp<2, false, false>(w); break;
    case 45: op = storeOp<2, true, false>(w); break;
    case 46:    // lmw
    case 47: {  // stmw
        const bool loads = opcode(w) == 46;
        op.unit = Unit::Load;
        uses(base);
        op.latency = op.throughput = uint8_t((loads ? 2u : 1u) + 32u - d);
        op.flags = uint8_t(kSerial | kAlone | (loads ? kDispatchSerial : 0));
        op.run = [](Ppc60x& c, uint32_t x) {
            uint32_t ea = c.address<false, false>(x);
            // the 603's dar holds the second word's address (603UM 4.5.6.1)
            if ((ea & 3) || c.littleEndian()) c.alignment(kSearches ? ea : ea + 4);
            for (unsigned r = rD(x); r < 32; ++r, ea += 4)
                if (opcode(x) == 46) c.r_[r] = c.load(ea, 4);
                else c.store(ea, 4, c.r_[r]);
        };
        break;
    }
    case 48: op = floatMemoryOp<0, false, false>(w); break;
    case 49: op = floatMemoryOp<0, true, false>(w); break;
    case 50: op = floatMemoryOp<1, false, false>(w); break;
    case 51: op = floatMemoryOp<1, true, false>(w); break;
    case 52: op = floatMemoryOp<2, false, false>(w); break;
    case 53: op = floatMemoryOp<2, true, false>(w); break;
    case 54: op = floatMemoryOp<3, false, false>(w); break;
    case 55: op = floatMemoryOp<3, true, false>(w); break;
    case 59: case 63: return decodeFloat(w);
    default: return illegalOp();
    }
    op.word = w;
    return op;
}

template <class Model>
typename Ppc60x<Model>::Op Ppc60x<Model>::decode19(uint32_t w) {
    Op op;
    op.word = w;
    op.unit = Unit::System;
    op.flags = kSerial | kAlone;
    op.from[0] = op.to[0] = kCr;
    switch (xo10(w)) {
    case 0:  // mcrf
        op.run = [](Ppc60x& c, uint32_t x) { c.setCrField(crfD(x), c.cr_ >> (28 - 4 * crfS(x))); };
        break;
    case 16: case 528: {  // bclr, bcctr
        const unsigned bo = rD(w);
        op.unit = Unit::Branch;
        op.flags = 0;
        op.from = {xo10(w) == 16 ? kLr : kCtr, bo & kBoIgnoreCondition ? kNone : kCr, bo & kBoKeepCtr ? kNone : kCtr, kNone};
        op.to = {lk(w) ? kLr : kNone, bo & kBoKeepCtr ? kNone : kCtr, kNone};
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t target = (xo10(x) == 16 ? c.lr_ : c.ctr_) & ~3u;
            c.branchTo(x, target, c.conditionPasses(rD(x), rA(x)));
        };
        break;
    }
    case 33: case 129: case 193: case 225: case 257: case 289: case 417: case 449:
        op.run = [](Ppc60x& c, uint32_t x) {
            const bool p = (c.cr_ >> (31 - rA(x))) & 1u, q = (c.cr_ >> (31 - rB(x))) & 1u;
            bool v = false;
            switch (xo10(x)) {
            case 33: v = !(p || q); break;   // crnor
            case 129: v = p && !q; break;    // crandc
            case 193: v = p != q; break;     // crxor
            case 225: v = !(p && q); break;  // crnand
            case 257: v = p && q; break;     // crand
            case 289: v = p == q; break;     // creqv
            case 417: v = p || !q; break;    // crorc
            default: v = p || q; break;      // cror
            }
            const uint32_t bit = 1u << (31 - rD(x));
            c.cr_ = v ? c.cr_ | bit : c.cr_ & ~bit;
        };
        break;
    case 50:  // rfi (603UM 4.2.2, PEM rfi)
        op.latency = op.throughput = 3;
        op.flags |= kDispatchSerial | kRefetch;
        op.run = [](Ppc60x& c, uint32_t) {
            c.supervisor();
            c.nextPc_ = c.srr0_ & ~3u;
            c.setMsr(((c.msr_ & ~msr60x::kSaved) | (c.srr1_ & msr60x::kSaved)) & ~(msr60x::kPOW | msr60x::kTGPR));
            c.fetchLine_ = nullptr;
            c.checkFloatEnabledByMsr();
        };
        break;
    case 150:  // isync
        op.flags |= kDispatchSerial | kRefetch;
        op.run = [](Ppc60x& c, uint32_t) { c.fetchLine_ = nullptr; };
        break;
    default: return illegalOp();
    }
    return op;
}

template <class Model>
typename Ppc60x<Model>::Op Ppc60x<Model>::decode31(uint32_t w) {
    Op op;
    op.word = w;
    const uint8_t d = uint8_t(rD(w)), a = uint8_t(rA(w)), b = uint8_t(rB(w));
    const uint8_t base = a ? a : kNone, cr = rc(w) ? kCr : kNone;

    // --- xo-form arithmetic: oe is not part of the opcode ---
    op.from = {a, b, kNone, kNone};
    op.to = {d, cr, kNone};
    auto carries = [&](bool in) {
        op.to[2] = kXer;
        if (in) op.from[2] = kXer;
    };
    switch (xo9(w)) {
    case 266: op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, c.r_[rA(x)], c.r_[rB(x)], 0, false); }; return op;
    case 40: op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, ~c.r_[rA(x)], c.r_[rB(x)], 1, false); }; return op;
    case 104: op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, ~c.r_[rA(x)], 0, 1, false); }; return op;
    case 10: carries(false); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, c.r_[rA(x)], c.r_[rB(x)], 0, true); }; return op;
    case 8: carries(false); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, ~c.r_[rA(x)], c.r_[rB(x)], 1, true); }; return op;
    case 138: carries(true); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, c.r_[rA(x)], c.r_[rB(x)], c.carry(), true); }; return op;
    case 234: carries(true); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, c.r_[rA(x)], ~0u, c.carry(), true); }; return op;
    case 202: carries(true); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, c.r_[rA(x)], 0, c.carry(), true); }; return op;
    case 136: carries(true); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, ~c.r_[rA(x)], c.r_[rB(x)], c.carry(), true); }; return op;
    case 232: carries(true); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, ~c.r_[rA(x)], ~0u, c.carry(), true); }; return op;
    case 200: carries(true); op.run = [](Ppc60x& c, uint32_t x) { c.addForm(x, ~c.r_[rA(x)], 0, c.carry(), true); }; return op;
    case 235:  // mullw
        op.flags = kMultiply;
        op.run = [](Ppc60x& c, uint32_t x) {
            const int64_t p = int64_t(int32_t(c.r_[rA(x)])) * int32_t(c.r_[rB(x)]);
            c.r_[rD(x)] = uint32_t(p);
            if (oe(x)) c.setOverflow(p != int64_t(int32_t(p)));
            if (rc(x)) c.setCr0(uint32_t(p));
        };
        return op;
    case 75: case 11:  // mulhw, mulhwu
        if (oe(w)) break;
        op.flags = kMultiply;
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t p = c.r_[rA(x)], q = c.r_[rB(x)];
            const uint32_t v = xo9(x) == 11 ? uint32_t((uint64_t(p) * q) >> 32)
                                            : uint32_t(uint64_t(int64_t(int32_t(p)) * int32_t(q)) >> 32);
            c.r_[rD(x)] = v;
            if (rc(x)) c.setCr0(v);
        };
        return op;
    case 491: case 459:  // divw, divwu
        op.latency = op.throughput = 37;
        op.run = [](Ppc60x& c, uint32_t x) { c.divide(x, xo9(x) == 491); };
        return op;
    default: break;
    }

    // --- logic and shifts: rA from rS ---
    op.from = {d, b, kNone, kNone};
    op.to = {a, cr, kNone};
    switch (xo10(w)) {
    case 28: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, c.r_[rD(x)] & c.r_[rB(x)]); }; return op;
    case 60: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, c.r_[rD(x)] & ~c.r_[rB(x)]); }; return op;
    case 444: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, c.r_[rD(x)] | c.r_[rB(x)]); }; return op;
    case 412: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, c.r_[rD(x)] | ~c.r_[rB(x)]); }; return op;
    case 316: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, c.r_[rD(x)] ^ c.r_[rB(x)]); }; return op;
    case 476: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, ~(c.r_[rD(x)] & c.r_[rB(x)])); }; return op;
    case 124: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, ~(c.r_[rD(x)] | c.r_[rB(x)])); }; return op;
    case 284: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, ~(c.r_[rD(x)] ^ c.r_[rB(x)])); }; return op;
    case 954: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, uint32_t(extend(c.r_[rD(x)], 1))); }; return op;
    case 922: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, uint32_t(extend(c.r_[rD(x)], 2))); }; return op;
    case 26: op.run = [](Ppc60x& c, uint32_t x) { c.logic(x, uint32_t(std::countl_zero(c.r_[rD(x)]))); }; return op;
    case 24:  // slw
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t n = c.r_[rB(x)];
            c.logic(x, (n & 32) ? 0u : c.r_[rD(x)] << (n & 31));
        };
        return op;
    case 536:  // srw
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t n = c.r_[rB(x)];
            c.logic(x, (n & 32) ? 0u : c.r_[rD(x)] >> (n & 31));
        };
        return op;
    case 792: case 824:  // sraw, srawi: ca when ones leave a negative number
        op.to[2] = kXer;
        op.run = [](Ppc60x& c, uint32_t x) {
            const unsigned n = xo10(x) == 824 ? rB(x) : c.r_[rB(x)] & 63;
            const uint32_t s = c.r_[rD(x)];
            const uint32_t lost = n >= 32 ? s : n ? s & ((1u << n) - 1) : 0u;
            c.setCarry((s >> 31) && lost);
            c.logic(x, uint32_t(int32_t(s) >> std::min(n, 31u)));
        };
        return op;
    default: break;
    }

    // --- compares and traps ---
    op.from = {a, b, kNone, kNone};
    op.to = {kCr, kNone, kNone};
    switch (xo10(w)) {
    case 0: case 32:
        if (w & (1u << 21)) return illegalOp();  // l=1 is 64-bit
        if (xo10(w) == 0)
            op.run = [](Ppc60x& c, uint32_t x) {
                const int32_t p = int32_t(c.r_[rA(x)]), q = int32_t(c.r_[rB(x)]);
                c.setCrField(crfD(x), (p < q ? 8u : p > q ? 4u : 2u) | (c.xer_ >> 31));
            };
        else
            op.run = [](Ppc60x& c, uint32_t x) {
                const uint32_t p = c.r_[rA(x)], q = c.r_[rB(x)];
                c.setCrField(crfD(x), (p < q ? 8u : p > q ? 4u : 2u) | (c.xer_ >> 31));
            };
        return op;
    case 4:
        op.to[0] = kNone;
        op.latency = op.throughput = 2;
        op.run = [](Ppc60x& c, uint32_t x) { c.trapIf(x, c.r_[rA(x)], c.r_[rB(x)]); };
        return op;
    default: break;
    }

    // --- indexed loads and stores ---
    switch (xo10(w)) {
    case 23: op = loadOp<4, false, false, true>(w); op.word = w; return op;
    case 55: op = loadOp<4, false, true, true>(w); op.word = w; return op;
    case 87: op = loadOp<1, false, false, true>(w); op.word = w; return op;
    case 119: op = loadOp<1, false, true, true>(w); op.word = w; return op;
    case 279: op = loadOp<2, false, false, true>(w); op.word = w; return op;
    case 311: op = loadOp<2, false, true, true>(w); op.word = w; return op;
    case 343: op = loadOp<2, true, false, true>(w); op.word = w; return op;
    case 375: op = loadOp<2, true, true, true>(w); op.word = w; return op;
    case 151: op = storeOp<4, false, true>(w); op.word = w; return op;
    case 183: op = storeOp<4, true, true>(w); op.word = w; return op;
    case 215: op = storeOp<1, false, true>(w); op.word = w; return op;
    case 247: op = storeOp<1, true, true>(w); op.word = w; return op;
    case 407: op = storeOp<2, false, true>(w); op.word = w; return op;
    case 439: op = storeOp<2, true, true>(w); op.word = w; return op;
    case 535: op = floatMemoryOp<0, false, true>(w); op.word = w; return op;
    case 567: op = floatMemoryOp<0, true, true>(w); op.word = w; return op;
    case 599: op = floatMemoryOp<1, false, true>(w); op.word = w; return op;
    case 631: op = floatMemoryOp<1, true, true>(w); op.word = w; return op;
    case 663: op = floatMemoryOp<2, false, true>(w); op.word = w; return op;
    case 695: op = floatMemoryOp<2, true, true>(w); op.word = w; return op;
    case 727: op = floatMemoryOp<3, false, true>(w); op.word = w; return op;
    case 759: op = floatMemoryOp<3, true, true>(w); op.word = w; return op;
    default: break;
    }

    // --- the load/store unit's others ---
    op.unit = Unit::Load;
    op.latency = 2;
    op.throughput = 1;
    op.from = {base, b, kNone, kNone};
    op.to = {kNone, kNone, kNone};
    switch (xo10(w)) {
    case 534: case 790:  // lwbrx, lhbrx
        op.to[0] = d;
        op.run = [](Ppc60x& c, uint32_t x) {
            const unsigned n = xo10(x) == 534 ? 4 : 2;
            c.r_[rD(x)] = reversed(c.load(c.address<false, true>(x), n), n);
        };
        return op;
    case 662: case 918:  // stwbrx, sthbrx
        op.from[2] = d;
        op.throughput = 2;
        op.flags = kAlone;
        op.run = [](Ppc60x& c, uint32_t x) {
            const unsigned n = xo10(x) == 662 ? 4 : 2;
            c.store(c.address<false, true>(x), n, reversed(c.r_[rD(x)], n));
        };
        return op;
    case 983:  // stfiwx
        op.from[2] = uint8_t(kFpr + d);
        op.throughput = 2;
        op.flags = kAlone;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.requireFloat();
            const uint32_t ea = c.address<false, true>(x);
            c.checkFloatAccess(ea, 4);
            c.store(ea, 4, uint32_t(c.f_[rD(x)]));
        };
        return op;
    case 20:  // lwarx
        op.to[0] = d;
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t ea = c.address<false, true>(x);
            if (ea & 3) c.alignment(ea);
            c.refuseDirectStore(ea, false);
            const Where at = c.translateData(ea, Access::Load);
            c.r_[rD(x)] = uint32_t(c.readData({at.physical ^ (c.littleEndian() ? 4u : 0u), at.wimg}, 4));
            c.reserved_ = true;
            c.reservedLine_ = at.physical & ~(kLineBytes - 1);
        };
        return op;
    case 150:  // stwcx.: any address uses the reservation up (603UM 3.8)
        if (!rc(w)) return illegalOp();
        op.from[2] = d;
        op.to[0] = kCr;
        op.latency = op.throughput = 8;
        op.flags = kSerial | kAlone;
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t ea = c.address<false, true>(x);
            if (ea & 3) c.alignment(ea);
            c.refuseDirectStore(ea, true);
            const Where at = c.translateData(ea, Access::Store);
            const bool stores = c.reserved_;
            c.notes_.stored += stores;
            if (stores) c.writeData({at.physical ^ (c.littleEndian() ? 4u : 0u), at.wimg}, 4, c.r_[rD(x)]);
            c.reserved_ = false;
            c.setCrField(0, (stores ? 2u : 0u) | (c.xer_ >> 31));
        };
        return op;
    case 597: case 533:  // lswi, lswx
        op.flags = kSerial | kDispatchSerial | kAlone;
        op.latency = op.throughput = xo10(w) == 597 ? uint8_t(2 + ((b ? b : 32) + 3) / 4) : uint8_t(0);
        if (xo10(w) == 597) op.from[1] = kNone;
        op.run = [](Ppc60x& c, uint32_t x) {
            if (xo10(x) == 597) c.loadString(x, rA(x) ? c.r_[rA(x)] : 0u, rB(x) ? rB(x) : 32);
            else c.loadString(x, c.address<false, true>(x), c.xer_ & 0x7F);
        };
        return op;
    case 725: case 661:  // stswi, stswx
        op.flags = kSerial | kAlone;
        op.latency = op.throughput = xo10(w) == 725 ? uint8_t(1 + ((b ? b : 32) + 3) / 4) : uint8_t(0);
        if (xo10(w) == 725) op.from[1] = kNone;
        op.run = [](Ppc60x& c, uint32_t x) {
            if (xo10(x) == 725) c.storeString(x, rA(x) ? c.r_[rA(x)] : 0u, rB(x) ? rB(x) : 32);
            else c.storeString(x, c.address<false, true>(x), c.xer_ & 0x7F);
        };
        return op;
    case 310: case 438:  // eciwx, ecowx
        op.run = [](Ppc60x& c, uint32_t x) {
            const uint32_t ea = c.address<false, true>(x);
            if (!(c.ear_ & kEarEnable)) c.dataStorage(ea, kDsiExternalAccess, xo10(x) == 438);
            if (ea & 3) c.alignment(ea);
            c.refuseDirectStore(ea, xo10(x) == 438);
            c.notBuilt("an external control transfer");
        };
        return op;
    case 54: case 86: case 246: case 278: case 470: case 982: case 1014:
        op.flags = kSerial | kAlone;
        op.latency = op.throughput = xo10(w) == 1014 ? 10 : xo10(w) == 982 ? 3 : 2;
        if (xo10(w) == 246 || xo10(w) == 278) op.flags = 0;
        op.run = [](Ppc60x& c, uint32_t x) { c.cacheControl(x, c.address<false, true>(x)); };
        return op;
    case 306:  // tlbie: both ways of the set, in both tlbs (603UM 5.4.3.2)
        op.latency = op.throughput = 3;
        op.flags = kSerial | kAlone;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.supervisor();
            const unsigned set = tlbSet(c.r_[rB(x)]);
            if constexpr (k604) c.announce(c.r_[rB(x)]);  // broadcast (604UM 5.4.3.2)
            for (Tlb* tlb : {&c.itlb_, &c.dtlb_}) {
                for (TlbEntry& e : tlb->sets[set]) e.valid = false;
                c.tlbChanged(*tlb, set);
            }
            if (c.direct_) c.forgetTranslations();  // its code keeps more pages than the tlbs
        };
        return op;
    case 566:  // tlbsync
        op.flags = kSerial | kAlone;
        op.run = [](Ppc60x& c, uint32_t) {
            c.supervisor();
            if constexpr (k604) c.announce(0);
        };
        return op;
    case 978: case 1010:  // tlbld, tlbli: the 603's software search
        if (kSearches) return illegalOp();
        op.latency = op.throughput = xo10(w) == 978 ? 2 : 3;
        op.flags = kSerial | kAlone;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.supervisor();
            if (xo10(x) == 978) c.loadTlb(c.dtlb_, c.r_[rB(x)], c.dcmp_);
            else c.loadTlb(c.itlb_, c.r_[rB(x)], c.icmp_);
        };
        return op;
    default: break;
    }

    // --- the system register unit (603UM tables 6-2, 6-3) ---
    op.unit = Unit::System;
    op.latency = op.throughput = 1;
    op.flags = kSerial | kAlone;
    op.from = {kNone, kNone, kNone, kNone};
    op.to = {kNone, kNone, kNone};
    switch (xo10(w)) {
    case 19:  // mfcr
        op.from[0] = kCr;
        op.to[0] = d;
        op.run = [](Ppc60x& c, uint32_t x) { c.r_[rD(x)] = c.cr_; };
        return op;
    case 144:  // mtcrf
        op.from[0] = d;
        op.to[0] = kCr;
        op.run = [](Ppc60x& c, uint32_t x) {
            uint32_t m = 0;
            for (unsigned f = 0; f < 8; ++f)
                if ((x >> (19 - f)) & 1u) m |= 0xF0000000u >> (4 * f);
            c.cr_ = (c.cr_ & ~m) | (c.r_[rD(x)] & m);
        };
        return op;
    case 512:  // mcrxr
        op.from[0] = kXer;
        op.to = {kCr, kXer, kNone};
        op.flags |= kDispatchSerial;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.setCrField(crfD(x), c.xer_ >> 28);
            c.xer_ &= 0x0FFFFFFFu;
        };
        return op;
    case 339: {  // mfspr
        const unsigned n = sprField(w);
        op.from[0] = n == kSprLr ? kLr : n == kSprCtr ? kCtr : n == kSprXer ? kXer : kNone;
        op.to[0] = d;
        if (n >= kSprDbat0u && n < kSprDbat0u + 8) op.latency = op.throughput = 3;
        op.run = [](Ppc60x& c, uint32_t x) { c.moveFromSpr(x); };
        return op;
    }
    case 467: {  // mtspr
        const unsigned n = sprField(w);
        op.from[0] = d;
        op.to[0] = n == kSprLr ? kLr : n == kSprCtr ? kCtr : n == kSprXer ? kXer : kNone;
        op.latency = op.throughput = n == kSprTbl || n == kSprTbu ? 1 : 2;
        if (n == kSprXer) op.flags |= kDispatchSerial;
        op.run = [](Ppc60x& c, uint32_t x) { c.moveToSpr(x); };
        return op;
    }
    case 371: {  // mftb: 268 and 269 alone (PEM mftb)
        const unsigned n = sprField(w);
        if (n != 268 && n != 269) return illegalOp();
        op.to[0] = d;
        op.run = [](Ppc60x& c, uint32_t x) {
            ++c.idleChanges_;  // the clock's own value: no two passes are alike
            c.r_[rD(x)] = sprField(x) == 268 ? uint32_t(c.timeBase()) : uint32_t(c.timeBase() >> 32);
        };
        return op;
    }
    case 83:  // mfmsr
        op.to[0] = d;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.supervisor();
            c.r_[rD(x)] = c.msr_;
        };
        return op;
    case 146:  // mtmsr
        op.from[0] = d;
        op.latency = op.throughput = 2;
        op.flags |= kDispatchSerial;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.supervisor();
            const uint32_t v = c.r_[rD(x)];
            c.setMsr(v & kMsrImplemented);
            c.checkFloatEnabledByMsr();
            c.enterPowerMode();
        };
        return op;
    case 595: case 659:  // mfsr, mfsrin
        op.to[0] = d;
        if (xo10(w) == 659) op.from[0] = b;
        op.latency = op.throughput = 3;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.supervisor();
            c.r_[rD(x)] = c.sr_[xo10(x) == 595 ? rA(x) & 15 : c.r_[rB(x)] >> 28];
        };
        return op;
    case 210: case 242:  // mtsr, mtsrin
        op.from = {d, xo10(w) == 242 ? b : kNone, kNone, kNone};
        op.latency = op.throughput = 2;
        op.run = [](Ppc60x& c, uint32_t x) {
            c.supervisor();
            c.setSegment(xo10(x) == 210 ? rA(x) & 15 : c.r_[rB(x)] >> 28, c.r_[rD(x)]);
        };
        return op;
    case 598:  // sync
        op.flags |= kDispatchSerial;
        op.run = [](Ppc60x& c, uint32_t) {
            if constexpr (k604) c.announce(0);  // the 604 broadcasts both (604UM table 3-5)
            if (k750 && (c.hid0_ & kHid0Abe)) c.announce(0);  // the 750 when told to (750UM table 2-4)
        };
        return op;
    case 854:  // eieio
        op.run = [](Ppc60x& c, uint32_t) {
            if (k604 || (k750 && (c.hid0_ & kHid0Abe))) c.announce(0);
        };
        return op;
    default: return illegalOp();  // tlbia among them (603UM 5.4.3.2)
    }
}

// --- text, as the 601's but for the instructions only one of them has ---

template <class Model>
std::string Ppc60x<Model>::disassemble(uint32_t w, uint32_t address) {
    char t[96] = "";
    auto say = [&](const char* f, auto... v) { std::snprintf(t, sizeof t, f, v...); };
    const unsigned d = rD(w), a = rA(w), b = rB(w), c = (w >> 6) & 31, xo5 = (w >> 1) & 31;
    const char* dot = rc(w) ? "." : "";
    if (opcode(w) == 31) {
        switch (xo10(w)) {
        case 371: say("mftb r%u,%u", d, sprField(w)); break;
        case 566: say("%s", "tlbsync"); break;
        case 978: say("tlbld r%u", b); break;
        case 1010: say("tlbli r%u", b); break;
        case 983: say("stfiwx f%u,r%u,r%u", d, a, b); break;
        default: break;
        }
    } else if (opcode(w) == 59 && xo5 == 24) {
        say("fres%s f%u,f%u", dot, d, b);
    } else if (opcode(w) == 63 && xo5 == 26) {
        say("frsqrte%s f%u,f%u", dot, d, b);
    } else if (opcode(w) == 63 && xo5 == 23) {
        say("fsel%s f%u,f%u,f%u,f%u", dot, d, a, c, b);
    }
    if (t[0]) return t;
    if (decode(w).run == illegalOp().run) {
        say("dc.l $%08X", w);
        return t;
    }
    return Ppc601::disassemble(w, address);
}

}  // namespace happymac
