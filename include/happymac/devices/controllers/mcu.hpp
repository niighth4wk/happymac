// mcu.hpp - the quadra 700/900 memory control unit
// references: Quadra 700 Developer Note ch. 1, fig. 1-2; Quadra 700 and 900 ROMs

#pragma once

#include <array>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"

namespace happymac {

// the mcu at $5000E000, on the system bus
// registers not documented: a register file, reads return writes
class Mcu : public Device {
public:
    explicit Mcu(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    // $5000E000-$5000F000 (figure 1-2)
    static constexpr unsigned kBlockBytes = 0x1000;

    void reset(bool asserted) override {
        if (asserted) registers_.fill(0);
    }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(offset) & (kBlockBytes - 1u) & ~3u;
        if (c.kind == AccessKind::Write) {
            registers_[at / 4] = uint32_t(c.data);
            if (hook_) hook_(at, true, uint32_t(c.data));
            c.termination = Termination::Dtack;
            return;
        }
        const uint32_t v = registers_[at / 4];
        if (hook_) hook_(at, false, v);
        c.completeRead(static_cast<BusData>(v));
    }

    // instrument: every access
    using AccessHook = std::function<void(unsigned offset, bool write, uint32_t value)>;
    void onAccess(AccessHook h) { hook_ = std::move(h); }
    uint32_t registerAt(unsigned offset) const { return registers_[(offset & (kBlockBytes - 1u)) / 4]; }

    // bank b's start: config bits 5-0, 4 MB units
    static constexpr Address kBankUnit = 4u * 1024u * 1024u;
    Address bankBBase() const { return bankBase(1); }

    // banks b-d: three 6-bit fields (quadra 900)
    Address bankBase(unsigned bank) const {
        const unsigned first = 6u * (bank - 1u);
        unsigned v = 0;
        for (unsigned bit = 0; bit < 6; ++bit) v |= (registers_[first + bit] & 1u) << bit;
        return Address(v) * kBankUnit;
    }

private:
    std::string name_;
    std::array<uint32_t, kBlockBytes / 4> registers_{};
    AccessHook hook_;
};

}  // namespace happymac
