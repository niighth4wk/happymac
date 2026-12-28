// ppc603.cpp - the powerpc 603 processor core
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD), appendix C

#include "happymac/cpu/ppc/ppc603.hpp"

#include "ppc603_timing.hpp"

namespace happymac {

template class Ppc60x<Ppc603Model>;

}  // namespace happymac
