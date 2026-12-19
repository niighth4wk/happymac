// m68000_disasm.hpp - a 68000 family disassembler, for diagnostics
// references: M68000 Family Programmer's Reference Manual

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/types.hpp"

namespace happymac {

// disassembly for diagnostics; apart from execution
// `readWord` must not touch the bus
struct Disassembly {
    std::string text;      ///< "MOVE.B (A6),-(A7)"
    unsigned length = 2;   ///< bytes the instruction occupies
};

Disassembly disassemble(Address pc,
                        const std::function<uint16_t(Address)>& readWord);

}  // namespace happymac
