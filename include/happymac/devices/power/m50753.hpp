// m50753.hpp - the mitsubishi m50753, the portable's power manager
// references: Mitsubishi single-chip microcomputer data book 1989, pp. 2-199 to 2-221

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "happymac/cpu/m740/m740.hpp"

namespace happymac {

// the m50753 as its data sheet gives it; no board here
// f(XIN) = 4 phi; timers count f(XIN)/16
// ports are open drain; the board gives levels
class M50753 : private M740::Bus {
public:
    static constexpr uint16_t kRomBase = 0xE800;      ///< "E80016 to FFFF16"
    static constexpr size_t kRomBytes = 6144;         ///< "6144 bytes"
    static constexpr size_t kRamBytes = 192;          ///< "0000 to 00BF16"
    static constexpr unsigned kPorts = 5;             ///< P0-P4
    // port P4 is 4 bits
    static constexpr uint8_t kPortWidthMask[kPorts] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    // a-d conversion, 72 phi at most
    static constexpr unsigned kConversionPhi = 72;

    struct Pins {
        // pin level where the chip is not pulling low
        std::function<uint8_t(unsigned port)> portLevel;
        // pins pulled low changed
        std::function<void(unsigned port, uint8_t pulledLow)> portDriven;
        // port IN's levels ($EE)
        std::function<uint8_t()> inLevel;
        // a-d reading of a channel
        std::function<uint8_t(unsigned channel)> analog;
        // CNTR, PWM: open drain, true while low
        std::function<void(bool pulledLow)> cntrDriven;
        std::function<void(bool pulledLow)> pwmDriven;
    };

    explicit M50753(std::vector<uint8_t> rom);

    void setPins(Pins pins) { pins_ = std::move(pins); }

    // reset pin (fig. 14)
    void reset();

    // run at least phi cycles
    unsigned run(unsigned phi);

    // --- input pins ---
    // INT1 and INT2 request on a falling edge
    void setInt1(bool level);
    void setInt2(bool level);
    // CNTR input: event count and pulse width
    void setCntr(bool level);
    // a port pin changed; P36 matters as serial clock
    void portLevelChanged(unsigned port);

    // --- inspection ---
    M740& cpu() { return cpu_; }
    uint8_t ram(unsigned a) const { return ram_[a]; }
    // the ram is battery-backed on the boards that fit it
    void setRam(unsigned a, uint8_t v) { ram_[a] = v; }
    uint8_t portLatch(unsigned p) const { return latch_[p]; }
    uint8_t portDirection(unsigned p) const { return dir_[p]; }
    bool pwmEnabled() const { return (pwmControl_ & 1u) != 0; }
    // pwm high and low times (fig. 12)
    unsigned pwmHighClocks() const { return period(timer1Latch_); }
    unsigned pwmLowClocks() const { return period(timer2Latch_); }
    // read as the cpu would, for instruments
    uint8_t peek(uint16_t a) { return read(a); }

private:
    uint8_t read(uint16_t a) override;
    void write(uint16_t a, uint8_t v) override;
    uint16_t pendingInterrupt() override;
    void acceptInterrupt(uint16_t vector) override;
    uint16_t stackPage() override {
        // timer control bit 4 picks the stack page
        return (timerControl_ & kStackPage) ? 0x0100 : 0x0000;
    }

    uint8_t readPort(unsigned p);
    void drivePort(unsigned p);
    void tickClocks(unsigned phi);
    void tickTimerSource();       // one f(XIN)/16 clock
    void shiftSerial(bool risingEdge);
    static unsigned period(uint8_t n) { return n == 0 ? 256u : n; }

    // special function registers (fig. 1)
    enum : uint8_t {
        kP0 = 0xE0, kP4Dir = 0xEB, kIn = 0xEE, kAd = 0xEF, kAdStart = 0xF2,
        kAdControl = 0xF3, kPwmControl = 0xF5, kSerialMode = 0xF6,
        kSerial = 0xF7, kPrescaler12 = 0xF9, kTimer1 = 0xFA, kTimer2 = 0xFB,
        kPrescalerX = 0xFC, kTimerX = 0xFD, kInterruptControl = 0xFE,
        kTimerControl = 0xFF,
    };
    // interrupt control $FE (fig. 3)
    enum : uint8_t {
        kInt1Request = 0x80, kInt1Enable = 0x40, kT1Request = 0x20,
        kT1Enable = 0x10, kT2Request = 0x08, kT2Enable = 0x04,
        kInt2Request = 0x02, kInt2Enable = 0x01,
        kInterruptRequests = kInt1Request | kT1Request | kT2Request | kInt2Request,
    };
    // timer control $FF (fig. 5)
    enum : uint8_t {
        kTxRequest = 0x80, kTxEnable = 0x40, kTxStop = 0x20, kStackPage = 0x10,
        kTxMode = 0x0C,
    };

    M740 cpu_{*this};
    std::vector<uint8_t> rom_;
    std::array<uint8_t, kRamBytes> ram_{};
    Pins pins_;

    std::array<uint8_t, kPorts> latch_{};
    std::array<uint8_t, kPorts> dir_{};

    uint8_t interruptControl_ = 0;
    uint8_t timerControl_ = 0;
    uint8_t adControl_ = 0;
    uint8_t adResult_ = 0;
    unsigned adRemaining_ = 0;       // phi until the conversion ends; 0 idle
    uint8_t pwmControl_ = 0;
    uint8_t serialMode_ = 0;
    uint8_t serialData_ = 0;
    unsigned serialCount_ = 0;       // bits left; 0 idle
    bool serialClock_ = true;        // the transfer clock's level
    unsigned serialDivider_ = 0;     // f(XIN)/16 source for mode 11
    bool timer2Toggle_ = false;      // timer 2 overflow / 2 for mode 10

    uint8_t prescaler12Latch_ = 0xFF, prescaler12_ = 0xFF;
    uint8_t timer1Latch_ = 0xFF, timer1_ = 0xFF;
    uint8_t timer2Latch_ = 0xFF, timer2_ = 0xFF;
    uint8_t prescalerXLatch_ = 0xFF, prescalerX_ = 0xFF;
    uint8_t timerXLatch_ = 0x01, timerX_ = 0x01;
    bool timer1Zero_ = false, timer2Zero_ = false, timerXZero_ = false;
    bool cntrOut_ = true;            // pulse output mode's flip-flop
    bool cntrIn_ = true;
    bool pwmHigh_ = false;

    bool int1Level_ = true, int2Level_ = true;
    // STP: oscillator stopped, then the timer x wake
    bool oscillatorStopped_ = false;
    bool stopWake_ = false;
    unsigned sourceRemainder_ = 0;   // phi towards the next f(XIN)/16 clock
};

}  // namespace happymac
