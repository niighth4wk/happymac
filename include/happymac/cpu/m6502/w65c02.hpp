// w65c02.hpp - the w65c02s processor core (the iifx iops)
// references: WDC W65C02S 8-bit Microprocessor data sheet; IOP Manager ERS (Apple, Jan 1989)

#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace happymac {

// a w65c02s core: registers only; memory through Bus
// the iop's "65CX02"; the vendor's core is not stated
class W65C02 {
public:
    struct Bus {
        virtual ~Bus() = default;
        virtual uint8_t read(uint16_t address) = 0;
        virtual void write(uint16_t address, uint8_t value) = 0;
    };

    /// P, bit 7 to bit 0: N V 1 B D I Z C (table 6-4's column heads).
    enum Flag : uint8_t {
        kC = 1u << 0, kZ = 1u << 1, kI = 1u << 2, kD = 1u << 3,
        kB = 1u << 4, kOne = 1u << 5, kV = 1u << 6, kN = 1u << 7,
    };

    struct Registers {
        uint8_t a = 0, x = 0, y = 0, s = 0xFD, p = kOne | kI;
        uint16_t pc = 0;
    };

    explicit W65C02(Bus& bus) : bus_(bus) {}

    // /RES: seven cycles, pc from $FFFC; D clear, I set (table 7-1)
    void reset();

    /// /IRQB is a level; /NMIB is edge sensitive (a falling edge requests an
    /// NMI). Both are active low on the part, and passed here as asserted.
    void setIrq(bool asserted) { irq_ = asserted; }
    void setNmi(bool asserted) {
        if (asserted && !nmiLine_) nmiPending_ = true;
        nmiLine_ = asserted;
    }

    /// One instruction, one interrupt entry, or one cycle of WAI/STP. Returns
    /// the PHI2 cycles it took.
    unsigned step();

    Registers& registers() { return r_; }
    const Registers& registers() const { return r_; }
    bool waiting() const { return waiting_; }   ///< WAI
    bool stopped() const { return stopped_; }   ///< STP
    unsigned long long instructions() const { return instructions_; }

    /// **An instrument**: called with each instruction's address before it
    /// executes.
    void onInstruction(std::function<void(uint16_t pc)> hook) {
        hook_ = std::move(hook);
    }

    struct Disassembly { std::string text; unsigned length; };
    static Disassembly disassemble(uint16_t address,
                                   uint8_t (*read)(void*, uint16_t), void* ctx);

private:
    uint8_t read(uint16_t a) { return bus_.read(a); }
    void write(uint16_t a, uint8_t v) { bus_.write(a, v); }
    uint8_t fetch() { return read(r_.pc++); }
    uint16_t fetch16() {
        const uint8_t lo = fetch();
        return static_cast<uint16_t>(lo | (fetch() << 8));
    }
    void push(uint8_t v) { write(static_cast<uint16_t>(0x0100 | r_.s--), v); }
    uint8_t pull() { return read(static_cast<uint16_t>(0x0100 | ++r_.s)); }
    uint16_t readZp16(uint8_t zp) {
        return static_cast<uint16_t>(read(zp) | (read(uint8_t(zp + 1)) << 8));
    }
    void setNz(uint8_t v) {
        r_.p = static_cast<uint8_t>((r_.p & ~(kN | kZ)) | (v & kN) | (v ? 0 : kZ));
    }
    void setFlag(uint8_t f, bool on) {
        r_.p = static_cast<uint8_t>(on ? (r_.p | f) : (r_.p & ~f));
    }
    bool flag(uint8_t f) const { return (r_.p & f) != 0; }

    unsigned interrupt(uint16_t vector, bool brk);
    unsigned execute(uint8_t op);
    void adc(uint8_t m);
    void sbc(uint8_t m);
    void compare(uint8_t reg, uint8_t m);

    Bus& bus_;
    Registers r_;
    bool irq_ = false, nmiLine_ = false, nmiPending_ = false;
    bool waiting_ = false, stopped_ = false;
    unsigned long long instructions_ = 0;
    std::function<void(uint16_t)> hook_;
};

}  // namespace happymac
