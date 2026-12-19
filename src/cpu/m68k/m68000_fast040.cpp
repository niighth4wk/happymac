// m68000_fast040.cpp - the mc68040's predecoded instruction handlers
// references: M68000PRM (MOVE, MOVEA); M68040 User's Manual sec. 10
//
// each opcode is decoded once into a handler specialised for its size and
// addressing modes; the steps, their order and every side effect are the
// general handlers', so an opcode without one runs the general path unchanged

#include "happymac/cpu/m68k/m68000.hpp"

#include <array>
#include <memory>
#include <utility>

#include "m68000_internal.hpp"

namespace happymac {

struct Fast040 {
    using Handler = M68000::FastHandler040;

    // --- data accesses ---

    // SIZ for the frame: 00 long, 01 byte, 10 word (UM 7.1)
    static constexpr unsigned sizeCode(Size s) {
        return s == Size::Byte ? 1u : s == Size::Word ? 2u : 0u;
    }
    static bool cachable(Mc68040Mmu::CacheMode cm) {
        return cm == Mc68040Mmu::CacheMode::WriteThrough ||
               cm == Mc68040Mmu::CacheMode::Copyback;
    }

    // readMemory in the data space, for an operand inside one long word:
    // one translation, then a data cache hit taken here, else the general read
    template <Size S>
    static uint32_t readData(M68000& c, Address a) {
        constexpr unsigned bytes = static_cast<unsigned>(S);
        if (c.fixup_.armed || c.s_.addressErrorOnInstruction || (a & 3u) + bytes > 4u)
            return c.readMemory(a, S);
        c.s_.addressErrorRead = true;
        // a faulted instruction makes no more accesses
        if (c.s_.busError) return 0;
        const bool supervisor = c.supervisor();
        const unsigned fc = supervisor ? fc::kSupervisorData : fc::kUserData;
        const bool locked = c.locked040_;
        const Mc68040Mmu::Translation t = c.mmu040_->translate(
            a, supervisor,
            locked ? Mc68040Mmu::Access::ReadModifyWrite : Mc68040Mmu::Access::Read,
            Mc68040Mmu::Unit::Data);
        if (t.fault) {
            c.fault040_ = {};
            c.fault040_.atc = true;
            c.fault040_.locked = locked;
            c.fault040_.sizeCode = sizeCode(S);
            c.noteBusError(a, true, false, bytes, fc);
            return 0;
        }
        if ((c.effectiveCacr() & M68000::kCacr040DataEnable) != 0u && cachable(t.cacheMode)) {
            if (M68000::Cache040::Line* l = c.findLine(c.dcache40_, t.physical)) {
                // the counter counts half-lines read, as dataRead040 counts them
                const unsigned halves = ((t.physical & 8u) + bytes > 8u) ? 2u : 1u;
                c.dcache40_.counter = (c.dcache40_.counter + halves) & 3u;
                const uint32_t field =
                    l->data[(t.physical >> 2) & 3u] >> (8u * (4u - (t.physical & 3u) - bytes));
                if constexpr (S == Size::Long) return field;
                else return field & ((1u << (8u * bytes)) - 1u);
            }
        }
        uint32_t value = 0;
        if (!c.dataRead040(t.physical, bytes, t.cacheMode,
                           !c.exceptionProcessing040_ && !locked, value)) {
            c.fault040_ = {};
            c.fault040_.locked = locked;
            c.fault040_.sizeCode = sizeCode(S);
            c.noteBusError(a, true, false, bytes, fc);
            return 0;
        }
        return value;
    }

    // writeMemory in the data space, the same way; a copyback hit taken here
    template <Size S>
    static void writeData(M68000& c, Address a, uint32_t value) {
        constexpr unsigned bytes = static_cast<unsigned>(S);
        if (c.fixup_.armed || c.s_.addressErrorOnInstruction || (a & 3u) + bytes > 4u ||
            c.s_.busError || c.writeFaultPending040_) {
            c.writeMemory(a, S, value);
            return;
        }
        c.s_.addressErrorRead = false;
        const bool supervisor = c.supervisor();
        const unsigned fc = supervisor ? fc::kSupervisorData : fc::kUserData;
        const bool locked = c.locked040_;
        const Mc68040Mmu::Translation t = c.mmu040_->translate(
            a, supervisor,
            locked ? Mc68040Mmu::Access::ReadModifyWrite : Mc68040Mmu::Access::Write,
            Mc68040Mmu::Unit::Data);
        if (t.fault) {
            c.postWriteFault040(a, bytes, value, fc, locked, true);
            c.fault040_.misaligned = false;
            return;
        }
        const uint32_t part = S == Size::Long ? value : value & ((1u << (8u * bytes)) - 1u);
        if (t.cacheMode == Mc68040Mmu::CacheMode::Copyback &&
            (c.effectiveCacr() & M68000::kCacr040DataEnable) != 0u) {
            if (M68000::Cache040::Line* l = c.findLine(c.dcache40_, t.physical)) {
                // copyback: a hit sets D bits (4.3.1.2)
                c.dcache40_.counter = (c.dcache40_.counter + 1u) & 3u;
                const unsigned w = (t.physical >> 2) & 3u;
                const unsigned shift = 8u * (4u - (t.physical & 3u) - bytes);
                const uint32_t mask = (S == Size::Long ? ~0u : ((1u << (8u * bytes)) - 1u)) << shift;
                l->data[w] = (l->data[w] & ~mask) | ((part << shift) & mask);
                l->dirty[w] = true;
                return;
            }
        }
        if (!c.dataWrite040(t.physical, bytes, part, t.cacheMode,
                            !c.exceptionProcessing040_ && !locked))
            c.postWriteFault040(a, bytes, value, fc, locked, false);
    }

    // --- operands ---

    // (An)+ and -(An) through A7 keep the stack even
    template <Size S>
    static uint32_t step(unsigned reg) {
        return (S == Size::Byte && reg == 7u) ? 2u : static_cast<uint32_t>(S);
    }

    // a memory operand's address, as resolve forms it
    template <EaMode M, Size S>
    static Address address(M68000& c, unsigned reg) {
        auto& s = c.s_;
        if constexpr (M == EaMode::Indirect) {
            return s.a[reg];
        } else if constexpr (M == EaMode::PostIncrement) {
            const Address a = s.a[reg];
            s.a[reg] += step<S>(reg);
            return a;
        } else if constexpr (M == EaMode::PreDecrement) {
            s.a[reg] -= step<S>(reg);
            return s.a[reg];
        } else if constexpr (M == EaMode::Displacement) {
            const int16_t d = static_cast<int16_t>(c.fetchWord());
            return s.a[reg] + static_cast<uint32_t>(static_cast<int32_t>(d));
        } else if constexpr (M == EaMode::AbsoluteShort) {
            return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(c.fetchWord())));
        } else if constexpr (M == EaMode::AbsoluteLong) {
            return c.fetchLong();
        } else {
            static_assert(M == EaMode::PcDisplacement);
            // base: the extension word's address
            const Address base = s.pc;
            const int16_t d = static_cast<int16_t>(c.fetchWord());
            return base + static_cast<uint32_t>(static_cast<int32_t>(d));
        }
    }

    // resolve, then readOperand
    template <EaMode M, Size S>
    static uint32_t read(M68000& c, unsigned reg) {
        if constexpr (M == EaMode::DataRegister) {
            return M68000::truncate(c.s_.d[reg], S);
        } else if constexpr (M == EaMode::AddressRegister) {
            return M68000::truncate(c.s_.a[reg], S);
        } else if constexpr (M == EaMode::Immediate) {
            // byte immediates fill a word's low half
            if constexpr (S == Size::Long) return c.fetchLong();
            else return M68000::truncate(c.fetchWord(), S);
        } else {
            const Address a = address<M, S>(c, reg);
            return readData<S>(c, a);
        }
    }

    // resolve, then writeOperand
    template <EaMode M, Size S>
    static void write(M68000& c, unsigned reg, uint32_t value) {
        if constexpr (M == EaMode::DataRegister) {
            // byte and word writes keep the rest
            constexpr uint32_t keep = S == Size::Long ? 0u
                                    : S == Size::Word ? 0xFFFF0000u : 0xFFFFFF00u;
            c.s_.d[reg] = (c.s_.d[reg] & keep) | M68000::truncate(value, S);
        } else if constexpr (M == EaMode::AddressRegister) {
            // address registers: full width, sign-extended
            c.s_.a[reg] = static_cast<uint32_t>(M68000::signExtend(value, S));
        } else {
            const Address a = address<M, S>(c, reg);
            writeData<S>(c, a, value);
        }
    }

    // --- move and movea ---

    template <Size S, EaMode Src, EaMode Dst>
    static unsigned move(M68000& c, uint16_t opcode) {
        // source extension words come first
        const uint32_t value = read<Src, S>(c, opcode & 7u);
        if (c.faulted()) return 0;
        write<Dst, S>(c, (opcode >> 9) & 7u, value);
        // MOVEA leaves the flags
        if constexpr (Dst != EaMode::AddressRegister) c.setLogicalFlags(value, S);
        return M68000::moveTableCycles(S, Src, Dst);
    }

    // --- the table ---

    // the modes a handler is made for: every one without an index word
    static constexpr std::array<EaMode, 10> kSources = {
        EaMode::DataRegister, EaMode::AddressRegister, EaMode::Indirect,
        EaMode::PostIncrement, EaMode::PreDecrement, EaMode::Displacement,
        EaMode::AbsoluteShort, EaMode::AbsoluteLong, EaMode::PcDisplacement,
        EaMode::Immediate};
    static constexpr std::array<EaMode, 8> kDestinations = {
        EaMode::DataRegister, EaMode::AddressRegister, EaMode::Indirect,
        EaMode::PostIncrement, EaMode::PreDecrement, EaMode::Displacement,
        EaMode::AbsoluteShort, EaMode::AbsoluteLong};

    template <Size S, size_t I, size_t J>
    static void fillMove(Handler* table, unsigned line) {
        constexpr EaMode src = kSources[I];
        constexpr EaMode dst = kDestinations[J];
        // byte moves from or to an address register are left to the general path
        if constexpr (!(S == Size::Byte && (src == EaMode::AddressRegister ||
                                            dst == EaMode::AddressRegister))) {
            for (unsigned opcode = line << 12; opcode < ((line + 1u) << 12); ++opcode) {
                const EaMode s = decodeEaMode((opcode >> 3) & 7u, opcode & 7u);
                const EaMode d = decodeEaMode((opcode >> 6) & 7u, (opcode >> 9) & 7u);
                if (s == src && d == dst) table[opcode] = &move<S, src, dst>;
            }
        }
    }

    template <Size S, size_t... I>
    static void fillMoveSources(Handler* table, unsigned line, std::index_sequence<I...>) {
        (fillMoveDestinations<S, I>(table, line, std::make_index_sequence<kDestinations.size()>{}), ...);
    }
    template <Size S, size_t I, size_t... J>
    static void fillMoveDestinations(Handler* table, unsigned line, std::index_sequence<J...>) {
        (fillMove<S, I, J>(table, line), ...);
    }

    static Handler* build() {
        static Handler table[0x10000] = {};
        // MOVE lines: 1 byte, 3 word, 2 long
        fillMoveSources<Size::Byte>(table, 1, std::make_index_sequence<kSources.size()>{});
        fillMoveSources<Size::Word>(table, 3, std::make_index_sequence<kSources.size()>{});
        fillMoveSources<Size::Long>(table, 2, std::make_index_sequence<kSources.size()>{});
        return table;
    }
};

const M68000::FastHandler040* M68000::fastHandlers040() {
    static const FastHandler040* const table = Fast040::build();
    return table;
}

}  // namespace happymac
