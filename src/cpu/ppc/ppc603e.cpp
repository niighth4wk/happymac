// ppc603e.cpp - the powerpc 603e and 603ev processor cores
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD)

#include "happymac/cpu/ppc/ppc603.hpp"

#include "ppc603_timing.hpp"

namespace happymac {

template class Ppc60x<Ppc603eModel>;
template class Ppc60x<Ppc603evModel>;

}  // namespace happymac
