// ppc_host_words.hpp - the PowerPC's register words as host code, for every core
// references: PowerPC Microprocessor Family: The Programming Environments (32-bit) ch. 8;
// Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2

#pragma once

#include "happymac/cpu/ppc/host_code.hpp"

#include "ppc601_internal.hpp"

namespace happymac {

// a load or store of an integer register, taken from its word
struct HostAccess {
    unsigned bytes = 0;
    bool store = false, isSigned = false, update = false, indexed = false;
};

inline bool hostAccess(uint32_t w, HostAccess& m) {
    using namespace ppc;
    const unsigned major = opcode(w);
    if (major >= 32 && major <= 45) {
        static constexpr uint8_t kBytes[] = {4, 1, 4, 1, 2, 2, 2};
        const unsigned kind = (major - 32) / 2;
        m = {kBytes[kind], kind == 2 || kind == 3 || kind == 6, kind == 5, (major & 1) != 0, false};
        return true;
    }
    if (major != 31) return false;
    switch (xo10(w)) {
    case 23: case 55: m = {4, false, false}; break;
    case 87: case 119: m = {1, false, false}; break;
    case 279: case 311: m = {2, false, false}; break;
    case 343: case 375: m = {2, false, true}; break;
    case 151: case 183: m = {4, true, false}; break;
    case 215: case 247: m = {1, true, false}; break;
    case 407: case 439: m = {2, true, false}; break;
    default: return false;
    }
    m.indexed = true;
    m.update = (xo10(w) & 32) != 0;
    return true;
}

// each kind's place among the shared routines
inline unsigned hostAccessOf(unsigned bytes, bool store, bool isSigned) {
    return (store ? 4 : 0) + (bytes == 4 ? 0 : bytes == 1 ? 1 : isSigned ? 3 : 2);
}

// Core: r_, cr_ and xer_, and shared_ with the routines for conditions and carries
template <class Core>
struct HostWords {
    HostEmitter e;
    Core& c;
    int held = -1;  // the guest register rax holds
    static constexpr uint8_t kCarryBit = 29;  // xer[ca]

    // rbx points at r_, which makes a register's offset one byte
    template <class T> HostAddress field(const T& f) const {
        return {kRbx, int32_t(reinterpret_cast<const uint8_t*>(&f) - reinterpret_cast<const uint8_t*>(c.r_.data()))};
    }
    HostAddress gpr(unsigned n) const { return {kRbx, int32_t(4 * n)}; }

    void loadRax(unsigned n) {
        if (held != int(n)) e.load(kRax, gpr(n));
        held = -1;  // about to change
    }
    void result(unsigned n) {
        e.store(kRax, gpr(n));
        held = int(n);
    }
    // a shared routine; r11 holds the word's place for one that may need it
    void callShared(const uint8_t* routine) {
        e.byte(0xE8);
        e.u32(0);
        HostEmitter::land(e.at, routine);
    }

    // --- conditions ---
    // the flags of a comparison, or of a result against zero, into a cr field; rax is kept
    void conditions(unsigned fieldNumber, uint8_t less) {
        callShared(c.shared_.conditions[less == HostEmitter::kLess ? 0 : less == HostEmitter::kBelow ? 1 : 2][fieldNumber]);
    }
    void carryFrom(uint8_t condition) { callShared(c.shared_.carry[condition == HostEmitter::kBelow]); }
    void writeConditions(unsigned fieldNumber, uint8_t less) {
        const unsigned shift = 28 - 4 * fieldNumber;
        e.set(kRcx, 4u << shift);
        e.set(kRdx, 8u << shift);
        e.registers(0x0F40u | less, kRcx, kRdx);  // cmov
        e.set(kRdx, 2u << shift);
        e.registers(0x0F40u | HostEmitter::kEqual, kRcx, kRdx);
        e.load(kRdx, field(c.xer_));  // so
        e.shift(5, kRdx, 31);
        if (shift) e.shift(4, kRdx, uint8_t(shift));
        e.registers(0x09, kRdx, kRcx);
        e.load(kRdx, field(c.cr_));
        e.withImmediate(4, kRdx, ~(15u << shift));
        e.registers(0x09, kRcx, kRdx);
        e.store(kRdx, field(c.cr_));
    }
    void record(uint32_t w) {
        if (!(w & 1)) return;
        e.registers(0x85, kRax, kRax);
        conditions(0, HostEmitter::kSign);
    }
    // xer[ca] from the host's flags, set where `condition` holds
    void writeCarry(uint8_t condition) {
        e.registers(0x0F90u | condition, 0, kRcx);  // setcc cl
        e.registers(0x0FB6, kRcx, kRcx);            // movzx ecx, cl
        e.shift(4, kRcx, kCarryBit);
        e.load(kRdx, field(c.xer_));
        e.withImmediate(4, kRdx, ~(1u << kCarryBit));
        e.registers(0x09, kRcx, kRdx);
        e.store(kRdx, field(c.xer_));
    }

    // a word that only computes, written out; false where it is not one of them
    bool registerWord(uint32_t w) {
        using namespace ppc;
        const unsigned d = rD(w), a = rA(w), b = rB(w), major = opcode(w);
        auto two = [&](unsigned x, uint8_t code, unsigned y) {  // rax = r[x] op r[y]
            loadRax(x);
            e.memory(code, kRax, gpr(y));
        };
        switch (major) {
        case 7:  // mulli
            e.memory(0x69, kRax, gpr(a));
            e.u32(uint32_t(simm(w)));
            result(d);
            return true;
        case 8:  // subfic: no borrow is a carry
            e.set(kRax, uint32_t(simm(w)));
            e.memory(0x2B, kRax, gpr(a));
            result(d);
            carryFrom(HostEmitter::kNotBelow);
            return true;
        case 12: case 13:  // addic, addic.
            loadRax(a);
            e.withImmediate(0, kRax, uint32_t(simm(w)));
            e.store(kRax, gpr(d));  // moves leave the flags
            held = int(d);
            carryFrom(HostEmitter::kBelow);
            if (major == 13) record(1);
            return true;
        case 14: case 15: {  // addi, addis
            const uint32_t v = major == 14 ? uint32_t(simm(w)) : uimm(w) << 16;
            if (a) {
                loadRax(a);
                if (v) e.withImmediate(0, kRax, v);
            } else {
                e.set(kRax, v);
            }
            result(d);
            return true;
        }
        case 10: case 11:  // cmpli, cmpi
            if (w & (1u << 21)) return false;
            if (held != int(a)) e.load(kRax, gpr(a));
            held = int(a);
            e.withImmediate(7, kRax, major == 10 ? uimm(w) : uint32_t(simm(w)));
            conditions(crfD(w), major == 10 ? HostEmitter::kBelow : HostEmitter::kLess);
            return true;
        case 20: {  // rlwimi
            const uint32_t m = mask(mb(w), me(w));
            loadRax(d);
            if (b) e.shift(0, kRax, uint8_t(b));
            e.withImmediate(4, kRax, m);
            e.load(kRcx, gpr(a));
            e.withImmediate(4, kRcx, ~m);
            e.registers(0x09, kRcx, kRax);
            result(a);
            record(w);
            return true;
        }
        case 21: {  // rlwinm
            const uint32_t m = mask(mb(w), me(w));
            loadRax(d);
            if (b) e.shift(0, kRax, uint8_t(b));
            if (m != ~0u) e.withImmediate(4, kRax, m);
            result(a);
            record(w);
            return true;
        }
        case 24: case 25: case 26: case 27: case 28: case 29: {
            const uint32_t v = (major & 1) ? uimm(w) << 16 : uimm(w);
            loadRax(d);
            if (v || major >= 28) e.withImmediate(major >= 28 ? 4 : major >= 26 ? 6 : 1, kRax, v);
            result(a);
            if (major >= 28) record(1);
            return true;
        }
        case 31:
            switch (xo10(w)) {
            case 266: two(a, 0x03, b); result(d); return record(w), true;
            case 40: two(b, 0x2B, a); result(d); return record(w), true;
            case 104:  // neg
                loadRax(a);
                e.registers(0xF7, 3, kRax);
                result(d);
                return record(w), true;
            case 28: two(d, 0x23, b); result(a); return record(w), true;
            case 60:  // andc
                e.load(kRcx, gpr(b));
                e.registers(0xF7, 2, kRcx);
                loadRax(d);
                e.registers(0x21, kRcx, kRax);
                result(a);
                return record(w), true;
            case 444:
                loadRax(d);
                if (d != b) e.memory(0x0B, kRax, gpr(b));
                result(a);
                return record(w), true;
            case 316: two(d, 0x33, b); result(a); return record(w), true;
            case 124:  // nor
                two(d, 0x0B, b);
                e.registers(0xF7, 2, kRax);
                result(a);
                return record(w), true;
            case 954: case 922:  // extsb, extsh
                loadRax(d);
                e.registers(xo10(w) == 954 ? 0x0FBE : 0x0FBF, kRax, kRax);
                result(a);
                return record(w), true;
            case 24: case 536:  // slw, srw: six bits of the count, over 64
                e.load(kRcx, gpr(b));
                e.load(kRax, gpr(d));
                e.registers(0xD3, xo10(w) == 24 ? 4 : 5, kRax, 8);
                result(a);
                return record(w), true;
            case 0: case 32:
                if (w & (1u << 21)) return false;
                if (held != int(a)) e.load(kRax, gpr(a));
                held = int(a);
                e.memory(0x3B, kRax, gpr(b));
                return conditions(crfD(w), xo10(w) == 0 ? HostEmitter::kLess : HostEmitter::kBelow), true;
            case 19:  // mfcr
                e.load(kRax, field(c.cr_));
                result(d);
                return true;
            default: return false;
            }
        default: return false;
        }
    }
};

}  // namespace happymac
