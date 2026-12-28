// ppc60x_internal.hpp - constants the parts of the 603 and 604 cores share
// references: MPC603e & EC603e RISC Microprocessors User's Manual, tables 2-2, 2-7; PowerPC 604 RISC
// Microprocessor User's Manual, tables 2-2, 2-3

#pragma once

#include "ppc601_internal.hpp"

namespace happymac::ppc {

inline constexpr uint32_t kLineMask = 31;
// wimg as bat lower and pte word 1 hold it, less its low three bits
inline constexpr uint32_t kW = 8, kI = 4, kM = 2, kG = 1;
// hid0: the caches' enable and lock bits, alike in both
inline constexpr uint32_t kIce = 1u << 15, kDce = 1u << 14, kIlock = 1u << 13, kDlock = 1u << 12;
// the 604's: more than one instruction at a time, and the branch history table
inline constexpr uint32_t kHid0Parallel = 1u << 7, kHid0History = 1u << 2;
inline constexpr uint32_t kHid0NoTargets = 1u << 1;  // the 604e's, its target address cache off (604eUM table 2-3)
inline constexpr uint32_t kHid0Abe = 1u << 3;  // the 603ev's address broadcast enable (603UM table 2-2)
inline constexpr uint32_t kHid0Btic = 1u << 5, kHid0NoTouch = 1u;  // the 750's target cache on, its touches off (750UM table 2-4)
// iabr's enable bit
inline constexpr uint32_t kIabrEnable = 2u;

}  // namespace happymac::ppc
