// heathrow.hpp - heathrow, o'hare's successor with ethernet back and a second interrupt set
// references: Heathrow ERS 0.3 ("ERS") ch. 3, 4, 5, 7

#pragma once

#include <cstdint>

#include "happymac/devices/controllers/ohare.hpp"

namespace happymac {

class Heathrow : public OHare {
public:
    // --- the second interrupt set (ERS 7.2.5 to 7.2.8) ---
    static constexpr uint32_t kEvents2 = 0x10, kMask2 = 0x14, kClear2 = 0x18, kLevels2 = 0x1C;
    enum Source2 : unsigned {
        kEthernetTransmitDma = 0, kEthernetReceiveDma = 1, kEthernetDevice = 10, kAdbDevice = 11,
    };
    // feature control's additions (ERS table 8)
    static constexpr uint32_t kIde1ResetHigh = 1u << 23, kAdbEnable = 1u << 28, kEthernetEnable = 1u << 29,
                              kEthernetTransceiver = 1u << 30, kEthernetReset = 1u << 31;
    static constexpr uint32_t kFeatureDefault = 0x150AFE02;
    static constexpr uint32_t kAuxiliaryControl = 0x3C, kAuxiliaryDefault = 0x18000000;
    static constexpr uint32_t kDeviceInHigh = 1u << 2;  // read only: MBDEVIN_L's level
    static constexpr unsigned kDeviceIn = 30;           // the interrupt; low for good on a desktop
    static constexpr unsigned kEthernetWindow = 1, kAdbWindow = 9;

    Heathrow() : OHare(kKind, kFeatureDefault) { resetSecond(); }

    void reset() override {
        OHare::reset();
        resetSecond();
    }
    void setSource2(unsigned bit, bool asserted) {
        const uint32_t b = 1u << bit;
        if (bool(sources2_ & b) == asserted) return;
        sources2_ ^= b;
        if (asserted || (mask() & kBothEdges)) events2_ |= b;
        updateCpu();
    }
    uint32_t events2() const { return events2_; }
    uint32_t mask2() const { return mask2_; }

protected:
    uint32_t readOther(uint32_t reg) const override {
        switch (reg) {
            case kEvents2: return events2_ & mask2_;
            case kMask2: return mask2_ | (mask() & kBothEdges);
            case kLevels2: return sources2_ | channels2_;
            case kAuxiliaryControl: return auxiliary_;
            default: return OHare::readOther(reg);
        }
    }
    bool writeOther(uint32_t reg, uint32_t v, uint32_t lanes) override {
        switch (reg) {
            case kMask2:
                mask2_ = ((mask2_ & ~lanes) | (v & lanes)) & ~kBothEdges;
                updateCpu();
                return true;
            case kClear2:
                if (mask() & kBothEdges) {
                    const uint32_t ended = channels2_ & v;  // a channel's end is an edge here (7.1)
                    channels2_ &= ~ended;
                    events2_ |= ended;
                } else {
                    events2_ &= ~v;
                    channels2_ &= ~v;
                }
                updateCpu();
                return true;
            case kAuxiliaryControl:
                auxiliary_ = ((auxiliary_ & ~lanes) | (v & lanes)) & ~kDeviceInHigh;
                return true;
            default: return OHare::writeOther(reg, v, lanes);
        }
    }
    bool otherChannelInterrupt(unsigned channel) override {
        if (channel != kEthernetTransmit && channel != kEthernetReceive) return false;
        const uint32_t b = 1u << (channel == kEthernetTransmit ? kEthernetTransmitDma : kEthernetReceiveDma);
        channels2_ |= b;
        events2_ |= b;
        return true;
    }
    bool otherInterrupts() const override { return (events2_ & mask2_) != 0; }
    void allEventsCleared() override { events2_ = 0; }

private:
    static constexpr uint32_t kIdentityHeathrow = 0x0010106B;
    // revision 1: a power macintosh g3's device tree
    static constexpr Kind kKind{"Heathrow", kIdentityHeathrow, kClass | 1, 0x80000,
                                kOHareChannels | 1u << kEthernetTransmit | 1u << kEthernetReceive, 0xE1};
    void resetSecond() {
        events2_ = mask2_ = channels2_ = 0;
        auxiliary_ = kAuxiliaryDefault;
        updateCpu();
    }
    uint32_t events2_ = 0, mask2_ = 0, sources2_ = 0, channels2_ = 0, auxiliary_ = kAuxiliaryDefault;
};

}  // namespace happymac
