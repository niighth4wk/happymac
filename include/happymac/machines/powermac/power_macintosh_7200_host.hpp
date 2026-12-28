// power_macintosh_7200_host.hpp - the power macintosh 7200 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <algorithm>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_7200.hpp"

namespace happymac {

class PowerMacintosh7200Host : public PowerMacHost {
public:
    // cuda's firmware is the card image, as the 68k cuda machines take theirs
    PowerMacintosh7200Host(RomImage rom, size_t ramBytes, size_t vramBytes, std::vector<uint8_t> cudaRom,
                           MachineKind kind)
        : kind_(kind),
          mac_(std::move(rom), std::move(cudaRom), ramBytes,
               vramBytes ? vramBytes : profileFor(kind).videoRamSizes[0], modelFor(kind)) {}
    static const PowerMacintosh7200::Model& modelFor(MachineKind kind) {
        return kind == MachineKind::PowerMacintosh7200_90 ? PowerMacintosh7200::k7200at90
                                                          : PowerMacintosh7200::k7200at75;
    }

    const MachineProfile& profile() const override { return profileFor(kind_); }
    PowerMacBoard& board() override { return mac_; }
    PowerMacintosh7200& get() { return mac_; }
    Ram& ram() override { return mac_.ram(); }
    Scc* serialController() override { return &mac_.scc(); }
    ScsiBus* scsiBus() override { return &mac_.scsiBus(); }
    FloppyDrive& internalDrive() override { return mac_.floppyDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.floppyDrive(); }
    EthernetPort* ethernet() override { return &mac_.mace(); }
    Hertz cpuClock() const override { return modelFor(kind_).cpuClock; }

    double codecSampleRate() override {
        return double(mac_.machine().clock().masterRate()) / double(mac_.grandCentral().frameTicks());
    }
    void fitCacheSimm(bool fitted) override { mac_.fitCacheSimm(fitted); }
    void connectMonitor(const Monitor& m) override { mac_.platinum().connectMonitor(m); }
    DisplayFrame display() override {
        unsigned w = 0, h = 0;
        if (!mac_.screen(rgb_, w, h)) return DisplayFrame{};
        for (uint32_t& p : rgb_) p |= 0xFF000000u;
        return DisplayFrame{reinterpret_cast<const uint8_t*>(rgb_.data()), w, h, w * 4u, 32u, nullptr};
    }
    unsigned long long frameCount() override { return mac_.frameCount(); }

    // --- the pci slots' graphics cards, each with a window of its own ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) override {
        return mac_.fitSlotCards(fits);
    }
    size_t slotCardCount() override { return mac_.pciCards().count(); }
    unsigned slotCardSlot(size_t i) override { return i < slotCardCount() ? mac_.pciCards().slot(i) : 0; }
    const char* slotCardName(size_t) override { return "PCI graphics card"; }
    DisplayFrame slotCardDisplay(size_t i) override { return mac_.pciCards().display(i, cardRgb_); }
    unsigned long long slotCardFrameCount(size_t i) override {
        return i < slotCardCount() ? mac_.pciCards().card(i).frames() : 0;
    }

    // the clock is cuda's, the parameter ram the nvram's
    uint8_t batteryParameterRam(unsigned i) override {
        return mac_.nvram()[PowerMacintosh7200::kNvramParameterRam + (i & 0xFF)];
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        mac_.restoreBattery(seconds, nullptr);
        if (pram) std::copy_n(pram, 256, mac_.nvram().begin() + PowerMacintosh7200::kNvramParameterRam);
    }

private:
    MachineKind kind_;
    PowerMacintosh7200 mac_;
    std::vector<uint32_t> rgb_, cardRgb_;
};

}  // namespace happymac
