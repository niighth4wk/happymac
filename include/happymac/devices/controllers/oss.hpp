// oss.hpp - the iifx operating system support ic
// references: GMFH 2nd ed. ch. 3; Macintosh IIfx ROM (4147DD77)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// the oss: interrupt levels, decode, /POWEROFF
// registers derived from the rom:
// $00-$0E level per source; bit 7 reads 1
// $202 pending; $204 rom control: bit 7 /POWEROFF, bit 3 MAP1
// $206 status; a read or write of $207 clears the tick
// sources: 0-5 slots, 6 swim iop, 7 scc iop
// 8 sound, 9 scsi, 10 the 60 Hz tick, 11 via1
// the cpu level is the highest pending level
class Oss : public Device {
public:
    static constexpr unsigned kSources = 15;
    static constexpr unsigned kSourceSwimIop = 6;
    static constexpr unsigned kSourceSccIop = 7;
    static constexpr unsigned kSourceSound = 8;
    static constexpr unsigned kSourceScsi = 9;
    static constexpr unsigned kSourceTick = 10;
    static constexpr unsigned kSourceVia1 = 11;
    static constexpr Address kRegPending = 0x202;
    static constexpr Address kRegControl = 0x204;
    static constexpr Address kRegStatus = 0x206;
    // counter control: bit 1 test, bit 0 hold (apple's HardwarePrivateEqu.a)
    static constexpr Address kRegCounterControl = 0x205;
    static constexpr uint8_t kCounterControlBits = 0x03;

    explicit Oss(std::string name) : name_(std::move(name)) { levels_.fill(0); }
    const std::string& name() const override { return name_; }

    using AccessHook = std::function<void(Address, AccessKind, uint32_t)>;
    void onUnknownAccess(AccessHook h) { hook_ = std::move(h); }

    // a source's line; activeHigh says its sense
    void attachSource(unsigned source, Signal& line, bool activeHigh) {
        sources_[source] = &line;
        activeHigh_[source] = activeHigh;
        line.observe([this](bool) { update(); });
        update();
    }
    // one 60 Hz tick
    void tick() { tickPending_ = true; update(); }
    // called with the ipl level
    void onInterruptLevel(std::function<void(unsigned)> h) { levelHook_ = std::move(h); }
    unsigned interruptLevel() const { return ipl_; }

    uint16_t pending() const {
        uint16_t p = 0;
        for (unsigned s = 0; s < kSources; ++s)
            if (sources_[s] && sources_[s]->level() == activeHigh_[s]) p |= uint16_t(1u << s);
        if (tickPending_) p |= uint16_t(1u << kSourceTick);
        return p;
    }
    uint8_t control() const { return control_; }
    static constexpr uint8_t kControlPowerOff = 0x80;
    // MAP1 clear maps the rom at 0; the rom's $0D is "overlay off"
    static constexpr uint8_t kControlMap1 = 0x08;
    // called with true while the rom is mapped at 0
    void onOverlay(std::function<void(bool)> h) { overlayHook_ = std::move(h); driveOverlay(); }
    // /POWEROFF, active low
    void attachPowerOff(Signal& line) {
        powerOff_ = &line;
        powerOffDriver_ = line.addDriver();
        drivePowerOff();
    }
    // a source's level
    uint8_t level(unsigned source) const { return levels_[source]; }
    // the sound jack's switch, low with a plug in
    void attachSoundJack(Signal& line) { soundJack_ = &line; }
    // $206 bit 0: "a 1 means a device IS plugged in"; bits 7-2 read 0
    // (apple's HardwarePrivateEqu.a); bit 1, scc write request, unused with the iop
    static constexpr uint8_t kStatusJackPlugged = 0x01;

    void access(BusCycle& c, Address a) override {
        const bool write = c.kind == AccessKind::Write;
        if (a < kSources) {
            if (write) { levels_[a] = uint8_t(c.data & 7u); c.completeWrite(); update(); }
            else c.completeRead(0xF8u | levels_[a]);
            return;
        }
        if (a == kRegPending && !write) {
            const uint16_t p = pending();
            c.completeRead(c.size >= 2 ? p : uint8_t(p >> 8));
            return;
        }
        if (a == kRegPending + 1 && !write) { c.completeRead(uint8_t(pending())); return; }
        if (a == kRegControl && c.size == 1) {
            if (write) { control_ = uint8_t(c.data); drivePowerOff(); driveOverlay(); c.completeWrite(); }
            else c.completeRead(control_);
            if (hook_ && write) hook_(a, c.kind, uint32_t(c.data));
            return;
        }
        if (a == kRegCounterControl && c.size == 1) {
            // the power-on test reads back bits 1-0 only
            if (write) { counterControl_ = uint8_t(c.data & kCounterControlBits); c.completeWrite(); }
            else c.completeRead(counterControl_);
            return;
        }
        if (a == kRegStatus && !write && c.size == 1 && soundJack_) {
            c.completeRead(soundJack_->level() ? 0u : kStatusJackPlugged);
            return;
        }
        // $207: "both writes and reads clear it" (apple's HardwarePrivateEqu.a)
        // what a read returns is not given: it stays undriven below
        if (a == kRegStatus + 1 && c.size == 1) {
            tickPending_ = false;
            update();
            if (write) { c.completeWrite(); return; }
        }
        if (hook_) hook_(a, c.kind, uint32_t(c.data));
        if (write) c.completeWrite();
        else c.termination = Termination::Dtack;          // undriven
    }

    void reset(bool asserted) override {
        if (!asserted) return;
        levels_.fill(0);
        tickPending_ = false;
        control_ = 0;
        counterControl_ = 0;
        drivePowerOff();
        driveOverlay();
        update();
    }

private:
    void update() {
        const uint16_t p = pending();
        unsigned level = 0;
        for (unsigned s = 0; s < kSources; ++s)
            if ((p >> s) & 1u) level = std::max<unsigned>(level, levels_[s]);
        if (level != ipl_) {
            ipl_ = level;
            if (levelHook_) levelHook_(level);
        }
    }

    std::string name_;
    std::array<uint8_t, kSources> levels_{};
    std::array<Signal*, kSources> sources_{};
    std::array<bool, kSources> activeHigh_{};
    bool tickPending_ = false;
    uint8_t control_ = 0;
    uint8_t counterControl_ = 0;
    Signal* powerOff_ = nullptr;
    int powerOffDriver_ = -1;
    Signal* soundJack_ = nullptr;
    // a level: bit set drives the net low
    void drivePowerOff() {
        if (powerOff_) powerOff_->drive(powerOffDriver_, !(control_ & kControlPowerOff));
    }
    void driveOverlay() {
        if (overlayHook_) overlayHook_(!(control_ & kControlMap1));
    }
    unsigned ipl_ = 0;
    std::function<void(unsigned)> levelHook_;
    std::function<void(bool)> overlayHook_;
    AccessHook hook_;
};

}  // namespace happymac
