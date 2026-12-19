// muni.hpp - muni, the quadra 840av's nubus interface
// references: Quadra 840AV and Centris 660AV Developer Note; Apple HardwarePrivateEqu.a, Universal.a, HwPriv.a

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "happymac/core/bus.hpp"

namespace happymac {

// muni at $50F30000: six long registers
// they hold and read back what is written
// no interrupts, block moves or fifo modelled
class Muni : public Device {
public:
    static constexpr unsigned kIntCntrl = 0x00;
    static constexpr unsigned kIntStatus = 0x04;
    static constexpr unsigned kControl = 0x08;
    static constexpr unsigned kBlkAttmpt = 0x0C;
    static constexpr unsigned kStatus = 0x10;
    static constexpr unsigned kTest = 0x14;
    static constexpr unsigned kRegisters = 6;
    static constexpr unsigned kBlockBytes = 0x400;

    explicit Muni(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    void reset(bool asserted) override {
        if (asserted) registers_.fill(0);
    }

    uint32_t reg(unsigned offset) const { return registers_[(offset / 4u) % kRegisters]; }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(offset) & (kBlockBytes - 1u);
        const unsigned index = at / 4u;
        const unsigned lane = at & 3u;
        const unsigned size = c.size > 4 ? 4u : c.size;
        const unsigned shift = 8u * (4u - lane - size);
        const uint32_t mask = size >= 4 ? 0xFFFFFFFFu : ((1u << (8u * size)) - 1u);
        // past MUNI_Test: reads 0, writes dropped
        if (c.kind == AccessKind::Write) {
            if (index < kRegisters && index != kIntStatus / 4u) {
                uint32_t& r = registers_[index];
                r = (r & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
            }
            c.completeWrite();
            return;
        }
        const uint32_t v = index < kRegisters ? registers_[index] : 0u;
        c.completeRead(BusData((v >> shift) & mask));
    }

private:
    std::string name_;
    std::array<uint32_t, kRegisters> registers_{};
};

}  // namespace happymac
