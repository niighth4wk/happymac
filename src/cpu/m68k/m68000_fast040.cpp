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
            return c.readMemory(a, S, c.dataSpace());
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
            c.writeMemory(a, S, value, c.dataSpace());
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
        } else if constexpr (M == EaMode::Indexed) {
            return c.resolve(6u, reg, S).address;
        } else if constexpr (M == EaMode::PcIndexed) {
            return c.resolve(7u, 3u, S).address;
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
        if constexpr (Dst != EaMode::AddressRegister) logicFlags<S>(c, value);
        return kDone;
    }

    // --- the condition codes ---

    // the time is the pipeline's; a handler says only that it finished
    static constexpr unsigned kDone = 4;
    static constexpr unsigned kTop = 31;   // a value's sign, once moved to the top

    template <Size S> static uint32_t toTop(uint32_t v) {
        return v << (32u - 8u * static_cast<unsigned>(S));
    }
    // N and Z from the result, V and C clear, X kept
    template <Size S> static void logicFlags(M68000& c, uint32_t value) {
        const uint32_t v = toTop<S>(value);
        c.s_.sr = static_cast<uint16_t>((c.s_.sr & ~0x0Fu) | ((v >> kTop) << 3) | ((v == 0u ? 1u : 0u) << 2));
    }
    // the operation, its flags as applyAlu sets them, and its result
    template <M68000::AluOp Op, Size S>
    static uint32_t alu(M68000& c, uint32_t src, uint32_t dst) {
        using A = M68000::AluOp;
        if constexpr (Op == A::Or || Op == A::And || Op == A::Eor) {
            const uint32_t r = Op == A::Or ? dst | src : Op == A::And ? dst & src : dst ^ src;
            logicFlags<S>(c, r);
            return r;
        } else {
            const uint32_t a = toTop<S>(src), b = toTop<S>(dst);
            const uint32_t r = Op == A::Add ? b + a : b - a;
            const uint32_t carry = Op == A::Add ? (r < a ? 1u : 0u) : (b < a ? 1u : 0u);
            const uint32_t overflow =
                (Op == A::Add ? (a ^ r) & (b ^ r) : (b ^ a) & (b ^ r)) >> kTop;
            constexpr uint32_t cleared = Op == A::Cmp ? 0x0Fu : 0x1Fu;
            c.s_.sr = static_cast<uint16_t>((c.s_.sr & ~cleared) | (Op == A::Cmp ? 0u : carry << 4) |
                                            ((r >> kTop) << 3) | ((r == 0u ? 1u : 0u) << 2) |
                                            (overflow << 1) | carry);
            return Op == A::Add ? dst + src : dst - src;
        }
    }

    // --- arithmetic and logic ---

    template <M68000::AluOp Op, Size S, EaMode M>
    static unsigned toRegister(M68000& c, uint16_t opcode) {
        const uint32_t value = read<M, S>(c, opcode & 7u);
        if (c.faulted()) return 0;
        uint32_t& d = c.s_.d[(opcode >> 9) & 7u];
        const uint32_t result = alu<Op, S>(c, value, d);
        if constexpr (Op != M68000::AluOp::Cmp) d = merge<S>(d, result);
        return kDone;
    }
    // read, changed and written back; the operand's address formed once
    template <M68000::AluOp Op, Size S, EaMode M>
    static unsigned change(M68000& c, unsigned reg, uint32_t by) {
        if constexpr (M == EaMode::DataRegister) {
            if (c.faulted()) return 0;
            uint32_t& d = c.s_.d[reg];
            const uint32_t result = alu<Op, S>(c, by, d);
            if constexpr (Op != M68000::AluOp::Cmp) d = merge<S>(d, result);
        } else {
            const Address a = address<M, S>(c, reg);
            const uint32_t value = readData<S>(c, a);
            if (c.faulted()) return 0;
            const uint32_t result = alu<Op, S>(c, by, value);
            if constexpr (Op != M68000::AluOp::Cmp) {
                writeData<S>(c, a, result);
                if (c.faulted()) return 0;
            }
        }
        return kDone;
    }
    template <M68000::AluOp Op, Size S, EaMode M>
    static unsigned fromRegister(M68000& c, uint16_t opcode) {
        return change<Op, S, M>(c, opcode & 7u, c.s_.d[(opcode >> 9) & 7u]);
    }
    template <M68000::AluOp Op, Size S, EaMode M>
    static unsigned immediate(M68000& c, uint16_t opcode) {
        const uint32_t by = S == Size::Long ? c.fetchLong() : M68000::truncate(c.fetchWord(), S);
        return change<Op, S, M>(c, opcode & 7u, by);
    }
    template <M68000::AluOp Op, Size S, EaMode M>
    static unsigned quick(M68000& c, uint16_t opcode) {
        const uint32_t field = (opcode >> 9) & 7u;
        const uint32_t by = field == 0u ? 8u : field;   // zero encodes eight
        if constexpr (M == EaMode::AddressRegister) {
            uint32_t& a = c.s_.a[opcode & 7u];
            a = Op == M68000::AluOp::Sub ? a - by : a + by;
            return kDone;
        } else {
            return change<Op, S, M>(c, opcode & 7u, by);
        }
    }
    // ADDA, SUBA and CMPA: the whole register, the source sign extended
    template <M68000::AluOp Op, Size S, EaMode M>
    static unsigned toAddress(M68000& c, uint16_t opcode) {
        const uint32_t value = static_cast<uint32_t>(M68000::signExtend(read<M, S>(c, opcode & 7u), S));
        if (c.faulted()) return 0;
        uint32_t& a = c.s_.a[(opcode >> 9) & 7u];
        if constexpr (Op == M68000::AluOp::Cmp) alu<Op, Size::Long>(c, value, a);
        else a = Op == M68000::AluOp::Add ? a + value : a - value;
        return kDone;
    }
    template <Size S> static uint32_t merge(uint32_t old, uint32_t value) {
        if constexpr (S == Size::Long) return value;
        else return (old & ~((1u << (8u * unsigned(S))) - 1u)) | M68000::truncate(value, S);
    }

    // --- one operand ---

    template <Size S, EaMode M>
    static unsigned test(M68000& c, uint16_t opcode) {
        const uint32_t value = read<M, S>(c, opcode & 7u);
        if (c.faulted()) return 0;
        logicFlags<S>(c, value);
        return kDone;
    }
    template <Size S, EaMode M>
    static unsigned clear(M68000& c, uint16_t opcode) {
        write<M, S>(c, opcode & 7u, 0u);
        logicFlags<S>(c, 0u);
        return c.faulted() ? 0u : kDone;
    }
    static unsigned moveq(M68000& c, uint16_t opcode) {
        const uint32_t value = static_cast<uint32_t>(int32_t(int8_t(opcode & 0xFFu)));
        c.s_.d[(opcode >> 9) & 7u] = value;
        logicFlags<Size::Long>(c, value);
        return kDone;
    }
    static unsigned swap(M68000& c, uint16_t opcode) {
        uint32_t& d = c.s_.d[opcode & 7u];
        d = (d >> 16) | (d << 16);
        logicFlags<Size::Long>(c, d);
        return kDone;
    }
    template <Size From, Size To>
    static unsigned extend(M68000& c, uint16_t opcode) {
        uint32_t& d = c.s_.d[opcode & 7u];
        d = merge<To>(d, uint32_t(M68000::signExtend(d, From)));
        logicFlags<To>(c, d);
        return kDone;
    }

    // --- addresses and flow ---

    template <EaMode M> static unsigned lea(M68000& c, uint16_t opcode) {
        const Address a = address<M, Size::Long>(c, opcode & 7u);
        c.s_.a[(opcode >> 9) & 7u] = a;
        return kDone;
    }
    static void push(M68000& c, uint32_t value) {
        c.s_.a[7] -= 4u;
        writeData<Size::Long>(c, c.s_.a[7], value);
    }
    static uint32_t pop(M68000& c) {
        const uint32_t value = readData<Size::Long>(c, c.s_.a[7]);
        c.s_.a[7] += 4u;
        return value;
    }
    template <EaMode M> static unsigned pea(M68000& c, uint16_t opcode) {
        const Address a = address<M, Size::Long>(c, opcode & 7u);
        push(c, a);
        return c.faulted() ? 0u : kDone;
    }
    template <EaMode M> static unsigned jmp(M68000& c, uint16_t opcode) {
        c.jumpTo(address<M, Size::Long>(c, opcode & 7u));
        return kDone;
    }
    template <EaMode M> static unsigned jsr(M68000& c, uint16_t opcode) {
        const Address a = address<M, Size::Long>(c, opcode & 7u);
        push(c, c.s_.pc);
        if (c.faulted()) return 0;
        c.jumpTo(a);
        return kDone;
    }
    static unsigned rts(M68000& c, uint16_t) {
        const uint32_t pc = pop(c);
        if (c.faulted()) return 0;
        c.jumpTo(pc);
        return kDone;
    }
    static unsigned link(M68000& c, uint16_t opcode) {
        const int16_t d = static_cast<int16_t>(c.fetchWord());
        if (c.faulted()) return 0;
        auto& s = c.s_;
        push(c, s.a[opcode & 7u]);
        if (c.faulted()) return 0;
        s.a[opcode & 7u] = s.a[7];
        s.a[7] += static_cast<uint32_t>(int32_t(d));
        return kDone;
    }
    static unsigned unlk(M68000& c, uint16_t opcode) {
        auto& s = c.s_;
        s.a[7] = s.a[opcode & 7u];
        const uint32_t v = pop(c);
        if (c.faulted()) return 0;
        s.a[opcode & 7u] = v;
        return kDone;
    }
    // Bcc, BRA and BSR with a byte or a word displacement
    template <unsigned C, bool Word>
    static unsigned branch(M68000& c, uint16_t opcode) {
        const Address base = c.s_.pc;
        int32_t d = static_cast<int8_t>(opcode & 0xFFu);
        if constexpr (Word) {
            d = static_cast<int16_t>(c.fetchWord());
            if (c.faulted()) return 0;
        }
        const Address target = base + static_cast<uint32_t>(d);
        if constexpr (C == 1u) {
            push(c, c.s_.pc);
            if (c.faulted()) return 0;
        }
        if (C < 2u || c.testCondition(C)) {
            c.jumpTo(target);
        } else if ((d & 1) != 0 && !c.s_.addressError) {
            // an odd untaken branch still faults (8.2.2)
            c.s_.addressError = true;
            c.s_.addressErrorAddress = target;
        }
        return kDone;
    }

    // --- the general handlers an opcode goes straight to ---

    template <unsigned (M68000::*F)(uint16_t)>
    static unsigned general(M68000& c, uint16_t opcode) { return (c.*F)(opcode); }
    template <unsigned (M68000::*F)(uint16_t, bool), bool B>
    static unsigned general(M68000& c, uint16_t opcode) { return (c.*F)(opcode, B); }

    // --- the table ---

    static constexpr std::array<EaMode, 12> kSources = {
        EaMode::DataRegister, EaMode::AddressRegister, EaMode::Indirect,
        EaMode::PostIncrement, EaMode::PreDecrement, EaMode::Displacement,
        EaMode::AbsoluteShort, EaMode::AbsoluteLong, EaMode::PcDisplacement,
        EaMode::Immediate, EaMode::Indexed, EaMode::PcIndexed};
    static constexpr std::array<EaMode, 9> kDestinations = {
        EaMode::DataRegister, EaMode::AddressRegister, EaMode::Indirect,
        EaMode::PostIncrement, EaMode::PreDecrement, EaMode::Displacement,
        EaMode::AbsoluteShort, EaMode::AbsoluteLong, EaMode::Indexed};
    static constexpr std::array<Size, 3> kSizes = {Size::Byte, Size::Word, Size::Long};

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

    static constexpr bool isMemory(EaMode m) { return isMemoryMode(m); }
    static constexpr bool isControl(EaMode m) {
        return isMemoryMode(m) && m != EaMode::PostIncrement && m != EaMode::PreDecrement;
    }
    static constexpr bool isAlterable(EaMode m) {
        return m != EaMode::PcDisplacement && m != EaMode::PcIndexed && m != EaMode::Immediate;
    }

    // every opcode of a mask and match whose operand field is M
    static void put(Handler* table, unsigned mask, unsigned match, EaMode m, Handler h) {
        for (unsigned opcode = 0; opcode < 0x10000u; ++opcode)
            if ((opcode & mask) == match && decodeEaMode((opcode >> 3) & 7u, opcode & 7u) == m)
                table[opcode] = h;
    }

    // line, opmode and mode of the two-operand group (M68000PRM)
    template <M68000::AluOp Op, Size S, EaMode M>
    static void fillAlu(Handler* t, unsigned line, unsigned immediateLine) {
        using A = M68000::AluOp;
        constexpr unsigned field = S == Size::Byte ? 0u : S == Size::Word ? 1u : 2u;
        constexpr bool addresses = M == EaMode::AddressRegister;
        if constexpr (Op != A::Eor && !(addresses && (S == Size::Byte || Op == A::And || Op == A::Or)))
            put(t, 0xF1C0u, (line << 12) | (field << 6), M, &toRegister<Op, S, M>);
        // the register forms are other instructions, except EOR's
        if constexpr (Op != A::Cmp && isAlterable(M) && (isMemory(M) || (Op == A::Eor && !addresses)))
            put(t, 0xF1C0u, (line << 12) | 0x0100u | (field << 6), M, &fromRegister<Op, S, M>);
        if constexpr ((Op == A::Add || Op == A::Sub || Op == A::Cmp) && S != Size::Byte)
            put(t, 0xF1C0u, (line << 12) | (S == Size::Word ? 0x00C0u : 0x01C0u), M, &toAddress<Op, S, M>);
        if constexpr (isAlterable(M) && !addresses)
            put(t, 0xFFC0u, (immediateLine << 9) | (field << 6), M, &immediate<Op, S, M>);
        if constexpr ((Op == A::Add || Op == A::Sub) && isAlterable(M) && !(addresses && S == Size::Byte))
            put(t, 0xF1C0u, 0x5000u | (Op == A::Sub ? 0x0100u : 0u) | (field << 6), M, &quick<Op, S, M>);
    }
    template <Size S, EaMode M> static void fillOperand(Handler* t) {
        using A = M68000::AluOp;
        constexpr unsigned field = S == Size::Byte ? 0u : S == Size::Word ? 1u : 2u;
        fillAlu<A::Or, S, M>(t, 0x8, 0);
        fillAlu<A::And, S, M>(t, 0xC, 1);
        fillAlu<A::Sub, S, M>(t, 0x9, 2);
        fillAlu<A::Add, S, M>(t, 0xD, 3);
        fillAlu<A::Eor, S, M>(t, 0xB, 5);
        fillAlu<A::Cmp, S, M>(t, 0xB, 6);
        if constexpr (!(M == EaMode::AddressRegister && S == Size::Byte))
            put(t, 0xFFC0u, 0x4A00u | (field << 6), M, &test<S, M>);
        if constexpr (isAlterable(M) && M != EaMode::AddressRegister)
            put(t, 0xFFC0u, 0x4200u | (field << 6), M, &clear<S, M>);
    }
    template <EaMode M> static void fillMode(Handler* t) {
        fillOperand<Size::Byte, M>(t);
        fillOperand<Size::Word, M>(t);
        fillOperand<Size::Long, M>(t);
        if constexpr (isControl(M)) {
            put(t, 0xF1C0u, 0x41C0u, M, &lea<M>);
            put(t, 0xFFC0u, 0x4840u, M, &pea<M>);
            put(t, 0xFFC0u, 0x4E80u, M, &jsr<M>);
            put(t, 0xFFC0u, 0x4EC0u, M, &jmp<M>);
        }
        // MOVEM's register modes are EXT
        if constexpr (isMemory(M)) put(t, 0xFB80u, 0x4880u, M, &general<&M68000::executeMovem>);
        if constexpr (M != EaMode::AddressRegister) {
            put(t, 0xFF00u, 0x0800u, M, &general<&M68000::executeBitOperation, false>);
            put(t, 0xF100u, 0x0100u, M, &general<&M68000::executeBitOperation, true>);
        }
        put(t, 0xF1C0u, 0xC0C0u, M, &general<&M68000::executeMultiply, false>);
        put(t, 0xF1C0u, 0xC1C0u, M, &general<&M68000::executeMultiply, true>);
    }
    template <size_t... I> static void fillModes(Handler* t, std::index_sequence<I...>) {
        (fillMode<kSources[I]>(t), ...);
    }
    template <size_t... C> static void fillBranches(Handler* t, std::index_sequence<C...>) {
        (fillBranch<unsigned(C)>(t), ...);
    }
    template <unsigned C> static void fillBranch(Handler* t) {
        const unsigned line = 0x6000u | (C << 8);
        t[line] = &branch<C, true>;
        // $FF: a long displacement, the general handler's
        for (unsigned d = 1; d < 0xFFu; ++d) t[line | d] = &branch<C, false>;
        t[line | 0xFFu] = &general<&M68000::executeBranch>;
    }
    static void fillRest(Handler* t) {
        for (unsigned opcode = 0x5000u; opcode < 0x6000u; ++opcode)
            if (((opcode >> 6) & 3u) == 3u) t[opcode] = &general<&M68000::executeDbccScc>;
        for (unsigned opcode = 0x7000u; opcode < 0x8000u; ++opcode)
            if ((opcode & 0x0100u) == 0u) t[opcode] = &moveq;
        for (unsigned opcode = 0xE000u; opcode < 0xF000u; ++opcode)
            t[opcode] = (opcode & 0xF8C0u) == 0xE8C0u ? &general<&M68000::executeBitField>
                                                      : &general<&M68000::executeShift>;
        for (unsigned reg = 0; reg < 8; ++reg) {
            t[0x4840u | reg] = &swap;
            t[0x4880u | reg] = &extend<Size::Byte, Size::Word>;
            t[0x48C0u | reg] = &extend<Size::Word, Size::Long>;
            t[0x49C0u | reg] = &extend<Size::Byte, Size::Long>;
            t[0x4E50u | reg] = &link;
            t[0x4E58u | reg] = &unlk;
        }
        t[0x4E75u] = &rts;
        t[0x4E73u] = &general<&M68000::executeLineFour>;
    }

    static Handler* build() {
        static Handler table[0x10000] = {};
        // MOVE lines: 1 byte, 3 word, 2 long
        fillMoveSources<Size::Byte>(table, 1, std::make_index_sequence<kSources.size()>{});
        fillMoveSources<Size::Word>(table, 3, std::make_index_sequence<kSources.size()>{});
        fillMoveSources<Size::Long>(table, 2, std::make_index_sequence<kSources.size()>{});
        fillModes(table, std::make_index_sequence<kSources.size()>{});
        fillBranches(table, std::make_index_sequence<16>{});
        fillRest(table);
        return table;
    }
};

// the 68040's data space accesses from the general handlers
uint32_t M68000::readData040(Address a, Size size) {
    return size == Size::Long ? Fast040::readData<Size::Long>(*this, a)
         : size == Size::Word ? Fast040::readData<Size::Word>(*this, a)
                              : Fast040::readData<Size::Byte>(*this, a);
}
void M68000::writeData040(Address a, Size size, uint32_t value) {
    if (size == Size::Long) Fast040::writeData<Size::Long>(*this, a, value);
    else if (size == Size::Word) Fast040::writeData<Size::Word>(*this, a, value);
    else Fast040::writeData<Size::Byte>(*this, a, value);
}

const M68000::FastHandler040* M68000::fastHandlers040() {
    static const FastHandler040* const table = Fast040::build();
    return table;
}

}  // namespace happymac
