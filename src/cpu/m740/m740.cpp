// m740.cpp - the mitsubishi melps 740 core
// references: Series 740 User's Manual (Software), 1989; M50753 data sheet

#include "happymac/cpu/m740/m740.hpp"

#include <cstdio>

namespace happymac {

namespace {

// Vectors, M50753 data sheet Table 1 ("Interrupt vector address and
// priority"): RESET $FFFE, INT1 $FFFC, timer X $FFFA, timer 1 or A-D $FFF8,
// timer 2 or serial I/O $FFF6, INT2 (BRK) $FFF4. Low byte first.
constexpr uint16_t kResetVector = 0xFFFE;
// "The address of the interrupt vector of the BRK instruction is the same as
// that of the lowest priority interrupt" (data sheet, Break flag).
constexpr uint16_t kBreakVector = 0xFFF4;
// JSR \$hhll: "(PCL) <- ll, and (PCH) <- FF" (Appendix 2).
constexpr uint16_t kSpecialPage = 0xFF00;

}  // namespace

void M740::reset() {
    // reset sets I; the three stack cycles write nothing
    r_.ps = static_cast<uint8_t>(r_.ps | kI);
    r_.s = static_cast<uint8_t>(r_.s - 3);
    r_.pc = static_cast<uint16_t>(read(kResetVector) |
                                  (read(kResetVector + 1) << 8));
    waiting_ = stopped_ = halted_ = false;
}

unsigned M740::takeInterrupt(uint16_t vector) {
    // push pc high, pc low, then ps with B clear (2.5)
    bus_.acceptInterrupt(vector);
    push(static_cast<uint8_t>(r_.pc >> 8));
    push(static_cast<uint8_t>(r_.pc));
    setFlag(kB, false);
    push(r_.ps);
    setFlag(kI, true);
    r_.pc = static_cast<uint16_t>(read(vector) | (read(vector + 1) << 8));
    waiting_ = stopped_ = false;
    // interrupt entry charged as BRK, 7 cycles
    return 7;
}

unsigned M740::step() {
    if (halted_) return 1;
    // "An interrupt is accepted when the interrupt enable bit and the
    // interrupt request bit are both '1' and the interrupt inhibit flag is
    // '0'" (data sheet, INTERRUPT).
    if (!flag(kI)) {
        if (const uint16_t vector = bus_.pendingInterrupt())
            return takeInterrupt(vector);
    }
    // WIT and STP: phi is stopped until an interrupt is accepted.
    if (waiting_ || stopped_) return 1;
    const uint16_t at = r_.pc;
    if (hook_) hook_(at);
    const uint8_t op = fetch();
    const unsigned cycles = execute(op);
    if (halted_) haltAddress_ = at;
    ++instructions_;
    return cycles;
}

uint8_t M740::adc(uint8_t a, uint8_t m) {
    const unsigned c = flag(kC) ? 1u : 0u;
    const unsigned binary = unsigned(a) + m + c;
    // V: "V is 1 when code bit or bit 7 is changed caused by the operation
    // results that exceed +127 or |-128|" (ADC page).
    setFlag(kV, ((a ^ binary) & (m ^ binary) & 0x80u) != 0);
    uint8_t result;
    if (flag(kD)) {
        // decimal mode corrects; N, V, Z are not to be relied on (4.3)
        unsigned lo = (a & 0x0Fu) + (m & 0x0Fu) + c;
        if (lo > 9) lo += 6;
        unsigned hi = (a >> 4) + (m >> 4) + (lo > 0x0F ? 1u : 0u);
        if (hi > 9) hi += 6;
        setFlag(kC, hi > 0x0F);
        result = static_cast<uint8_t>((hi << 4) | (lo & 0x0Fu));
    } else {
        setFlag(kC, binary > 0xFF);
        result = static_cast<uint8_t>(binary);
    }
    setNz(result);
    return result;
}

uint8_t M740::sbc(uint8_t a, uint8_t m) {
    const unsigned borrow = flag(kC) ? 0u : 1u;
    const int binary = int(a) - int(m) - int(borrow);
    setFlag(kV, ((a ^ m) & (a ^ unsigned(binary)) & 0x80u) != 0);
    // C is the inverted borrow: SBC is "(A) <- (A) - (M) - not C" (Appendix 2).
    setFlag(kC, binary >= 0);
    uint8_t result;
    if (flag(kD)) {
        int lo = int(a & 0x0F) - int(m & 0x0F) - int(borrow);
        int hi = int(a >> 4) - int(m >> 4);
        if (lo < 0) { lo -= 6; --hi; }
        if (hi < 0) hi -= 6;
        result = static_cast<uint8_t>(((hi & 0x0F) << 4) | (lo & 0x0F));
    } else {
        result = static_cast<uint8_t>(binary);
    }
    setNz(result);
    return result;
}

void M740::compare(uint8_t reg, uint8_t m) {
    const unsigned diff = unsigned(reg) - m;
    setFlag(kC, reg >= m);
    setNz(static_cast<uint8_t>(diff));
}

unsigned M740::branch(bool taken, int8_t offset) {
    // Appendix 2 note 4: "The cycle number is increased by 2 when a branch is
    // occurred."
    if (!taken) return 0;
    r_.pc = static_cast<uint16_t>(r_.pc + offset);
    return 2;
}

unsigned M740::undefined(uint8_t op) {
    halted_ = true;
    haltOpcode_ = op;
    return 2;
}

unsigned M740::execute(uint8_t op) {
    // Effective addresses, fetched as the instruction's bytes are consumed.
    auto zp = [&] { return static_cast<uint16_t>(fetch()); };
    auto zpx = [&] { return static_cast<uint16_t>(uint8_t(fetch() + r_.x)); };
    auto zpy = [&] { return static_cast<uint16_t>(uint8_t(fetch() + r_.y)); };
    auto abs = [&] { return fetch16(); };
    auto absx = [&] { return static_cast<uint16_t>(fetch16() + r_.x); };
    auto absy = [&] { return static_cast<uint16_t>(fetch16() + r_.y); };
    auto indx = [&] { return read16Zero(static_cast<uint8_t>(fetch() + r_.x)); };
    auto indy = [&] {
        return static_cast<uint16_t>(read16Zero(fetch()) + r_.y);
    };

    // T = 1: M(X), a zero-page byte, replaces A; more cycles (appendix 2)
    const bool t = flag(kT);
    auto mx = [&] { return static_cast<uint16_t>(r_.x); };
    enum class Alu { Or, And, Eor, Adc, Sbc };
    auto alu = [&](Alu kind, uint8_t m, unsigned cycles) {
        uint8_t dst = t ? read(mx()) : r_.a;
        switch (kind) {
            case Alu::Or:  dst = static_cast<uint8_t>(dst | m); setNz(dst); break;
            case Alu::And: dst = static_cast<uint8_t>(dst & m); setNz(dst); break;
            case Alu::Eor: dst = static_cast<uint8_t>(dst ^ m); setNz(dst); break;
            case Alu::Adc: dst = adc(dst, m); break;
            case Alu::Sbc: dst = sbc(dst, m); break;
        }
        if (t) write(mx(), dst); else r_.a = dst;
        return cycles + (t ? 3u : 0u);
    };
    auto lda = [&](uint8_t m, unsigned cycles) {
        if (t) write(mx(), m); else r_.a = m;
        setNz(m);
        return cycles + (t ? 2u : 0u);
    };
    auto cmp = [&](uint8_t m, unsigned cycles) {
        compare(t ? read(mx()) : r_.a, m);
        return cycles + (t ? 1u : 0u);
    };
    // Read-modify-write on memory.
    auto rmw = [&](uint16_t a, uint8_t (*f)(M740&, uint8_t), unsigned cycles) {
        write(a, f(*this, read(a)));
        return cycles;
    };
    static constexpr auto asl = +[](M740& c, uint8_t v) {
        c.setFlag(kC, (v & 0x80u) != 0);
        const uint8_t r = static_cast<uint8_t>(v << 1);
        c.setNz(r);
        return r;
    };
    static constexpr auto lsr = +[](M740& c, uint8_t v) {
        c.setFlag(kC, (v & 1u) != 0);
        const uint8_t r = static_cast<uint8_t>(v >> 1);
        c.setNz(r);
        return r;
    };
    static constexpr auto rol = +[](M740& c, uint8_t v) {
        const uint8_t r = static_cast<uint8_t>((v << 1) | (c.flag(kC) ? 1u : 0u));
        c.setFlag(kC, (v & 0x80u) != 0);
        c.setNz(r);
        return r;
    };
    static constexpr auto ror = +[](M740& c, uint8_t v) {
        const uint8_t r = static_cast<uint8_t>((v >> 1) | (c.flag(kC) ? 0x80u : 0u));
        c.setFlag(kC, (v & 1u) != 0);
        c.setNz(r);
        return r;
    };
    static constexpr auto inc = +[](M740& c, uint8_t v) {
        const uint8_t r = static_cast<uint8_t>(v + 1);
        c.setNz(r);
        return r;
    };
    static constexpr auto dec = +[](M740& c, uint8_t v) {
        const uint8_t r = static_cast<uint8_t>(v - 1);
        c.setNz(r);
        return r;
    };
    auto rel = [&] { return static_cast<int8_t>(fetch()); };

    // bit instructions: columns 3, 7, b, f (appendix 2)
    const unsigned low = op & 0x0Fu;
    if (low == 0x3 || low == 0x7 || low == 0xB || low == 0xF) {
        const unsigned bit = op >> 5;
        const uint8_t mask = static_cast<uint8_t>(1u << bit);
        const bool clear = (op & 0x10u) != 0;
        if (low == 0xB) {                       // SEB/CLB i,A: 1 byte, 2 cycles
            r_.a = clear ? static_cast<uint8_t>(r_.a & ~mask)
                         : static_cast<uint8_t>(r_.a | mask);
            return 2;
        }
        if (low == 0xF) {                       // SEB/CLB i,zz: 2 bytes, 5
            const uint16_t a = zp();
            const uint8_t v = read(a);
            write(a, clear ? static_cast<uint8_t>(v & ~mask)
                           : static_cast<uint8_t>(v | mask));
            return 5;
        }
        if (low == 0x3) {                       // BBS/BBC i,A,rel: 2 bytes, 4
            const bool set = (r_.a & mask) != 0;
            const int8_t o = rel();
            return 4 + branch(clear ? !set : set, o);
        }
        // BBS/BBC i,zz,rel: 3 bytes, 5 - the zero-page address, then the
        // offset ("BBC 5,$04,*-12 ... B7 04 F1", 740 manual 3.1).
        const uint16_t a = zp();
        const bool set = (read(a) & mask) != 0;
        const int8_t o = rel();
        return 5 + branch(clear ? !set : set, o);
    }

    switch (op) {
    // --- load and store (appendix 2, p.172) ---
    case 0xA9: return lda(fetch(), 2);
    case 0xA5: return lda(read(zp()), 3);
    case 0xB5: return lda(read(zpx()), 4);
    case 0xAD: return lda(read(abs()), 4);
    case 0xBD: return lda(read(absx()), 5);
    case 0xB9: return lda(read(absy()), 5);
    case 0xA1: return lda(read(indx()), 6);
    case 0xB1: return lda(read(indy()), 6);
    case 0xA2: r_.x = fetch(); setNz(r_.x); return 2;
    case 0xA6: r_.x = read(zp()); setNz(r_.x); return 3;
    case 0xB6: r_.x = read(zpy()); setNz(r_.x); return 4;
    case 0xAE: r_.x = read(abs()); setNz(r_.x); return 4;
    case 0xBE: r_.x = read(absy()); setNz(r_.x); return 5;
    case 0xA0: r_.y = fetch(); setNz(r_.y); return 2;
    case 0xA4: r_.y = read(zp()); setNz(r_.y); return 3;
    case 0xB4: r_.y = read(zpx()); setNz(r_.y); return 4;
    case 0xAC: r_.y = read(abs()); setNz(r_.y); return 4;
    case 0xBC: r_.y = read(absx()); setNz(r_.y); return 5;
    case 0x3C: {                    // LDM #$nn,$zz: "3C, nn, zz", no flags
        const uint8_t v = fetch();
        write(zp(), v);
        return 4;
    }
    case 0x85: write(zp(), r_.a); return 4;
    case 0x95: write(zpx(), r_.a); return 5;
    case 0x8D: write(abs(), r_.a); return 5;
    case 0x9D: write(absx(), r_.a); return 6;
    case 0x99: write(absy(), r_.a); return 6;
    case 0x81: write(indx(), r_.a); return 7;
    case 0x91: write(indy(), r_.a); return 7;
    case 0x86: write(zp(), r_.x); return 4;
    case 0x96: write(zpy(), r_.x); return 5;
    case 0x8E: write(abs(), r_.x); return 5;
    case 0x84: write(zp(), r_.y); return 4;
    case 0x94: write(zpx(), r_.y); return 5;
    case 0x8C: write(abs(), r_.y); return 6;
    case 0xAA: r_.x = r_.a; setNz(r_.x); return 2;
    case 0x8A: r_.a = r_.x; setNz(r_.a); return 2;
    case 0xA8: r_.y = r_.a; setNz(r_.y); return 2;
    case 0x98: r_.a = r_.y; setNz(r_.a); return 2;
    case 0xBA: r_.x = r_.s; setNz(r_.x); return 2;
    case 0x9A: r_.s = r_.x; return 2;
    case 0x48: push(r_.a); return 3;
    case 0x08: push(r_.ps); return 3;
    case 0x68: r_.a = pull(); setNz(r_.a); return 4;
    case 0x28: r_.ps = pull(); return 4;

    // --- arithmetic and logic (pp.173-174) ---
    case 0x69: return alu(Alu::Adc, fetch(), 2);
    case 0x65: return alu(Alu::Adc, read(zp()), 3);
    case 0x75: return alu(Alu::Adc, read(zpx()), 4);
    case 0x6D: return alu(Alu::Adc, read(abs()), 4);
    case 0x7D: return alu(Alu::Adc, read(absx()), 5);
    case 0x79: return alu(Alu::Adc, read(absy()), 5);
    case 0x61: return alu(Alu::Adc, read(indx()), 6);
    case 0x71: return alu(Alu::Adc, read(indy()), 6);
    case 0xE9: return alu(Alu::Sbc, fetch(), 2);
    case 0xE5: return alu(Alu::Sbc, read(zp()), 3);
    case 0xF5: return alu(Alu::Sbc, read(zpx()), 4);
    case 0xED: return alu(Alu::Sbc, read(abs()), 4);
    case 0xFD: return alu(Alu::Sbc, read(absx()), 5);
    case 0xF9: return alu(Alu::Sbc, read(absy()), 5);
    case 0xE1: return alu(Alu::Sbc, read(indx()), 6);
    case 0xF1: return alu(Alu::Sbc, read(indy()), 6);
    case 0x29: return alu(Alu::And, fetch(), 2);
    case 0x25: return alu(Alu::And, read(zp()), 3);
    case 0x35: return alu(Alu::And, read(zpx()), 4);
    case 0x2D: return alu(Alu::And, read(abs()), 4);
    case 0x3D: return alu(Alu::And, read(absx()), 5);
    case 0x39: return alu(Alu::And, read(absy()), 5);
    case 0x21: return alu(Alu::And, read(indx()), 6);
    case 0x31: return alu(Alu::And, read(indy()), 6);
    case 0x09: return alu(Alu::Or, fetch(), 2);
    case 0x05: return alu(Alu::Or, read(zp()), 3);
    case 0x15: return alu(Alu::Or, read(zpx()), 4);
    case 0x0D: return alu(Alu::Or, read(abs()), 4);
    case 0x1D: return alu(Alu::Or, read(absx()), 5);
    case 0x19: return alu(Alu::Or, read(absy()), 5);
    case 0x01: return alu(Alu::Or, read(indx()), 6);
    case 0x11: return alu(Alu::Or, read(indy()), 6);
    case 0x49: return alu(Alu::Eor, fetch(), 2);
    case 0x45: return alu(Alu::Eor, read(zp()), 3);
    case 0x55: return alu(Alu::Eor, read(zpx()), 4);
    case 0x4D: return alu(Alu::Eor, read(abs()), 4);
    case 0x5D: return alu(Alu::Eor, read(absx()), 5);
    case 0x59: return alu(Alu::Eor, read(absy()), 5);
    case 0x41: return alu(Alu::Eor, read(indx()), 6);
    case 0x51: return alu(Alu::Eor, read(indy()), 6);
    case 0x3A: r_.a = static_cast<uint8_t>(r_.a + 1); setNz(r_.a); return 2;
    case 0xE6: return rmw(zp(), inc, 5);
    case 0xF6: return rmw(zpx(), inc, 6);
    case 0xEE: return rmw(abs(), inc, 6);
    case 0xFE: return rmw(absx(), inc, 7);
    case 0x1A: r_.a = static_cast<uint8_t>(r_.a - 1); setNz(r_.a); return 2;
    case 0xC6: return rmw(zp(), dec, 5);
    case 0xD6: return rmw(zpx(), dec, 6);
    case 0xCE: return rmw(abs(), dec, 6);
    case 0xDE: return rmw(absx(), dec, 7);
    case 0xE8: r_.x = static_cast<uint8_t>(r_.x + 1); setNz(r_.x); return 2;
    case 0xCA: r_.x = static_cast<uint8_t>(r_.x - 1); setNz(r_.x); return 2;
    case 0xC8: r_.y = static_cast<uint8_t>(r_.y + 1); setNz(r_.y); return 2;
    case 0x88: r_.y = static_cast<uint8_t>(r_.y - 1); setNz(r_.y); return 2;
    case 0x44: {                    // COM $zz: "(M) <- not (M)", N and Z
        const uint16_t a = zp();
        const uint8_t v = static_cast<uint8_t>(~read(a));
        write(a, v);
        setNz(v);
        return 5;
    }
    case 0x24: case 0x2C: {         // BIT: N <- M7, V <- M6, Z <- A and M
        const uint8_t m = read(op == 0x24 ? zp() : abs());
        setFlag(kN, (m & 0x80u) != 0);
        setFlag(kV, (m & 0x40u) != 0);
        setFlag(kZ, (r_.a & m) == 0);
        return op == 0x24 ? 3 : 4;
    }
    case 0x64: setNz(read(zp())); return 3;   // TST $zz: "(M)=0 ?"

    // --- compare (p.175) ---
    case 0xC9: return cmp(fetch(), 2);
    case 0xC5: return cmp(read(zp()), 3);
    case 0xD5: return cmp(read(zpx()), 4);
    case 0xCD: return cmp(read(abs()), 4);
    case 0xDD: return cmp(read(absx()), 5);
    case 0xD9: return cmp(read(absy()), 5);
    case 0xC1: return cmp(read(indx()), 6);
    case 0xD1: return cmp(read(indy()), 6);
    case 0xE0: compare(r_.x, fetch()); return 2;
    case 0xE4: compare(r_.x, read(zp())); return 3;
    case 0xEC: compare(r_.x, read(abs())); return 4;
    case 0xC0: compare(r_.y, fetch()); return 2;
    case 0xC4: compare(r_.y, read(zp())); return 3;
    case 0xCC: compare(r_.y, read(abs())); return 4;

    // --- shift and rotate (p.175) ---
    case 0x0A: r_.a = asl(*this, r_.a); return 2;
    case 0x06: return rmw(zp(), asl, 5);
    case 0x16: return rmw(zpx(), asl, 6);
    case 0x0E: return rmw(abs(), asl, 6);
    case 0x1E: return rmw(absx(), asl, 7);
    case 0x4A: r_.a = lsr(*this, r_.a); return 2;
    case 0x46: return rmw(zp(), lsr, 5);
    case 0x56: return rmw(zpx(), lsr, 6);
    case 0x4E: return rmw(abs(), lsr, 6);
    case 0x5E: return rmw(absx(), lsr, 7);
    case 0x2A: r_.a = rol(*this, r_.a); return 2;
    case 0x26: return rmw(zp(), rol, 5);
    case 0x36: return rmw(zpx(), rol, 6);
    case 0x2E: return rmw(abs(), rol, 6);
    case 0x3E: return rmw(absx(), rol, 7);
    case 0x6A: r_.a = ror(*this, r_.a); return 2;
    case 0x66: return rmw(zp(), ror, 5);
    case 0x76: return rmw(zpx(), ror, 6);
    case 0x6E: return rmw(abs(), ror, 6);
    case 0x7E: return rmw(absx(), ror, 7);
    case 0x82: {                    // RRF $zz: the four-bit rotate, no flags
        const uint16_t a = zp();
        const uint8_t v = read(a);
        write(a, static_cast<uint8_t>((v >> 4) | (v << 4)));
        return 8;
    }

    // --- flags (p.176) ---
    case 0x18: setFlag(kC, false); return 2;
    case 0x38: setFlag(kC, true); return 2;
    case 0xD8: setFlag(kD, false); return 2;
    case 0xF8: setFlag(kD, true); return 2;
    case 0x58: setFlag(kI, false); return 2;
    case 0x78: setFlag(kI, true); return 2;
    case 0x12: setFlag(kT, false); return 2;
    case 0x32: setFlag(kT, true); return 2;
    case 0xB8: setFlag(kV, false); return 2;

    // --- jumps, branches, returns (p.176) ---
    case 0x80: { const int8_t o = rel(); r_.pc = uint16_t(r_.pc + o); return 4; }
    case 0x4C: r_.pc = abs(); return 3;
    case 0x6C: {                    // JMP ($hhll)
        // 4.5: "Don't designate the last address of each page (XXFF16) as the
        // indirect address" - what happens then is not stated; the high byte
        // is read from hhll+1 without further comment.
        const uint16_t p = abs();
        r_.pc = static_cast<uint16_t>(read(p) | (read(uint16_t(p + 1)) << 8));
        return 5;
    }
    case 0xB2: r_.pc = read16Zero(fetch()); return 4;   // JMP ($zz)
    case 0x20: {                    // JSR $hhll: push PC of the last byte
        const uint16_t target = abs();
        const uint16_t ret = static_cast<uint16_t>(r_.pc - 1);
        push(static_cast<uint8_t>(ret >> 8));
        push(static_cast<uint8_t>(ret));
        r_.pc = target;
        return 6;
    }
    case 0x02: {                    // JSR ($zz)
        const uint8_t z = fetch();
        const uint16_t ret = static_cast<uint16_t>(r_.pc - 1);
        push(static_cast<uint8_t>(ret >> 8));
        push(static_cast<uint8_t>(ret));
        r_.pc = read16Zero(z);
        return 7;
    }
    case 0x22: {                    // JSR \$hhll: "(PCL) <- ll ... (PCH) <- FF"
        const uint8_t ll = fetch();
        const uint16_t ret = static_cast<uint16_t>(r_.pc - 1);
        push(static_cast<uint8_t>(ret >> 8));
        push(static_cast<uint8_t>(ret));
        r_.pc = static_cast<uint16_t>(kSpecialPage | ll);
        return 5;
    }
    case 0x90: { const int8_t o = rel(); return 2 + branch(!flag(kC), o); }
    case 0xB0: { const int8_t o = rel(); return 2 + branch(flag(kC), o); }
    case 0xD0: { const int8_t o = rel(); return 2 + branch(!flag(kZ), o); }
    case 0xF0: { const int8_t o = rel(); return 2 + branch(flag(kZ), o); }
    case 0x10: { const int8_t o = rel(); return 2 + branch(!flag(kN), o); }
    case 0x30: { const int8_t o = rel(); return 2 + branch(flag(kN), o); }
    case 0x50: { const int8_t o = rel(); return 2 + branch(!flag(kV), o); }
    case 0x70: { const int8_t o = rel(); return 2 + branch(flag(kV), o); }
    case 0x40:                      // RTI: PS, then PCL, then PCH
        r_.ps = pull();
        r_.pc = pull();
        r_.pc = static_cast<uint16_t>(r_.pc | (pull() << 8));
        return 6;
    case 0x60: {                    // RTS: "(PC) <- (PC) + 1"
        uint16_t pc = pull();
        pc = static_cast<uint16_t>(pc | (pull() << 8));
        r_.pc = static_cast<uint16_t>(pc + 1);
        return 6;
    }
    case 0x00: {                    // BRK
        // Appendix 2: "(B) <- 1, (PC) <- (PC) + 2, (M(S)) <- (PCH), ...
        // (M(S)) <- (PCL), ... (M(S)) <- (PS), ... (I) <- 1, and (PC) <-
        // BADRS". PC has already moved past the opcode, so one more.
        const uint16_t ret = static_cast<uint16_t>(r_.pc + 1);
        setFlag(kB, true);
        push(static_cast<uint8_t>(ret >> 8));
        push(static_cast<uint8_t>(ret));
        push(r_.ps);
        setFlag(kI, true);
        r_.pc = static_cast<uint16_t>(read(kBreakVector) |
                                      (read(kBreakVector + 1) << 8));
        return 7;
    }
    case 0xEA: return 2;            // NOP
    case 0xC2: waiting_ = true; return 2;   // WIT
    case 0x42: stopped_ = true; return 2;   // STP

    // MUL, DIV, FST, SLW: other parts only; $C2 is WIT here
    default:
        return undefined(op);
    }
}

}  // namespace happymac
