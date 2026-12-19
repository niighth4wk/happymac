// w65c02.cpp - the w65c02s processor core
// references: WDC W65C02S 8-bit Microprocessor data sheet

#include "happymac/cpu/m6502/w65c02.hpp"

namespace happymac {

namespace {

constexpr uint16_t kNmiVector = 0xFFFA;
constexpr uint16_t kResetVector = 0xFFFC;
constexpr uint16_t kIrqVector = 0xFFFE;   // IRQB and BRK share it

bool crosses(uint16_t base, uint16_t effective) {
    return (base & 0xFF00u) != (effective & 0xFF00u);
}

}  // namespace

void W65C02::reset() {
    // "a reset sequence lasting seven clock cycles" ending in the vector at
    // FFFC/FFFD. Table 7-1: D "initialized to binary mode (D=0) after reset
    // and interrupts"; the I flag is set, as for every interrupt.
    r_.p = static_cast<uint8_t>((r_.p | kI | kOne) & ~kD);
    r_.s = static_cast<uint8_t>(r_.s - 3);
    r_.pc = static_cast<uint16_t>(read(kResetVector) | (read(kResetVector + 1) << 8));
    waiting_ = stopped_ = false;
    nmiPending_ = false;
}

unsigned W65C02::interrupt(uint16_t vector, bool brk) {
    push(static_cast<uint8_t>(r_.pc >> 8));
    push(static_cast<uint8_t>(r_.pc));
    // B is 1 in the pushed P for BRK and 0 for a hardware interrupt.
    push(static_cast<uint8_t>((r_.p | kOne) & ~kB) | (brk ? kB : 0));
    r_.p = static_cast<uint8_t>((r_.p | kI) & ~kD);
    r_.pc = static_cast<uint16_t>(read(vector) | (read(vector + 1) << 8));
    return 7;
}

unsigned W65C02::step() {
    if (stopped_) return 1;                 // STP: only /RES restarts it
    // An interrupt is recognised between instructions; WAI waits for one,
    // and an IRQ with I set ends the wait without being taken (the data
    // sheet: WAI "pulls RDY low" until an interrupt).
    if (nmiPending_) {
        nmiPending_ = false;
        waiting_ = false;
        return interrupt(kNmiVector, false);
    }
    if (irq_) {
        if (waiting_) waiting_ = false;
        if (!flag(kI)) return interrupt(kIrqVector, false);
    }
    if (waiting_) return 1;
    const uint16_t at = r_.pc;
    if (hook_) hook_(at);
    ++instructions_;
    return execute(fetch());
}

void W65C02::adc(uint8_t m) {
    const unsigned c = flag(kC) ? 1u : 0u;
    if (!flag(kD)) {
        const unsigned sum = r_.a + m + c;
        setFlag(kV, (~(r_.a ^ m) & (r_.a ^ sum) & 0x80u) != 0);
        setFlag(kC, sum > 0xFF);
        r_.a = static_cast<uint8_t>(sum);
        setNz(r_.a);
        return;
    }
    // Decimal: table 7-1, W65C02S "Valid flags" after a decimal operation.
    unsigned lo = (r_.a & 0x0Fu) + (m & 0x0Fu) + c;
    unsigned hi = (r_.a & 0xF0u) + (m & 0xF0u);
    if (lo > 9) { lo += 6; }
    if (lo > 0x0F) hi += 0x10;
    const unsigned binary = r_.a + m + c;
    setFlag(kV, (~(r_.a ^ m) & (r_.a ^ binary) & 0x80u) != 0);
    if (hi > 0x90) hi += 0x60;
    setFlag(kC, hi > 0xF0);
    r_.a = static_cast<uint8_t>((hi & 0xF0u) | (lo & 0x0Fu));
    setNz(r_.a);
}

void W65C02::sbc(uint8_t m) {
    const unsigned borrow = flag(kC) ? 0u : 1u;
    const unsigned diff = r_.a - m - borrow;
    setFlag(kV, ((r_.a ^ m) & (r_.a ^ diff) & 0x80u) != 0);
    if (!flag(kD)) {
        setFlag(kC, diff < 0x100);
        r_.a = static_cast<uint8_t>(diff);
        setNz(r_.a);
        return;
    }
    int lo = int(r_.a & 0x0F) - int(m & 0x0F) - int(borrow);
    int hi = int(r_.a & 0xF0) - int(m & 0xF0);
    if (lo < 0) { lo -= 6; hi -= 0x10; }
    if (hi < 0) hi -= 0x60;
    setFlag(kC, diff < 0x100);
    r_.a = static_cast<uint8_t>((hi & 0xF0) | (lo & 0x0F));
    setNz(r_.a);
}

void W65C02::compare(uint8_t reg, uint8_t m) {
    const unsigned d = unsigned(reg) - m;
    setFlag(kC, reg >= m);
    setNz(static_cast<uint8_t>(d));
}

unsigned W65C02::execute(uint8_t op) {
    // --- effective addresses (table 4-1) ---
    unsigned extra = 0;                              // page-crossing cycle
    auto zp = [&]() -> uint16_t { return fetch(); };
    auto zpx = [&]() -> uint16_t { return uint8_t(fetch() + r_.x); };
    auto zpy = [&]() -> uint16_t { return uint8_t(fetch() + r_.y); };
    auto abs = [&]() -> uint16_t { return fetch16(); };
    auto absx = [&]() -> uint16_t {
        const uint16_t b = fetch16();
        const uint16_t e = uint16_t(b + r_.x);
        if (crosses(b, e)) extra = 1;
        return e;
    };
    auto absy = [&]() -> uint16_t {
        const uint16_t b = fetch16();
        const uint16_t e = uint16_t(b + r_.y);
        if (crosses(b, e)) extra = 1;
        return e;
    };
    auto izx = [&]() -> uint16_t { return readZp16(uint8_t(fetch() + r_.x)); };
    auto izy = [&]() -> uint16_t {
        const uint16_t b = readZp16(fetch());
        const uint16_t e = uint16_t(b + r_.y);
        if (crosses(b, e)) extra = 1;
        return e;
    };
    auto izp = [&]() -> uint16_t { return readZp16(fetch()); };
    const unsigned dec = flag(kD) ? 1u : 0u;         // decimal ADC/SBC

    auto branch = [&](bool taken) -> unsigned {
        const int8_t off = static_cast<int8_t>(fetch());
        if (!taken) return 2;
        const uint16_t t = uint16_t(r_.pc + off);
        const unsigned c = 3 + (crosses(r_.pc, t) ? 1u : 0u);
        r_.pc = t;
        return c;
    };
    // Read-modify-write on memory.
    auto rmw = [&](uint16_t a, auto f) {
        const uint8_t v = read(a);
        write(a, f(v));
    };
    auto asl = [&](uint8_t v) { setFlag(kC, v & 0x80); v = uint8_t(v << 1); setNz(v); return v; };
    auto lsr = [&](uint8_t v) { setFlag(kC, v & 1); v = uint8_t(v >> 1); setNz(v); return v; };
    auto rol = [&](uint8_t v) {
        const uint8_t c = flag(kC) ? 1 : 0; setFlag(kC, v & 0x80);
        v = uint8_t((v << 1) | c); setNz(v); return v;
    };
    auto ror = [&](uint8_t v) {
        const uint8_t c = flag(kC) ? 0x80 : 0; setFlag(kC, v & 1);
        v = uint8_t((v >> 1) | c); setNz(v); return v;
    };
    auto inc = [&](uint8_t v) { v = uint8_t(v + 1); setNz(v); return v; };
    auto decr = [&](uint8_t v) { v = uint8_t(v - 1); setNz(v); return v; };
    auto bit = [&](uint8_t m, bool immediate) {
        setFlag(kZ, (r_.a & m) == 0);
        if (!immediate) {                         // BIT # changes Z only
            setFlag(kN, m & 0x80);
            setFlag(kV, m & 0x40);
        }
    };
    // RMW absolute,X: table 7-1, "Six cycles" in the same page, seven across.
    auto rmwAbsX = [&](auto f) -> unsigned {
        const uint16_t a = absx();
        rmw(a, f);
        return 6 + extra;
    };

    // the alu group, by opcode; modes and cycles (table 4-1)
    switch (op) {
    // ORA
    case 0x09: r_.a |= fetch(); setNz(r_.a); return 2;
    case 0x05: r_.a |= read(zp()); setNz(r_.a); return 3;
    case 0x15: r_.a |= read(zpx()); setNz(r_.a); return 4;
    case 0x0D: r_.a |= read(abs()); setNz(r_.a); return 4;
    case 0x1D: r_.a |= read(absx()); setNz(r_.a); return 4 + extra;
    case 0x19: r_.a |= read(absy()); setNz(r_.a); return 4 + extra;
    case 0x01: r_.a |= read(izx()); setNz(r_.a); return 6;
    case 0x11: r_.a |= read(izy()); setNz(r_.a); return 5 + extra;
    case 0x12: r_.a |= read(izp()); setNz(r_.a); return 5;
    // AND
    case 0x29: r_.a &= fetch(); setNz(r_.a); return 2;
    case 0x25: r_.a &= read(zp()); setNz(r_.a); return 3;
    case 0x35: r_.a &= read(zpx()); setNz(r_.a); return 4;
    case 0x2D: r_.a &= read(abs()); setNz(r_.a); return 4;
    case 0x3D: r_.a &= read(absx()); setNz(r_.a); return 4 + extra;
    case 0x39: r_.a &= read(absy()); setNz(r_.a); return 4 + extra;
    case 0x21: r_.a &= read(izx()); setNz(r_.a); return 6;
    case 0x31: r_.a &= read(izy()); setNz(r_.a); return 5 + extra;
    case 0x32: r_.a &= read(izp()); setNz(r_.a); return 5;
    // EOR
    case 0x49: r_.a ^= fetch(); setNz(r_.a); return 2;
    case 0x45: r_.a ^= read(zp()); setNz(r_.a); return 3;
    case 0x55: r_.a ^= read(zpx()); setNz(r_.a); return 4;
    case 0x4D: r_.a ^= read(abs()); setNz(r_.a); return 4;
    case 0x5D: r_.a ^= read(absx()); setNz(r_.a); return 4 + extra;
    case 0x59: r_.a ^= read(absy()); setNz(r_.a); return 4 + extra;
    case 0x41: r_.a ^= read(izx()); setNz(r_.a); return 6;
    case 0x51: r_.a ^= read(izy()); setNz(r_.a); return 5 + extra;
    case 0x52: r_.a ^= read(izp()); setNz(r_.a); return 5;
    // ADC (decimal +1, table 7-1 "One additional cycle")
    case 0x69: adc(fetch()); return 2 + dec;
    case 0x65: adc(read(zp())); return 3 + dec;
    case 0x75: adc(read(zpx())); return 4 + dec;
    case 0x6D: adc(read(abs())); return 4 + dec;
    case 0x7D: adc(read(absx())); return 4 + extra + dec;
    case 0x79: adc(read(absy())); return 4 + extra + dec;
    case 0x61: adc(read(izx())); return 6 + dec;
    case 0x71: adc(read(izy())); return 5 + extra + dec;
    case 0x72: adc(read(izp())); return 5 + dec;
    // SBC
    case 0xE9: sbc(fetch()); return 2 + dec;
    case 0xE5: sbc(read(zp())); return 3 + dec;
    case 0xF5: sbc(read(zpx())); return 4 + dec;
    case 0xED: sbc(read(abs())); return 4 + dec;
    case 0xFD: sbc(read(absx())); return 4 + extra + dec;
    case 0xF9: sbc(read(absy())); return 4 + extra + dec;
    case 0xE1: sbc(read(izx())); return 6 + dec;
    case 0xF1: sbc(read(izy())); return 5 + extra + dec;
    case 0xF2: sbc(read(izp())); return 5 + dec;
    // CMP
    case 0xC9: compare(r_.a, fetch()); return 2;
    case 0xC5: compare(r_.a, read(zp())); return 3;
    case 0xD5: compare(r_.a, read(zpx())); return 4;
    case 0xCD: compare(r_.a, read(abs())); return 4;
    case 0xDD: compare(r_.a, read(absx())); return 4 + extra;
    case 0xD9: compare(r_.a, read(absy())); return 4 + extra;
    case 0xC1: compare(r_.a, read(izx())); return 6;
    case 0xD1: compare(r_.a, read(izy())); return 5 + extra;
    case 0xD2: compare(r_.a, read(izp())); return 5;
    // CPX, CPY
    case 0xE0: compare(r_.x, fetch()); return 2;
    case 0xE4: compare(r_.x, read(zp())); return 3;
    case 0xEC: compare(r_.x, read(abs())); return 4;
    case 0xC0: compare(r_.y, fetch()); return 2;
    case 0xC4: compare(r_.y, read(zp())); return 3;
    case 0xCC: compare(r_.y, read(abs())); return 4;
    // LDA
    case 0xA9: r_.a = fetch(); setNz(r_.a); return 2;
    case 0xA5: r_.a = read(zp()); setNz(r_.a); return 3;
    case 0xB5: r_.a = read(zpx()); setNz(r_.a); return 4;
    case 0xAD: r_.a = read(abs()); setNz(r_.a); return 4;
    case 0xBD: r_.a = read(absx()); setNz(r_.a); return 4 + extra;
    case 0xB9: r_.a = read(absy()); setNz(r_.a); return 4 + extra;
    case 0xA1: r_.a = read(izx()); setNz(r_.a); return 6;
    case 0xB1: r_.a = read(izy()); setNz(r_.a); return 5 + extra;
    case 0xB2: r_.a = read(izp()); setNz(r_.a); return 5;
    // LDX
    case 0xA2: r_.x = fetch(); setNz(r_.x); return 2;
    case 0xA6: r_.x = read(zp()); setNz(r_.x); return 3;
    case 0xB6: r_.x = read(zpy()); setNz(r_.x); return 4;
    case 0xAE: r_.x = read(abs()); setNz(r_.x); return 4;
    case 0xBE: r_.x = read(absy()); setNz(r_.x); return 4 + extra;
    // LDY
    case 0xA0: r_.y = fetch(); setNz(r_.y); return 2;
    case 0xA4: r_.y = read(zp()); setNz(r_.y); return 3;
    case 0xB4: r_.y = read(zpx()); setNz(r_.y); return 4;
    case 0xAC: r_.y = read(abs()); setNz(r_.y); return 4;
    case 0xBC: r_.y = read(absx()); setNz(r_.y); return 4 + extra;
    // STA (table 4-1 note 1: "Add 1 cycle for STA abs,X regardless")
    case 0x85: write(zp(), r_.a); return 3;
    case 0x95: write(zpx(), r_.a); return 4;
    case 0x8D: write(abs(), r_.a); return 4;
    case 0x9D: write(absx(), r_.a); return 5;
    case 0x99: write(absy(), r_.a); return 5;
    case 0x81: write(izx(), r_.a); return 6;
    case 0x91: write(izy(), r_.a); return 6;
    case 0x92: write(izp(), r_.a); return 5;
    // STX, STY, STZ
    case 0x86: write(zp(), r_.x); return 3;
    case 0x96: write(zpy(), r_.x); return 4;
    case 0x8E: write(abs(), r_.x); return 4;
    case 0x84: write(zp(), r_.y); return 3;
    case 0x94: write(zpx(), r_.y); return 4;
    case 0x8C: write(abs(), r_.y); return 4;
    case 0x64: write(zp(), 0); return 3;
    case 0x74: write(zpx(), 0); return 4;
    case 0x9C: write(abs(), 0); return 4;
    case 0x9E: write(absx(), 0); return 5;
    // BIT
    case 0x89: bit(fetch(), true); return 2;
    case 0x24: bit(read(zp()), false); return 3;
    case 0x34: bit(read(zpx()), false); return 4;
    case 0x2C: bit(read(abs()), false); return 4;
    case 0x3C: bit(read(absx()), false); return 4 + extra;
    // TSB, TRB: Z from A AND M, then set or reset A's bits in M
    case 0x04: { const uint16_t a = zp(); const uint8_t m = read(a);
                 setFlag(kZ, (r_.a & m) == 0); write(a, m | r_.a); return 5; }
    case 0x0C: { const uint16_t a = abs(); const uint8_t m = read(a);
                 setFlag(kZ, (r_.a & m) == 0); write(a, m | r_.a); return 6; }
    case 0x14: { const uint16_t a = zp(); const uint8_t m = read(a);
                 setFlag(kZ, (r_.a & m) == 0); write(a, uint8_t(m & ~r_.a)); return 5; }
    case 0x1C: { const uint16_t a = abs(); const uint8_t m = read(a);
                 setFlag(kZ, (r_.a & m) == 0); write(a, uint8_t(m & ~r_.a)); return 6; }
    // Shifts and rotates, INC, DEC (read-modify-write: +2, table 4-1 note 3)
    case 0x0A: r_.a = asl(r_.a); return 2;
    case 0x06: rmw(zp(), asl); return 5;
    case 0x16: rmw(zpx(), asl); return 6;
    case 0x0E: rmw(abs(), asl); return 6;
    case 0x1E: return rmwAbsX(asl);
    case 0x4A: r_.a = lsr(r_.a); return 2;
    case 0x46: rmw(zp(), lsr); return 5;
    case 0x56: rmw(zpx(), lsr); return 6;
    case 0x4E: rmw(abs(), lsr); return 6;
    case 0x5E: return rmwAbsX(lsr);
    case 0x2A: r_.a = rol(r_.a); return 2;
    case 0x26: rmw(zp(), rol); return 5;
    case 0x36: rmw(zpx(), rol); return 6;
    case 0x2E: rmw(abs(), rol); return 6;
    case 0x3E: return rmwAbsX(rol);
    case 0x6A: r_.a = ror(r_.a); return 2;
    case 0x66: rmw(zp(), ror); return 5;
    case 0x76: rmw(zpx(), ror); return 6;
    case 0x6E: rmw(abs(), ror); return 6;
    case 0x7E: return rmwAbsX(ror);
    case 0x1A: r_.a = inc(r_.a); return 2;
    case 0xE6: rmw(zp(), inc); return 5;
    case 0xF6: rmw(zpx(), inc); return 6;
    case 0xEE: rmw(abs(), inc); return 6;
    case 0xFE: return rmwAbsX(inc);
    case 0x3A: r_.a = decr(r_.a); return 2;
    case 0xC6: rmw(zp(), decr); return 5;
    case 0xD6: rmw(zpx(), decr); return 6;
    case 0xCE: rmw(abs(), decr); return 6;
    case 0xDE: return rmwAbsX(decr);
    // Register operations
    case 0xE8: r_.x = inc(r_.x); return 2;
    case 0xCA: r_.x = decr(r_.x); return 2;
    case 0xC8: r_.y = inc(r_.y); return 2;
    case 0x88: r_.y = decr(r_.y); return 2;
    case 0xAA: r_.x = r_.a; setNz(r_.x); return 2;
    case 0x8A: r_.a = r_.x; setNz(r_.a); return 2;
    case 0xA8: r_.y = r_.a; setNz(r_.y); return 2;
    case 0x98: r_.a = r_.y; setNz(r_.a); return 2;
    case 0xBA: r_.x = r_.s; setNz(r_.x); return 2;
    case 0x9A: r_.s = r_.x; return 2;
    // Flags
    case 0x18: setFlag(kC, false); return 2;
    case 0x38: setFlag(kC, true); return 2;
    case 0x58: setFlag(kI, false); return 2;
    case 0x78: setFlag(kI, true); return 2;
    case 0xB8: setFlag(kV, false); return 2;
    case 0xD8: setFlag(kD, false); return 2;
    case 0xF8: setFlag(kD, true); return 2;
    // Stack
    case 0x48: push(r_.a); return 3;
    case 0xDA: push(r_.x); return 3;
    case 0x5A: push(r_.y); return 3;
    case 0x08: push(r_.p | kB | kOne); return 3;
    case 0x68: r_.a = pull(); setNz(r_.a); return 4;
    case 0xFA: r_.x = pull(); setNz(r_.x); return 4;
    case 0x7A: r_.y = pull(); setNz(r_.y); return 4;
    case 0x28: r_.p = static_cast<uint8_t>(pull() | kOne); return 4;
    // Branches
    case 0x10: return branch(!flag(kN));
    case 0x30: return branch(flag(kN));
    case 0x50: return branch(!flag(kV));
    case 0x70: return branch(flag(kV));
    case 0x90: return branch(!flag(kC));
    case 0xB0: return branch(flag(kC));
    case 0xD0: return branch(!flag(kZ));
    case 0xF0: return branch(flag(kZ));
    case 0x80: return branch(true);                 // BRA
    // Jumps
    case 0x4C: r_.pc = fetch16(); return 3;
    case 0x6C: {                                    // table 7-1: page increments
        const uint16_t p = fetch16();
        r_.pc = static_cast<uint16_t>(read(p) | (read(uint16_t(p + 1)) << 8));
        return 6;
    }
    case 0x7C: {
        const uint16_t p = uint16_t(fetch16() + r_.x);
        r_.pc = static_cast<uint16_t>(read(p) | (read(uint16_t(p + 1)) << 8));
        return 6;
    }
    case 0x20: {
        const uint8_t lo = fetch();
        const uint16_t ret = r_.pc;                 // last byte of the JSR
        push(static_cast<uint8_t>(ret >> 8));
        push(static_cast<uint8_t>(ret));
        r_.pc = static_cast<uint16_t>(lo | (fetch() << 8));
        return 6;
    }
    case 0x60: {
        const uint8_t lo = pull();
        r_.pc = static_cast<uint16_t>(((pull() << 8) | lo) + 1);
        return 6;
    }
    case 0x40: {
        r_.p = static_cast<uint8_t>(pull() | kOne);
        const uint8_t lo = pull();
        r_.pc = static_cast<uint16_t>((pull() << 8) | lo);
        return 6;
    }
    case 0x00:                                      // BRK: "a 2 byte instruction"
        ++r_.pc;
        return interrupt(kIrqVector, true);
    case 0xEA: return 2;                            // NOP
    case 0xCB: waiting_ = true; return 3;           // WAI
    case 0xDB: stopped_ = true; return 3;           // STP
    default: break;
    }

    // RMBn, SMBn (zp, 5 cycles) and BBRn, BBSn (zp, r)
    const unsigned n = (op >> 4) & 7u;
    if ((op & 0x0F) == 0x07) {
        const uint16_t a = zp();
        const uint8_t v = read(a);
        write(a, (op & 0x80) ? uint8_t(v | (1u << n)) : uint8_t(v & ~(1u << n)));
        return 5;
    }
    if ((op & 0x0F) == 0x0F) {
        const uint8_t v = read(zp());
        const bool set = (v >> n) & 1u;
        const unsigned c = branch((op & 0x80) ? set : !set);
        return c + 3;                               // 5, +1 taken, +1 page
    }

    // Table 7-1: every other opcode is a NOP of a given length and time.
    switch (op) {
    case 0x02: case 0x22: case 0x42: case 0x62: case 0x82: case 0xC2: case 0xE2:
        ++r_.pc; return 2;
    case 0x44: ++r_.pc; return 3;
    case 0x54: case 0xD4: case 0xF4: ++r_.pc; return 4;
    case 0x5C: r_.pc += 2; return 8;
    case 0xDC: case 0xFC: r_.pc += 2; return 4;
    default:                                        // X3, 0B-BB, EB, FB
        return 1;
    }
}

}  // namespace happymac
