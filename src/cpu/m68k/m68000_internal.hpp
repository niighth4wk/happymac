// m68000_internal.hpp - the 68000 core's internal tables
// references: MC68000 User's Manual sec. 8 (not sec. 7, the 68008)

#pragma once

#include "happymac/cpu/m68k/m68000_ea.hpp"

namespace happymac {
namespace m68k {

/// Table 8-1, "Effective Address Calculation Times". Indexed by EaMode;
/// column 0 is byte/word, column 1 is long.
inline constexpr unsigned kEaTime[12][2] = {
    {  0,  0 },  // Dn
    {  0,  0 },  // An
    {  4,  8 },  // (An)
    {  4,  8 },  // (An)+
    {  6, 10 },  // -(An)
    {  8, 12 },  // (d16,An)
    { 10, 14 },  // (d8,An,Xn)
    {  8, 12 },  // (xxx).W
    { 12, 16 },  // (xxx).L
    {  8, 12 },  // (d16,PC)
    { 10, 14 },  // (d8,PC,Xn)
    {  4,  8 },  // #<data>
};

inline unsigned eaTime(EaMode m, Size size) {
    const int i = static_cast<int>(m);
    if (i > static_cast<int>(EaMode::Immediate)) return 0;
    return kEaTime[i][size == Size::Long ? 1 : 0];
}

/// Table 8-4 footnote **: "The base time of six clock periods is increased to
/// eight if the effective address mode is register direct or immediate."
inline bool isRegisterDirectOrImmediate(EaMode m) {
    return m == EaMode::DataRegister || m == EaMode::AddressRegister ||
           m == EaMode::Immediate;
}

/// The size field used by most of the instruction set (opcode bits 7-6).
/// MOVE uses a different encoding in bits 13-12.
inline constexpr Size decodeStandardSize(unsigned field, bool* ok) {
    *ok = true;
    switch (field) {
        case 0: return Size::Byte;
        case 1: return Size::Word;
        case 2: return Size::Long;
        default: *ok = false; return Size::Byte;
    }
}

/// Table 8-10, "JMP, JSR, LEA, PEA, and MOVEM Instruction Execution Times".
/// Indexed by EaMode; zero means the mode is not permitted for that instruction
/// (all four are control-addressing only, per M68000PRM table 2-4).
inline constexpr unsigned kJmpTime[12] = {
    0, 0, /*(An)*/ 8, 0, 0, /*(d16,An)*/ 10, /*(d8,An,Xn)*/ 14,
    /*(xxx).W*/ 10, /*(xxx).L*/ 12, /*(d16,PC)*/ 10, /*(d8,PC,Xn)*/ 14, 0,
};
inline constexpr unsigned kJsrTime[12] = {
    0, 0, 16, 0, 0, 18, 22, 18, 20, 18, 22, 0,
};
inline constexpr unsigned kLeaTime[12] = {
    0, 0, 4, 0, 0, 8, 12, 8, 12, 8, 12, 0,
};
inline constexpr unsigned kPeaTime[12] = {
    0, 0, 12, 0, 0, 16, 20, 16, 20, 16, 20, 0,
};

inline unsigned lookupTime(const unsigned (&table)[12], EaMode m) {
    const int i = static_cast<int>(m);
    if (i > static_cast<int>(EaMode::Immediate)) return 0;
    return table[i];
}

// table 8-14, exception processing times
inline constexpr unsigned kAddressErrorCycles = 50;   // 50(4/7)
inline constexpr unsigned kBusErrorCycles = 50;       // 50(4/7)
inline constexpr unsigned kIllegalInstructionCycles = 34;
inline constexpr unsigned kPrivilegeViolationCycles = 34;
inline constexpr unsigned kTraceCycles = 34;
inline constexpr unsigned kTrapCycles = 34;
inline constexpr unsigned kInterruptCycles = 44;

}  // namespace m68k
}  // namespace happymac
