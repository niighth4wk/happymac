// m740.hpp - the mitsubishi melps 740 core (the portable's pmgr)
// references: Series 740 User's Manual (Software), 1989; M50753 data sheet (1989 single-chip data book)

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace happymac {

// a melps 740 core: registers only; the chip via Bus
class M740 {
public:
    struct Bus {
        virtual ~Bus() = default;
        virtual uint8_t read(uint16_t address) = 0;
        virtual void write(uint16_t address, uint8_t value) = 0;
        /// The vector of the highest-priority interrupt whose request and
        /// enable bits are both set, or 0 for none. The core decides whether
        /// the I flag lets it in.
        virtual uint16_t pendingInterrupt() = 0;
        /// Called when that interrupt is accepted: "the interrupt request bit
        /// is cleared automatically" (M50753 data sheet, INTERRUPT).
        virtual void acceptInterrupt(uint16_t vector) = 0;
        /// "The location of the stack can be determined by the stack page bit
        /// (bit 4 at address 00FF16)" - the page the stack pointer indexes.
        virtual uint16_t stackPage() = 0;
    };

    /// PS, 740 manual fig.2.1.1: N V T B D I Z C, bit 7 to bit 0.
    enum Flag : uint8_t {
        kC = 1u << 0, kZ = 1u << 1, kI = 1u << 2, kD = 1u << 3,
        kB = 1u << 4, kT = 1u << 5, kV = 1u << 6, kN = 1u << 7,
    };

    struct Registers {
        uint8_t a = 0, x = 0, y = 0, s = 0, ps = 0;
        uint16_t pc = 0;
    };

    explicit M740(Bus& bus) : bus_(bus) {}

    // reset: registers kept except I; pc from $FFFE/$FFFF
    void reset();

    // one instruction, interrupt entry or wait clock; phi cycles
    unsigned step();

    Registers& registers() { return r_; }
    const Registers& registers() const { return r_; }

    // WIT stops phi; STP the oscillator too
    bool waiting() const { return waiting_; }
    bool stopped() const { return stopped_; }

    // a blank or absent opcode: the core stops and says so
    bool halted() const { return halted_; }
    uint8_t haltOpcode() const { return haltOpcode_; }
    uint16_t haltAddress() const { return haltAddress_; }

    unsigned long long instructions() const { return instructions_; }

    /// **An instrument**: called with the address of each instruction before
    /// it executes. Unset, it costs a test of an empty function.
    void onInstruction(std::function<void(uint16_t pc)> hook) {
        hook_ = std::move(hook);
    }

    /// A disassembly of the instruction at `address`, and its length.
    struct Disassembly { std::string text; unsigned length; };
    static Disassembly disassemble(uint16_t address,
                                   uint8_t (*read)(void*, uint16_t), void* ctx);

private:
    // --- memory ---
    uint8_t read(uint16_t a) { return bus_.read(a); }
    void write(uint16_t a, uint8_t v) { bus_.write(a, v); }
    uint8_t fetch() { return read(r_.pc++); }
    uint16_t fetch16() {
        const uint8_t lo = fetch();
        return static_cast<uint16_t>(lo | (fetch() << 8));
    }
    void push(uint8_t v) {
        write(static_cast<uint16_t>(bus_.stackPage() | r_.s), v);
        --r_.s;
    }
    uint8_t pull() {
        ++r_.s;
        return read(static_cast<uint16_t>(bus_.stackPage() | r_.s));
    }
    uint16_t read16Zero(uint8_t zz) {
        // A zero-page pointer's high byte is at zz+1 within page 0.
        return static_cast<uint16_t>(read(zz) |
                                     (read(static_cast<uint8_t>(zz + 1)) << 8));
    }

    // --- flags ---
    void setNz(uint8_t v) {
        r_.ps = static_cast<uint8_t>((r_.ps & ~(kN | kZ)) | (v & kN) |
                                     (v == 0 ? kZ : 0));
    }
    void setFlag(uint8_t f, bool on) {
        r_.ps = static_cast<uint8_t>(on ? (r_.ps | f) : (r_.ps & ~f));
    }
    bool flag(uint8_t f) const { return (r_.ps & f) != 0; }

    // --- operations ---
    uint8_t adc(uint8_t a, uint8_t m);
    uint8_t sbc(uint8_t a, uint8_t m);
    void compare(uint8_t reg, uint8_t m);
    unsigned branch(bool taken, int8_t offset);
    unsigned takeInterrupt(uint16_t vector);
    unsigned execute(uint8_t op);
    unsigned undefined(uint8_t op);

    Bus& bus_;
    Registers r_;
    bool waiting_ = false;
    bool stopped_ = false;
    bool halted_ = false;
    uint8_t haltOpcode_ = 0;
    uint16_t haltAddress_ = 0;
    unsigned long long instructions_ = 0;
    std::function<void(uint16_t)> hook_;
};

}  // namespace happymac
