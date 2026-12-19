// scsi_dma.hpp - the macintosh iifx scsi dma chip (343S0064-A)
// references: Apple IIfx SCSI DMA chip specification sec. 6.6, fig. 11; Apple Q&A HW 9

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// a 53c80 cell at $000-$070, sixteen bytes apart
// control $080, count $0C0, address $100, watchdog $140, fifo $180
// interrupts and 53c80 reset modelled; dma transfers not
class ScsiDma : public Device {
public:
    bool isIo() const override { return true; }  // Device::isIo
    enum Control : uint32_t {
        kDmaEnabled = 1u << 0,
        kScsiInterruptsEnabled = 1u << 1,   ///< "interrupts from DMA operations or from the SCSI bus"
        kWdInterruptsEnabled = 1u << 2,
        kHardwareHandshake = 1u << 3,
        kReset53C80 = 1u << 4,              ///< write: "reset the 53C80 (internal cell)"
        kTestMode = 1u << 5,
        kScsiInterruptPending = 1u << 6,    ///< read only
        kWdInterruptPending = 1u << 7,      ///< read only
        kHaltedByBusError = 1u << 8,        ///< read only
        kArbEnable = 1u << 12,
        kWonArbitration = 1u << 13,         ///< read only
    };
    static constexpr uint32_t kWritable = 0x1E2Fu;   // bits 0-3, 5, 9-12
    static constexpr Address kOutputData = 0x000;
    static constexpr Address kInputData = 0x060;
    // DACK on address bit 9, above the registers
    static constexpr Address kDackCycle = Address(1) << 9;

    ScsiDma(std::string name, Ncr5380& chip) : name_(std::move(name)), chip_(chip) {}
    const std::string& name() const override { return name_; }

    using Hook = std::function<void(Address, AccessKind, uint32_t)>;
    void onUnknownAccess(Hook h) { hook_ = std::move(h); }

    // interrupt output, active high
    Signal& interruptRequest() { return irq_; }
    // the 53c80's IRQ, into bit 6
    void attachChipInterrupt(Signal& line) {
        chipIrq_ = &line;
        line.observe([this](bool) { update(); });
    }

    void access(BusCycle& c, Address a) override {
        const bool write = c.kind == AccessKind::Write;
        const Address reg = a & 0x1F0u;
        // hardware handshake (6.7.2.2): $000/$060 wait for DRQ
        if ((control_ & kHardwareHandshake) &&
            ((write && reg == kOutputData) || (!write && reg == kInputData))) {
            chip_.access(c, kDackCycle);
            return;
        }
        if (reg < 0x080u) {                               // the 53C80
            chip_.access(c, reg);
            return;
        }
        uint32_t* r = nullptr;
        switch (reg) {
        case 0x080:
            if (write) {
                control_ = uint32_t(c.data) & kWritable;
                if (c.data & kReset53C80) { chip_.reset(true); chip_.reset(false); }
                update();
                c.completeWrite();
            } else {
                c.completeRead(control_ | status());
            }
            return;
        case 0x0C0: r = &count_; break;
        case 0x100: r = &address_; break;
        case 0x140: r = &watchdog_; break;
        case 0x180: r = &fifo_; break;
        default: break;
        }
        if (hook_) hook_(a, c.kind, uint32_t(c.data));
        if (!r) {
            if (write) c.completeWrite(); else c.termination = Termination::Dtack;
            return;
        }
        if (write) { *r = uint32_t(c.data); c.completeWrite(); }
        else c.completeRead(*r);
    }

    void reset(bool asserted) override {
        if (!asserted) return;
        control_ = 0;
        update();
    }

private:
    uint32_t status() const {
        return (chipIrq_ && chipIrq_->level()) ? kScsiInterruptPending : 0u;
    }
    void update() {
        const bool scsi = (status() & kScsiInterruptPending) &&
                          (control_ & kScsiInterruptsEnabled);
        irq_.drive(irqDriver_, scsi);
    }

    std::string name_;
    Ncr5380& chip_;
    uint32_t control_ = 0, count_ = 0, address_ = 0, watchdog_ = 0, fifo_ = 0;
    Signal* chipIrq_ = nullptr;
    Signal irq_{"SCSI DMA interrupt", Combine::Exclusive};
    int irqDriver_ = irq_.addDriver();
    Hook hook_;
};

}  // namespace happymac
