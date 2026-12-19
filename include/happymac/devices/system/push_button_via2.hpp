// push_button_via2.hpp - the front-panel button register in via2's space
// references: Macintosh LC 575 Developer Note ch. 3; Apple UniversalEqu.a; LC 575 ROM button installer

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/system/via.hpp"

namespace happymac {

// the push-button register at VIA2+$1006, derived from the rom
// bits 0-3: volume down, up, contrast down, up
// its interrupt is VIA2 enable bit 5 (timer 2's)
// decode over via2's space with select $1E07
class PushButtonVia2 : public Device {
public:
    static constexpr Address kRegisterSelect = 0x1E00;
    static constexpr Address kDecodeSelect = 0x1E07;
    static constexpr unsigned kShift = 9;
    static constexpr unsigned kTimer2Low = 8, kFlags = 13, kEnable = 14;
    static constexpr Address kButtonSelect = 0x6;
    static constexpr uint8_t kButtonBit = 1u << 5;
    static constexpr unsigned kButtons = 4;

    PushButtonVia2(Via& via2, std::function<void()> changed)
        : via2_(via2), changed_(std::move(changed)) {}
    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }  // Device::isIo
    uint8_t buttons() const { return static_cast<uint8_t>(latched_ | held_); }
    bool requesting() const { return enabled_ && buttons() != 0; }
    void press(unsigned button, bool down) {
        if (button >= kButtons) return;
        const uint8_t bit = static_cast<uint8_t>(1u << button);
        if (down) {
            latched_ = static_cast<uint8_t>(latched_ | bit);
            held_ = static_cast<uint8_t>(held_ | bit);
        } else {
            held_ = static_cast<uint8_t>(held_ & ~bit);
        }
        changed_();
    }
    void powerUp() { latched_ = 0; enabled_ = false; }
    void access(BusCycle& c, Address a) override {
        const unsigned reg = unsigned((a & kRegisterSelect) >> kShift);
        if (c.kind != AccessKind::InterruptAck && reg == kTimer2Low &&
            (a & kButtonSelect) == kButtonSelect) {
            if (c.kind == AccessKind::Write) {
                latched_ = static_cast<uint8_t>(latched_ & ~uint8_t(c.data));
                c.completeWrite();
                changed_();
            } else {
                c.completeRead(BusData(buttons()));
            }
            return;
        }
        if (c.kind == AccessKind::Write && reg == kEnable) {
            const uint8_t v = uint8_t(c.data);
            if (v & kButtonBit) enabled_ = (v & 0x80u) != 0;
            c.data = BusData(v & ~kButtonBit);
            via2_.access(c, a & kRegisterSelect);
            changed_();
            return;
        }
        via2_.access(c, a & kRegisterSelect);
        if (c.kind != AccessKind::Read) return;
        if (reg == kEnable && enabled_) c.data |= kButtonBit;
        if (reg == kFlags && buttons() != 0) {
            c.data |= kButtonBit;
            if (enabled_) c.data |= 0x80u;
        }
    }

private:
    Via& via2_;
    std::function<void()> changed_;
    std::string name_ = "VIA2 (push buttons)";
    uint8_t latched_ = 0, held_ = 0;
    bool enabled_ = false;
};

}  // namespace happymac
