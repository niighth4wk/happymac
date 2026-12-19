// m68000_fpu_general.cpp - the mc68881's general and conditional instructions
// references: MC68881/MC68882 User's Manual sec. 3, 4, 6; M68000PRM sec. 8

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/machines/machine.hpp"

#include <cfenv>
#include <cmath>
#include <limits>
#include <cstring>

#include "m68000_internal.hpp"
#include "fpu_exact.hpp"

// cpGEN and the conditionals; the command word is always consumed
// the basic operations exact; the rest in the host's long double
namespace happymac {

namespace {

// bytes per external format (4.1)
constexpr unsigned kFormatBytes[8] = {4, 4, 12, 12, 2, 8, 1, 0};

constexpr unsigned kLong = 0, kSingle = 1, kExtended = 2, kPacked = 3,
                   kWord = 4, kDouble = 5, kByte = 6, kPackedDynamic = 7;

// the FMOVECR constants the manual names (page 4-73)
// values rounded to 64 bits; reserved offsets have none
bool romConstant(unsigned offset, long double& value) {
    switch (offset) {
        case 0x00: value = 3.14159265358979323846264338327950288L; return true;
        case 0x0B: value = 0.301029995663981195213738894724493027L; return true;
        case 0x0C: value = 2.71828182845904523536028747135266250L; return true;
        case 0x0D: value = 1.44269504088896340735992468100189214L; return true;
        case 0x0E: value = 0.434294481903251827651128918916605082L; return true;
        case 0x0F: value = 0.0L; return true;
        case 0x30: value = 0.693147180559945309417232121458176568L; return true;
        case 0x31: value = 2.30258509299404568401799145468436421L; return true;
        case 0x32: value = 1e0L; return true;
        case 0x33: value = 1e1L; return true;
        case 0x34: value = 1e2L; return true;
        case 0x35: value = 1e4L; return true;
        case 0x36: value = 1e8L; return true;
        case 0x37: value = 1e16L; return true;
        case 0x38: value = 1e32L; return true;
        case 0x39: value = 1e64L; return true;
        case 0x3A: value = 1e128L; return true;
        case 0x3B: value = 1e256L; return true;
        case 0x3C: value = 1e512L; return true;
        case 0x3D: value = 1e1024L; return true;
        case 0x3E: value = 1e2048L; return true;
        case 0x3F: value = 1e4096L; return true;
        default: return false;
    }
}

// an integer as extended, exactly
Mc68881::Extended fromInteger(int32_t v) {
    return Mc68881::fromValue(static_cast<long double>(v));
}

// a single or double as extended, exactly: a denormal normalised,
// a NAN's fraction kept below the integer bit (3.2)
Mc68881::Extended fromIeee(uint64_t bits, unsigned fractionBits,
                           unsigned exponentBits) {
    const unsigned exponentAll = (1u << exponentBits) - 1u;
    const int bias = int(exponentAll >> 1);
    const bool sign = ((bits >> (fractionBits + exponentBits)) & 1u) != 0u;
    const unsigned exponent = unsigned(bits >> fractionBits) & exponentAll;
    const uint64_t fraction = bits & ((uint64_t(1) << fractionBits) - 1u);
    const uint16_t s = sign ? 0x8000u : 0u;
    Mc68881::Extended e;
    if (exponent == exponentAll) {
        e.signExponent = uint16_t(s | 0x7FFFu);
        e.mantissa = fraction == 0u ? 0u
                   : (1ull << 63) | (fraction << (63u - fractionBits));
    } else if (exponent == 0u) {
        e.signExponent = s;
        if (fraction != 0u) {
            const int msb = 63 - __builtin_clzll(fraction);
            const int unbiased = 1 - bias - int(fractionBits) + msb;
            e.signExponent = uint16_t(s | unsigned(unbiased + 0x3FFF));
            e.mantissa = fraction << (63 - msb);
        }
    } else {
        e.signExponent = uint16_t(s | unsigned(int(exponent) - bias + 0x3FFF));
        e.mantissa = (1ull << 63) | (fraction << (63u - fractionBits));
    }
    return e;
}

Mc68881::Extended fromSingle(uint32_t bits) { return fromIeee(bits, 23, 8); }
Mc68881::Extended fromDouble(uint64_t bits) { return fromIeee(bits, 52, 11); }

// one stated figure for the coprocessor dialogue
constexpr unsigned kCoprocessorCycles = 35;

// the fcmp and ftst opmodes (sec. 4.5)
constexpr unsigned kOpCompare = 0x38, kOpTest = 0x3A;

// fpsr bits (figure 2-5): the infinity code and the exc byte
constexpr uint32_t kConditionInfinity = 1u << 25;
constexpr uint32_t kExceptionByte = 0xFF00u;
constexpr uint32_t kQuotientByte = 0x00FF0000u;
constexpr unsigned kQuotientShift = 16;
constexpr uint32_t kExcSnan = 1u << 14, kExcOperr = 1u << 13, kExcOvfl = 1u << 12,
                   kExcUnfl = 1u << 11, kExcDz = 1u << 10, kExcInex2 = 1u << 9;

}  // namespace

bool M68000::coprocessorOperandAddress(uint16_t opcode, unsigned bytes,
                                       Address& address) {
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    // -(An) and (An)+ step by the operand; bytes via A7 by two
    const uint32_t delta = (bytes == 1u && reg == 7u) ? 2u : bytes;
    if (mode == 3u) {
        address = s_.a[reg];
        s_.a[reg] += delta;
        return true;
    }
    if (mode == 4u) {
        s_.a[reg] -= delta;
        address = s_.a[reg];
        return true;
    }
    const Operand op = resolve(mode, reg, Size::Long);
    if (!isMemoryMode(op.mode)) return false;
    address = op.address;
    return true;
}

bool M68000::readCoprocessorOperand(uint16_t opcode, unsigned format,
                                    Mc68881::Extended& out, uint32_t* conversion) {
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const unsigned bytes = kFormatBytes[format];
    if (conversion) *conversion = 0;
    // packed decimal is converted to extended first (3.3)
    auto unpackDecimal = [&](const uint32_t in[3]) {
        uint32_t exc = 0;
        out = mc68881PackedIn(in, fpu_->controlRegister(), exc);
        if (conversion) *conversion = exc;
        return true;
    };

    // Dn: byte, word, long or single only
    if (mode == 0u) {
        const uint32_t v = s_.d[reg];
        switch (format) {
            case kByte: out = fromInteger(static_cast<int8_t>(v & 0xFFu)); return true;
            case kWord: out = fromInteger(static_cast<int16_t>(v & 0xFFFFu)); return true;
            case kLong: out = fromInteger(static_cast<int32_t>(v)); return true;
            case kSingle: out = fromSingle(v); return true;
            default: return false;
        }
    }

    // immediate: a byte operand fills a word
    if (mode == 7u && reg == 4u) {
        switch (format) {
            case kByte: out = fromInteger(static_cast<int8_t>(fetchWord() & 0xFFu)); return true;
            case kWord: out = fromInteger(static_cast<int16_t>(fetchWord())); return true;
            case kLong: out = fromInteger(static_cast<int32_t>(fetchLong())); return true;
            case kSingle: out = fromSingle(fetchLong()); return true;
            case kDouble: {
                const uint64_t high = fetchLong();
                const uint64_t low = fetchLong();
                out = fromDouble((high << 32) | low);
                return true;
            }
            case kExtended: {
                const uint32_t first = fetchLong();
                const uint64_t high = fetchLong();
                const uint64_t low = fetchLong();
                out.signExponent = uint16_t(first >> 16);
                out.reserved = uint16_t(first & 0xFFFFu);
                out.mantissa = (high << 32) | low;
                return true;
            }
            case kPacked: {
                uint32_t in[3];
                for (uint32_t& w : in) w = fetchLong();
                return unpackDecimal(in);
            }
            default: return false;
        }
    }

    if (bytes == 0u) return false;
    Address address = 0;
    if (!coprocessorOperandAddress(opcode, bytes, address)) return false;
    if (faulted()) return false;

    switch (format) {
        case kByte:
            out = fromInteger(static_cast<int8_t>(readMemory(address, Size::Byte)));
            return true;
        case kWord:
            out = fromInteger(static_cast<int16_t>(readMemory(address, Size::Word)));
            return true;
        case kLong:
            out = fromInteger(static_cast<int32_t>(readMemory(address, Size::Long)));
            return true;
        case kSingle:
            out = fromSingle(readMemory(address, Size::Long));
            return true;
        case kDouble: {
            const uint64_t high = readMemory(address, Size::Long);
            const uint64_t low = readMemory(address + 4, Size::Long);
            out = fromDouble((high << 32) | low);
            return true;
        }
        case kExtended: {
            // sign and exponent, an unused word, the mantissa (3.2)
            const uint32_t first = readMemory(address, Size::Long);
            const uint64_t high = readMemory(address + 4, Size::Long);
            const uint64_t low = readMemory(address + 8, Size::Long);
            out.signExponent = uint16_t(first >> 16);
            out.reserved = uint16_t(first & 0xFFFFu);
            out.mantissa = (high << 32) | low;
            return true;
        }
        case kPacked: {
            uint32_t in[3];
            for (unsigned i = 0; i < 3u; ++i) in[i] = readMemory(address + 4u * i, Size::Long);
            if (faulted()) return false;
            return unpackDecimal(in);
        }
        default:
            return false;
    }
}

bool M68000::writeCoprocessorOperand(uint16_t opcode, unsigned format,
                                     uint64_t image,
                                     const Mc68881::Extended& imageX,
                                     Address* where) {
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const unsigned bytes = kFormatBytes[format];
    if (where) *where = 0;

    // Dn: byte, word, long or single only
    if (mode == 0u) {
        uint32_t v = s_.d[reg];
        switch (format) {
            case kByte: v = (v & 0xFFFFFF00u) | uint32_t(image & 0xFFu); break;
            case kWord: v = (v & 0xFFFF0000u) | uint32_t(image & 0xFFFFu); break;
            case kLong:
            case kSingle: v = uint32_t(image); break;
            default: return false;
        }
        s_.d[reg] = v;
        return true;
    }

    if (bytes == 0u) return false;
    Address address = 0;
    if (!coprocessorOperandAddress(opcode, bytes, address)) return false;
    if (faulted()) return false;
    if (where) *where = address;

    switch (format) {
        case kByte: writeMemory(address, Size::Byte, uint32_t(image & 0xFFu)); return true;
        case kWord: writeMemory(address, Size::Word, uint32_t(image & 0xFFFFu)); return true;
        case kLong:
        case kSingle: writeMemory(address, Size::Long, uint32_t(image)); return true;
        case kDouble:
            writeMemory(address, Size::Long, uint32_t(image >> 32));
            writeMemory(address + 4, Size::Long, uint32_t(image));
            return true;
        case kExtended:
            // the unused bits are output as zeros (sec. 3, extended format)
            writeMemory(address, Size::Long, uint32_t(imageX.signExponent) << 16);
            writeMemory(address + 4, Size::Long, uint32_t(imageX.mantissa >> 32));
            writeMemory(address + 8, Size::Long, uint32_t(imageX.mantissa));
            return true;
        default:
            return false;
    }
}

unsigned M68000::executeCoprocessorGeneral(uint16_t opcode, int fetched) {
    const uint16_t command =
        fetched >= 0 ? static_cast<uint16_t>(fetched) : fetchWord();
    if (faulted()) return 0;

    // an enabled exception waits for the next instruction (6.1);
    // snan, operr, dz save the source, overflow and underflow the
    // intermediate, inexact alone nothing defined (6.1.2-6.1.7)
    auto armException = [&](uint32_t exc, const Mc68881::Extended& source,
                            const Mc68881::Extended& wrapped) {
        const uint32_t enable = fpu_->controlRegister() & kExceptionByte;
        const uint8_t vector = mc68881Vector(exc, enable);
        if (vector == 0u) return;
        fpu_->setPendingVector(vector);
        if (exc & (kExcSnan | kExcOperr | kExcDz)) fpu_->setExceptionalOperand(source);
        else if (exc & (kExcOvfl | kExcUnfl)) fpu_->setExceptionalOperand(wrapped);
    };

    // moving out leaves the condition codes and sets exc (4.5, 6.1); an
    // enabled exception follows the store, mid-instruction, with the
    // destination's address in the frame (6.2, 7.5.4.2)
    auto movedOut = [&](uint32_t exc, Address where) -> unsigned {
        fpu_->setStatusRegister((fpu_->statusRegister() & ~kExceptionByte) |
                                exc | mc68881Accrued(exc));
        const uint8_t vector =
            mc68881Vector(exc, fpu_->controlRegister() & kExceptionByte);
        if (vector == 0u) return kCoprocessorCycles;
        return kCoprocessorCycles + raiseCoprocessorMidInstruction(vector, where);
    };

    auto unexecuted = [&]() {
        ++unexecutedCp_[(uint32_t(opcode) << 16) | command];
        return kCoprocessorCycles;
    };

    // an empty FMOVEM still consumes its extension words
    auto skipEmptyFmovemOperand = [&](unsigned mode, unsigned reg) {
        if (mode >= 2u && mode != 3u && mode != 4u) {
            (void)resolve(mode, reg, Size::Long);
            if (faulted()) return 0u;
        }
        return kCoprocessorCycles;
    };

    // command bits 15-13 name the group (M68000PRM sec. 8)
    switch (command >> 13) {
        case 0u:
        case 2u: {
            const bool fromMemory = (command >> 13) == 2u;
            const unsigned specifier = (command >> 10) & 7u;
            const unsigned destination = (command >> 7) & 7u;
            const unsigned opmode = command & 0x7Fu;
            auto& fp = fpu_->dataRegisters();

            // FMOVECR: specifier 111; ends the null state, sets FPIAR
            if (fromMemory && specifier == 7u) {
                const unsigned offset = command & 0x7Fu;
                fpu_->markExecuted();
                fpu_->setInstructionAddress(s_.instructionStart);
                long double constant = 0.0L;
                // a reserved offset: idle, register untouched
                if (!romConstant(offset, constant)) return unexecuted();
                // rounded to the FPCR precision; codes set (4.6)
                const long double rounded = fpu_->round(constant);
                fpu_->dataRegisters()[(command >> 7) & 7u] =
                    Mc68881::fromValue(rounded);
                fpu_->setConditionCodes(rounded);
                return kCoprocessorCycles;
            }

            Mc68881::Extended sourceX{};
            uint32_t conversion = 0;   // INEX1 from a packed operand (6.1.8)
            if (fromMemory) {
                if (!readCoprocessorOperand(opcode, specifier, sourceX, &conversion)) {
                    if (faulted()) return 0;
                    return unexecuted();  // bad modes
                }
                if (faulted()) return 0;
            } else {
                sourceX = fp[specifier];
            }
            const long double source = Mc68881::value(sourceX);

            // the programmer's model until the part finishes (5.1.1.2)
            Mc68881::Completion before;
            before.fp = fp;
            before.fpsr = fpu_->statusRegister();
            before.pendingVector = fpu_->pendingVector();
            before.exceptionalOperand = fpu_->exceptionalOperand();
            const Mc68881::Extended destinationBefore = fp[destination];
            auto held = [&]() {
                return holdCoprocessorResult(before, opmode,
                                             fromMemory ? specifier : 8u,
                                             destination, sourceX,
                                             destinationBefore, kCoprocessorCycles);
            };

            fpu_->markExecuted();
            // FPIAR holds the instruction's address (4.6.2)
            fpu_->setInstructionAddress(s_.instructionStart);

            // the basic and integer operations exactly, with their exc byte
            Mc68881::Extended exact{};
            Mc68881::Extended wrapped{};
            uint32_t exc = 0;
            int quotient = -1;
            if (mc68881Arithmetic(opmode, sourceX, fp[destination],
                                  fpu_->controlRegister(), exact, exc, wrapped) ||
                mc68881Exact(opmode, sourceX, fp[destination],
                             fpu_->controlRegister(), exact, exc, wrapped, quotient)) {
                exc |= conversion;
                const uint32_t enable = fpu_->controlRegister() & kExceptionByte;
                const bool compares = opmode == kOpCompare || opmode == kOpTest;
                // an enabled snan, operr or dz ends the instruction unwritten
                const bool withheld = mc68881Withholds(exc, enable);
                if (!compares && !withheld) fp[destination] = exact;
                uint32_t fpsr = fpu_->statusRegister();
                if (!withheld) {
                    fpu_->setConditionCodes(exact);
                    fpsr = fpu_->statusRegister();
                    // fcmp always clears the infinity bit (4-31)
                    if (opmode == kOpCompare) fpsr &= ~kConditionInfinity;
                }
                fpsr = (fpsr & ~kExceptionByte) | exc | mc68881Accrued(exc);
                // fmod and frem load the quotient byte (2.3.2)
                if (quotient >= 0)
                    fpsr = (fpsr & ~kQuotientByte) | (uint32_t(quotient) << kQuotientShift);
                fpu_->setStatusRegister(fpsr);
                armException(exc, sourceX, wrapped);
                return held();
            }

            // the transcendentals, in the host's long double
            long double result = 0.0L;
            std::feclearexcept(FE_ALL_EXCEPT);

            switch (opmode) {
                case 0x02: result = std::sinh(source); break;
                case 0x06: result = std::log1p(source); break;      // FLOGNP1
                case 0x08: result = std::expm1(source); break;      // FETOXM1
                case 0x09: result = std::tanh(source); break;
                case 0x0A: result = std::atan(source); break;
                case 0x0C: result = std::asin(source); break;
                case 0x0D: result = std::atanh(source); break;
                case 0x0E: result = std::sin(source); break;
                case 0x0F: result = std::tan(source); break;
                case 0x10: result = std::exp(source); break;        // FETOX
                case 0x11: result = std::exp2(source); break;       // FTWOTOX
                case 0x12: result = std::pow(10.0L, source); break; // FTENTOX
                case 0x14: result = std::log(source); break;
                case 0x15: result = std::log10(source); break;
                case 0x16: result = std::log2(source); break;
                case 0x19: result = std::cosh(source); break;
                case 0x1C: result = std::acos(source); break;
                case 0x1D: result = std::cos(source); break;
                default:
                    if (opmode >= 0x30u && opmode <= 0x37u) {       // FSINCOS
                        // cosine to the low three bits' register, sine to the destination
                        fp[opmode & 7u] = Mc68881::fromValue(
                            fpu_->round(std::cos(source)));
                        result = std::sin(source);
                        break;
                    }
                    return unexecuted();
            }

            result = fpu_->round(result);
            // the others take their exc byte from the host's flags
            uint32_t fpuExc = 0;
            const int flags = std::fetestexcept(FE_ALL_EXCEPT);
            if (flags & FE_INVALID) fpuExc |= kExcOperr;
            if (flags & FE_OVERFLOW) fpuExc |= kExcOvfl;
            if (flags & FE_UNDERFLOW) fpuExc |= kExcUnfl;
            if (flags & FE_DIVBYZERO) fpuExc |= kExcDz;
            if (flags & FE_INEXACT) fpuExc |= kExcInex2;
            fpuExc |= conversion;
            if (!mc68881Withholds(fpuExc, fpu_->controlRegister() & kExceptionByte)) {
                fp[destination] = Mc68881::fromValue(result);
                fpu_->setConditionCodes(result);
            }
            fpu_->setStatusRegister((fpu_->statusRegister() & ~kExceptionByte) |
                                    fpuExc | mc68881Accrued(fpuExc));
            armException(fpuExc, sourceX, fpu_->exceptionalOperand());
            return held();
        }

        case 3u: {
            // FMOVE FPn to <ea>; low seven bits the k-factor
            const unsigned format = (command >> 10) & 7u;
            const unsigned source = (command >> 7) & 7u;
            if (format == kPacked || format == kPackedDynamic) {
                // twelve bytes, never a data register (4-68)
                if (((opcode >> 3) & 7u) <= 1u) return unexecuted();
                // a dynamic k-factor is rrr0000: the low seven bits of Dr
                const unsigned k = format == kPacked ? command & 0x7Fu
                                                     : s_.d[(command >> 4) & 7u] & 0x7Fu;
                Address address = 0;
                if (!coprocessorOperandAddress(opcode, 12u, address)) {
                    if (faulted()) return 0;
                    return unexecuted();
                }
                if (faulted()) return 0;
                fpu_->markExecuted();
                fpu_->setInstructionAddress(s_.instructionStart);
                uint32_t image[3];
                uint32_t exc = 0;
                mc68881PackedOut(fpu_->dataRegisters()[source], k,
                                 fpu_->controlRegister(), image, exc);
                for (unsigned i = 0; i < 3u; ++i)
                    writeMemory(address + 4u * i, Size::Long, image[i]);
                if (faulted()) return 0;
                return movedOut(exc, address);
            }
            fpu_->markExecuted();
            fpu_->setInstructionAddress(s_.instructionStart);
            uint64_t image = 0;
            Mc68881::Extended imageX{};
            uint32_t exc = 0;
            if (!mc68881MoveOut(format, fpu_->dataRegisters()[source],
                                fpu_->controlRegister(), image, imageX, exc))
                return unexecuted();
            Address where = 0;
            if (!writeCoprocessorOperand(opcode, format, image, imageX, &where)) {
                if (faulted()) return 0;
                return unexecuted();
            }
            if (faulted()) return 0;
            return movedOut(exc, where);
        }

        case 4u:
        case 5u: {
            // control registers: FPCR, FPSR, FPIAR, in that order
            const bool toMemory = ((command >> 13) & 1u) != 0u;
            const unsigned list = (command >> 10) & 7u;
            unsigned count = 0;
            for (unsigned bit = 0; bit < 3; ++bit)
                if ((list & (1u << bit)) != 0u) ++count;
            const unsigned mode = (opcode >> 3) & 7u;
            const unsigned reg = opcode & 7u;
            if (count == 0u) return skipEmptyFmovemOperand(mode, reg);

            // one control register may use Dn; FPIAR also An
            if (mode == 0u || mode == 1u) {
                if (count != 1u) return unexecuted();
                uint32_t& r = (mode == 0u) ? s_.d[reg] : s_.a[reg];
                if (toMemory) {
                    r = (list & 4u) ? fpu_->controlRegister()
                      : (list & 2u) ? fpu_->statusRegister()
                                    : fpu_->instructionAddress();
                } else {
                    if (list & 4u) fpu_->setControlRegister(r);
                    else if (list & 2u) fpu_->setStatusRegister(r);
                    else fpu_->setInstructionAddress(r);
                }
                // control moves raise nothing, keep the null state (4.5)
                return kCoprocessorCycles;
            }

            Address address = 0;
            if (mode == 4u) {
                // predecrement by the total size first
                s_.a[reg] -= 4u * count;
                address = s_.a[reg];
            } else if (mode == 3u) {
                address = s_.a[reg];
                s_.a[reg] += 4u * count;
            } else {
                const Operand op = resolve(mode, reg, Size::Long);
                if (!isMemoryMode(op.mode)) return unexecuted();
                address = op.address;
            }
            if (faulted()) return 0;

            for (unsigned bit = 3; bit-- > 0;) {
                if ((list & (1u << bit)) == 0u) continue;
                if (toMemory) {
                    const uint32_t v = (bit == 2u) ? fpu_->controlRegister()
                                     : (bit == 1u) ? fpu_->statusRegister()
                                                   : fpu_->instructionAddress();
                    writeMemory(address, Size::Long, v);
                } else {
                    const uint32_t v = readMemory(address, Size::Long);
                    if (bit == 2u) fpu_->setControlRegister(v);
                    else if (bit == 1u) fpu_->setStatusRegister(v);
                    else fpu_->setInstructionAddress(v);
                }
                if (faulted()) return 0;
                address += 4u;
            }
            return kCoprocessorCycles;
        }

        default: {
            // data registers, twelve bytes each, FP7 to FP0
            const bool toMemory = ((command >> 13) & 1u) != 0u;
            const unsigned listMode = (command >> 11) & 3u;
            const bool dynamic = (listMode & 1u) != 0u;
            const bool predecrement = (listMode & 2u) == 0u;
            unsigned list = dynamic ? (s_.d[(command >> 4) & 7u] & 0xFFu)
                                    : (command & 0xFFu);
            // the mask is reversed for -(An)
            unsigned selected = 0;
            for (unsigned i = 0; i < 8; ++i)
                if ((list & (1u << i)) != 0u)
                    selected |= 1u << (predecrement ? i : (7u - i));

            unsigned count = 0;
            for (unsigned i = 0; i < 8; ++i)
                if ((selected & (1u << i)) != 0u) ++count;
            const unsigned mode = (opcode >> 3) & 7u;
            const unsigned reg = opcode & 7u;
            if (count == 0u) return skipEmptyFmovemOperand(mode, reg);
            Address address = 0;
            if (mode == 4u) {
                if (!toMemory) return unexecuted();  // predecrement stores only
                s_.a[reg] -= 12u * count;
                address = s_.a[reg];
            } else if (mode == 3u) {
                if (toMemory) return unexecuted();  // postincrement loads only
                address = s_.a[reg];
                s_.a[reg] += 12u * count;
            } else {
                const Operand op = resolve(mode, reg, Size::Long);
                if (!isMemoryMode(op.mode)) return unexecuted();
                address = op.address;
            }
            if (faulted()) return 0;

            auto& fp = fpu_->dataRegisters();
            for (unsigned i = 8; i-- > 0;) {  // FP7 down to FP0
                if ((selected & (1u << i)) == 0u) continue;
                if (toMemory) {
                    writeMemory(address, Size::Long,
                                (uint32_t(fp[i].signExponent) << 16) | fp[i].reserved);
                    writeMemory(address + 4, Size::Long,
                                uint32_t(fp[i].mantissa >> 32));
                    writeMemory(address + 8, Size::Long,
                                uint32_t(fp[i].mantissa & 0xFFFFFFFFu));
                } else {
                    const uint32_t first = readMemory(address, Size::Long);
                    const uint64_t high = readMemory(address + 4, Size::Long);
                    const uint64_t low = readMemory(address + 8, Size::Long);
                    fp[i].signExponent = uint16_t(first >> 16);
                    fp[i].reserved = uint16_t(first & 0xFFFFu);
                    fp[i].mantissa = (high << 32) | low;
                }
                if (faulted()) return 0;
                address += 12u;
            }
            // no conversion, no status change, phase kept
            return kCoprocessorCycles;
        }
    }
}

unsigned M68000::executeCoprocessorConditional(uint16_t opcode) {
    // FScc, FDBcc, FTRAPcc: told apart by the ea field (4.4)
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const uint16_t command = fetchWord();
    if (faulted()) return 0;
    const unsigned predicate = command & 0x3Fu;

    bool signalsUnordered = false;
    const bool taken = fpu_->evaluate(predicate, signalsUnordered);
    fpu_->markExecuted();
    if (reportBsun(signalsUnordered))
        return raiseException(kBsunVector, true);

    if (mode == 1u) {
        // FDBcc: decrement and branch, as DBcc
        const uint32_t base = s_.pc;
        const int32_t displacement = static_cast<int16_t>(fetchWord());
        if (faulted()) return 0;
        if (taken) return kCoprocessorCycles;
        const uint16_t counter = uint16_t((s_.d[reg] & 0xFFFFu) - 1u);
        s_.d[reg] = (s_.d[reg] & 0xFFFF0000u) | counter;
        if (counter != 0xFFFFu)
            jumpTo(static_cast<uint32_t>(base + displacement));
        return kCoprocessorCycles;
    }

    if (mode == 7u && (reg == 2u || reg == 3u || reg == 4u)) {
        // FTRAPcc: word, long or no operand
        if (reg == 2u) fetchWord();
        else if (reg == 3u) fetchLong();
        if (faulted()) return 0;
        if (taken) return raiseFormatTwo(vec::kTrapv);
        return kCoprocessorCycles;
    }

    // FScc: a byte of all ones or zeroes
    const Operand op = resolve(mode, reg, Size::Byte);
    if (op.mode == EaMode::AddressRegister || op.mode == EaMode::Immediate ||
        op.mode == EaMode::Invalid)
        return raiseException(vec::kIllegalInstruction, true);
    writeOperand(op, Size::Byte, taken ? 0xFFu : 0x00u);
    if (faulted()) return 0;
    return kCoprocessorCycles;
}

}  // namespace happymac
