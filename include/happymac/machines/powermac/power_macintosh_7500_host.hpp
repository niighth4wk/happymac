// power_macintosh_7500_host.hpp - the power macintosh 7300, 7500, 7600, 8500 and 8600 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <algorithm>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_7500.hpp"

namespace happymac {

template <class Cpu>
class PowerMacintosh7500HostOn : public PowerMacHostOn<Cpu> {
public:
    using Mac = PowerMacintosh7500On<Cpu>;
    // cuda's firmware is the card image, as the 68k cuda machines take theirs
    PowerMacintosh7500HostOn(RomImage rom, size_t ramBytes, size_t vramBytes, std::vector<uint8_t> cudaRom,
                             MachineKind kind)
        : kind_(kind),
          mac_(std::move(rom), std::move(cudaRom), ramBytes,
               vramBytes ? vramBytes : profileFor(kind).videoRamSizes[0], modelFor(kind)) {
        mac_.fitCacheSimm(profileFor(kind).cacheSimmStandard);
    }
    static const typename Mac::Model& modelFor(MachineKind kind) {
        switch (kind) {
            case MachineKind::PowerMacintosh7600_120: return Mac::k7600at120;
            case MachineKind::PowerMacintosh7600_132: return Mac::k7600at132;
            case MachineKind::PowerMacintosh8500_120: return Mac::k8500at120;
            case MachineKind::PowerMacintosh8500_132: return Mac::k8500at132;
            case MachineKind::PowerMacintosh8500_150: return Mac::k8500at150;
            case MachineKind::PowerMacintosh7300_166: return Mac::k7300at166;
            case MachineKind::PowerMacintosh7300_180: return Mac::k7300at180;
            case MachineKind::PowerMacintosh7300_200: return Mac::k7300at200;
            case MachineKind::PowerMacintosh7600_200: return Mac::k7600at200;
            case MachineKind::PowerMacintosh8500_180: return Mac::k8500at180;
            case MachineKind::PowerMacintosh8600_200: return Mac::k8600at200;
            case MachineKind::PowerMacintosh8600_250: return Mac::k8600at250;
            case MachineKind::PowerMacintosh8600_300: return Mac::k8600at300;
            default: return Mac::k7500at100;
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
    void fitCacheSimm(bool fitted) override { mac_.fitCacheSimm(fitted); }
    FloppyDrive& internalDrive() override { return mac_.floppyDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.floppyDrive(); }
    EthernetPort* ethernet() override { return &mac_.mace(); }
    Hertz cpuClock() const override { return modelFor(kind_).cpuClock; }

    double codecSampleRate() override {
        return double(mac_.machine().clock().masterRate()) / double(mac_.grandCentral().frameTicks());
    }
    void connectMonitor(const Monitor& m) override { mac_.control().connectMonitor(m); }
    bool connectVideoInput(VideoSource* source) override {
        if (!mac_.hasVideoInput()) return false;
        mac_.connectVideo(source);
        return true;
    }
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
    // then the television, in slot 0
    size_t slotCardCount() override { return mac_.pciCards().count() + (mac_.televisionConnected() ? 1 : 0); }
    unsigned slotCardSlot(size_t i) override { return isCard(i) ? mac_.pciCards().slot(i) : 0; }
    const char* slotCardName(size_t i) override { return isCard(i) ? "PCI graphics card" : "Television"; }
    DisplayFrame slotCardDisplay(size_t i) override {
        if (isCard(i)) return mac_.pciCards().display(i, cardRgb_);
        unsigned w = 0, h = 0;
        if (!mac_.televisionPicture(televisionRgb_, w, h)) return DisplayFrame{};
        for (uint32_t& p : televisionRgb_) p |= 0xFF000000u;
        return DisplayFrame{reinterpret_cast<const uint8_t*>(televisionRgb_.data()), w, h, w * 4u, 32u, nullptr};
    }
    unsigned long long slotCardFrameCount(size_t i) override {
        return isCard(i) ? mac_.pciCards().card(i).frames() : mac_.sixty6().fields();
    }
    bool connectTelevision(bool plugged) override {
        if (!mac_.hasSecondVideo()) return false;
        mac_.connectTelevision(plugged);
        return true;
    }

    // the clock is cuda's, the parameter ram the nvram's
    uint8_t batteryParameterRam(unsigned i) override {
        return mac_.nvram()[Mac::kNvramParameterRam + (i & 0xFF)];
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        mac_.restoreBattery(seconds, nullptr);
        if (pram) std::copy_n(pram, 256, mac_.nvram().begin() + Mac::kNvramParameterRam);
    }

private:
    bool isCard(size_t i) { return i < mac_.pciCards().count(); }

    MachineKind kind_;
    Mac mac_;
    std::vector<uint32_t> rgb_, cardRgb_, televisionRgb_;
};

using PowerMacintosh7500Host = PowerMacintosh7500HostOn<Ppc601>;
using PowerMacintosh8500Host = PowerMacintosh7500HostOn<Ppc604>;
using PowerMacintosh8600Host = PowerMacintosh7500HostOn<Ppc604e>;

}  // namespace happymac
