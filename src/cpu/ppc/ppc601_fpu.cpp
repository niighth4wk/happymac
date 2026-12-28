// ppc601_fpu.cpp - the 601's floating-point arithmetic, conversion and compares
// references: PowerPC 601 RISC Microprocessor User's Manual, 2.5, 5.4.7 and ch. 10

#include "happymac/cpu/ppc/ppc601.hpp"

#include "ppc_float.hpp"

namespace happymac {

using namespace ppc;

// --- results into frD and the fpscr ---

void Ppc601::finishFloat(unsigned d, const ppc::FloatOutcome& o, bool rc) {
    const uint32_t before = fpscr_;
    if (o.write) f_[d] = o.bits;
    setFpscr(o.fpscr, before);
    if (rc) setCr1FromFpscr();
}

void Ppc601::floatArithmetic(uint32_t w, bool singleFormat) {
    const unsigned xo = (w >> 1) & 31;
    const uint64_t a = f_[rA(w)], b = f_[rB(w)], c = f_[(w >> 6) & 31];
    if (singleFormat && !singleOperands(xo, a, b, c))
        notBuilt("single-precision arithmetic on an operand a single cannot hold");
    finishFloat(rD(w), ppc::floatArithmetic(xo, a, b, c, fpscr_, singleFormat), rc(w));
}

void Ppc601::floatRoundToSingle(uint32_t w) {
    finishFloat(rD(w), ppc::floatRoundToSingle(f_[rB(w)], fpscr_), rc(w));
}

void Ppc601::floatConvertToInteger(uint32_t w, bool towardZero) {
    finishFloat(rD(w), ppc::floatConvertToInteger(f_[rB(w)], fpscr_, towardZero), rc(w));
}

void Ppc601::floatCompare(uint32_t w, bool ordered) {
    const uint32_t before = fpscr_;
    uint32_t v = fpscr_;
    const uint32_t cc = ppc::floatCompare(f_[rA(w)], f_[rB(w)], ordered, v);
    setFpscr(v, before);
    setCrField(crfD(w), cc);
}

// --- opcode 59: single-precision arithmetic ---

void Ppc601::executeGroup59(uint32_t w) {
    requireFloatingPoint();
    switch ((w >> 1) & 31) {
    case kFdiv: case kFsub: case kFadd: case kFmul: case kFmsub: case kFmadd: case kFnmsub: case kFnmadd:
        floatArithmetic(w, true);
        return;
    default:
        // fres, fsqrts and the rest are not on the 601 (601UM 10.3)
        illegal();
    }
}

}  // namespace happymac
