// power_macintosh_9500_host.hpp - the power macintosh 9500 and 9600 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <algorithm>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_9500.hpp"

namespace happymac {

template <class Cpu>
class PowerMacintosh9500HostOn : public PowerMacHostOn<Cpu> {
public:
    using Mac = PowerMacintosh9500On<Cpu>;
    // cuda's firmware is the card image, as the 68k cuda machines take theirs
    PowerMacintosh9500HostOn(RomImage rom, size_t ramBytes, std::vector<uint8_t> cudaRom, MachineKind kind)
        : kind_(kind), mac_(std::move(rom), std::move(cudaRom), ramBytes, modelFor(kind)) {}
    static const typename Mac::Model& modelFor(MachineKind kind) {
        switch (kind) {
            case MachineKind::PowerMacintosh9500_132: return Mac::k9500at132;
            case MachineKind::PowerMacintosh9500_150: return Mac::k9500at150;
            case MachineKind::PowerMacintosh9500_200: return Mac::k9500at200;
            case MachineKind::PowerMacintosh9600_200: return Mac::k9600at200;
            case MachineKind::PowerMacintosh9600_300: return Mac::k9600at300;
            case MachineKind::PowerMacintosh9600_350: return Mac::k9600at350;
            default: return Mac::k9500at120;
        }
    }

    const MachineProfile& profile() const override { return profileFor(kind_); }
    PowerMacBoardOn<Cpu>& board() override { return mac_; }
    Mac& get() { return mac_; }
    Ram& ram() override { return mac_.ram(); }
    Scc* serialController() override { return &mac_.scc(); }
    // mesh's bus is the internal one, curio's the external (DN ch. 2)
    ScsiBus* scsiBus() override { return &mac_.internalScsiBus(); }
    ScsiBus* scsiBusExternal() override { return &mac_.scsiBus(); }
    FloppyDrive& internalDrive() override { return mac_.floppyDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.floppyDrive(); }
    EthernetPort* ethernet() override { return &mac_.mace(); }
    Hertz cpuClock() const override { return modelFor(kind_).cpuClock; }

    double codecSampleRate() override {
        return double(mac_.machine().clock().masterRate()) / double(mac_.grandCentral().frameTicks());
    }
    // --- the first graphics card is the machine's screen, the rest have windows of their own ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) override {
        return mac_.fitSlotCards(fits);
    }
    size_t slotCardCount() override { return cards().count() ? cards().count() - 1 : 0; }
    unsigned slotCardSlot(size_t i) override { return i < slotCardCount() ? cards().slot(i + 1) : 0; }
    const char* slotCardName(size_t) override { return "PCI graphics card"; }
    DisplayFrame slotCardDisplay(size_t i) override { return cards().display(i + 1, cardRgb_); }
    unsigned long long slotCardFrameCount(size_t i) override {
        return i < slotCardCount() ? cards().card(i + 1).frames() : 0;
    }
    void connectMonitor(const Monitor& m) override {
        if (cards().count()) cards().card(0).connectMonitor(m);
    }
    DisplayFrame display() override { return cards().display(0, rgb_); }
    unsigned long long frameCount() override { return cards().count() ? cards().card(0).frames() : 0; }

    // the clock is cuda's, the parameter ram the nvram's
    uint8_t batteryParameterRam(unsigned i) override {
        return mac_.nvram()[Mac::kNvramParameterRam + (i & 0xFF)];
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        mac_.restoreBattery(seconds, nullptr);
        if (pram) std::copy_n(pram, 256, mac_.nvram().begin() + Mac::kNvramParameterRam);
    }

private:
    PciCards& cards() { return mac_.pciCards(); }
    MachineKind kind_;
    Mac mac_;
    std::vector<uint32_t> rgb_, cardRgb_;
};

using PowerMacintosh9500Host = PowerMacintosh9500HostOn<Ppc604>;
using PowerMacintosh9600Host = PowerMacintosh9500HostOn<Ppc604e>;

}  // namespace happymac
