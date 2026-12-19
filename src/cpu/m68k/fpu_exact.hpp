// fpu_exact.hpp - exact floating-point arithmetic shared by both fpus
// references: MC68881/MC68882 User's Manual sec. 4, 6; MC68040 User's Manual sec. 9

#pragma once

#include "happymac/cpu/m68k/mc68881.hpp"

#include <cstdint>

namespace happymac {

// branch or set on unordered (MC68881UM table 6-1)
inline constexpr uint8_t kBsunVector = 48;

// fmove, fsqrt, fabs, fneg, fdiv, fadd, fmul, fsub, fcmp, ftst
// to the fpcr's precision and mode, with the exc byte;
// false for any other opmode
// wrapped: the intermediate for an overflow or underflow frame
bool mc68881Arithmetic(unsigned opmode, const Mc68881::Extended& source,
                       const Mc68881::Extended& dest, uint32_t fpcr,
                       Mc68881::Extended& result, uint32_t& exc,
                       Mc68881::Extended& wrapped);

// fint, fintrz, fgetexp, fgetman, fmod, frem, fscale, fsgldiv, fsglmul
// exactly, as mc68881Arithmetic; quotient is the fpsr's quotient byte
// for fmod and frem (figure 2-5), -1 for the others
bool mc68881Exact(unsigned opmode, const Mc68881::Extended& source,
                  const Mc68881::Extended& dest, uint32_t fpcr,
                  Mc68881::Extended& result, uint32_t& exc,
                  Mc68881::Extended& wrapped, int& quotient);

// the aexc bits an exc byte adds (MC68881UM 6.1.10)
uint32_t mc68881Accrued(uint32_t exc);

// fmove fpn to <ea> in an external format: the image (byte to double)
// or imageX (extended) and the exc byte; false for packed
bool mc68881MoveOut(unsigned format, const Mc68881::Extended& source,
                    uint32_t fpcr, uint64_t& image, Mc68881::Extended& imageX,
                    uint32_t& exc);

// fmove fpn to <ea> as packed decimal: three longs, high first, and
// the exc byte; kField is the k-factor's seven bits (4-68)
void mc68881PackedOut(const Mc68881::Extended& source, unsigned kField,
                      uint32_t fpcr, uint32_t out[3], uint32_t& exc);

// a packed decimal operand as extended, rounded in the fpcr's mode;
// an inexact conversion sets INEX1 in exc (4.3)
Mc68881::Extended mc68881PackedIn(const uint32_t in[3], uint32_t fpcr,
                                  uint32_t& exc);

// the vector an exc byte takes under the fpcr's enable byte, or 0
uint8_t mc68881Vector(uint32_t exc, uint32_t enable);

// whether an enabled exception leaves the register unwritten (6.1.2-6.1.4)
bool mc68881Withholds(uint32_t exc, uint32_t enable);

}  // namespace happymac
