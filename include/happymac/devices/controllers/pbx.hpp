// pbx.hpp - pbx, the powerpc powerbooks' memory controller and bridge to a 68030 bus
// references: Macintosh PowerBook 5300 Computer Developer Note ("DN") ch. 2, 4;
// Macintosh PowerBook Duo 2300c Computer Developer Note ch. 2; the machines' ROM 83C54F75
// (its cold start, ram sizing and interrupt handler)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"

namespace happymac {

// longs at $50F8 0000, derived from the rom:
// +$00 configuration: bits 1-0 the processor bus's speed, bit 7 set for the duo
// +$04 status: bit 6 set when there are six ram banks, not eight
// +$08 the banks with ram, noted by the rom; +$0C ram timing
// +$10 to +$1C the ram map: a nibble per 2 MB page, page 0 the lowest; 0-7 a bank, 8 none (DN ch. 2)
class Pbx : public Device {
public:
    enum Reg : unsigned { kConfiguration = 0x00, kStatus = 0x04, kBanksPresent = 0x08, kRamTiming = 0x0C,
                          kRamMap = 0x10 };
    static constexpr unsigned kSpan = 0x20;
    enum class BusSpeed : uint8_t { Mhz25 = 0, Mhz33 = 1, Mhz40 = 2 };
    static constexpr uint32_t kSpeedMask = 3u, kSixBanks = 1u << 6;
    static constexpr unsigned kPages = 32, kBanks = 8;
    static constexpr uint32_t kPageBytes = 2u * 1024u * 1024u;

    void setStraps(BusSpeed speed, bool sixBanks) {
        speed_ = speed;
        sixBanks_ = sixBanks;
    }
    // called when a page of the ram map changes
    void onRamMap(std::function<void()> f) { ramMapChanged_ = std::move(f); }
    // the bank a page is mapped to, or -1
    int bankOf(unsigned page) const {
        const unsigned n = (registers_[kRamMap / 4 + page / 8] >> (4u * (page % 8))) & 15u;
        return n < kBanks ? int(n) : -1;
    }

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }
    // the ram map must outlive a sleep: only power-on clears it
    void powerOn() {
        registers_.fill(0);
        for (unsigned i = 0; i < 4; ++i) registers_[kRamMap / 4 + i] = 0x88888888u;
        if (ramMapChanged_) ramMapChanged_();
    }

    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(a) & (kSpan - 1u) & ~3u;
        const unsigned size = std::min(c.size, 4u), shift = 8u * (4u - (unsigned(a) & 3u) - size);
        const uint32_t mask = size == 4 ? ~0u : ((1u << (8u * size)) - 1u);
        if (c.kind == AccessKind::Read) {
            c.completeRead(BusData((read(at) >> shift) & mask));
            return;
        }
        c.completeWrite();
        if (at == kStatus) return;
        uint32_t& r = registers_[at / 4];
        r = (r & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
        if (at >= kRamMap && ramMapChanged_) ramMapChanged_();
    }

private:
    uint32_t read(unsigned at) const {
        if (at == kConfiguration) return (registers_[0] & ~kSpeedMask) | uint32_t(speed_);
        if (at == kStatus) return sixBanks_ ? kSixBanks : 0;
        return registers_[at / 4];
    }

    std::string name_ = "PBX";
    std::array<uint32_t, kSpan / 4> registers_{};
    std::function<void()> ramMapChanged_;
    BusSpeed speed_ = BusSpeed::Mhz33;
    bool sixBanks_ = false;
};

// the long at $50F2 A000, derived from the rom: bits 2-0 the 68030 bus's interrupt level,
// bits 5-3 the 68k's interrupt mask, which its emulator writes with every status register
// change; INT while the level is above the mask. bit 7 reads INT; bit 6 is kept
class PbxInterrupt : public Device {
public:
    static constexpr uint32_t kLevelMask = 7u, kMaskMask = 7u << 3, kAsking = 1u << 7;

    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    void setLevel(unsigned level) {
        level_ = level & kLevelMask;
        signalInterrupt();
    }
    unsigned level() const { return level_; }
    unsigned mask() const { return (register_ & kMaskMask) >> 3; }
    // all it holds: a cycle to it does nothing else
    uint32_t value() const {
        return (register_ & ~(kLevelMask | kAsking)) | level_ | (asking_ ? kAsking : 0u);
    }

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }
    void reset(bool asserted) override {
        if (!asserted) return;
        register_ = 0;
        signalInterrupt();
    }
    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned size = std::min(c.size, 4u), shift = 8u * (4u - (unsigned(a) & 3u) - size);
        const uint32_t mask = size == 4 ? ~0u : ((1u << (8u * size)) - 1u);
        if (c.kind == AccessKind::Read) {
            c.completeRead(BusData((value() >> shift) & mask));
            return;
        }
        c.completeWrite();
        register_ = (value() & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
        signalInterrupt();
    }

private:
    void signalInterrupt() {
        const bool now = level_ > mask();
        if (now == asking_) return;
        asking_ = now;
        if (interrupt_) interrupt_(now);
    }

    std::string name_ = "PBX interrupt";
    uint32_t register_ = 0;
    unsigned level_ = 0;
    bool asking_ = false;
    std::function<void(bool)> interrupt_;
};

}  // namespace happymac
