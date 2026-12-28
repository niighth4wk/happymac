// power_macintosh_5400_host.hpp - the power macintosh 5400 and 6400 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_5400.hpp"

namespace happymac {

template <class Core> class PowerMacintosh5400BoardHost : public PowerMacHostOn<Core> {
public:
    using Mac = PowerMacintosh5400Board<Core>;
    // cuda's firmware is the card image, as the 68k cuda machines take theirs
    PowerMacintosh5400BoardHost(RomImage rom, size_t ramBytes, std::vector<uint8_t> cudaRom, MachineKind kind,
                                size_t videoRamBytes = 0)
        : kind_(kind), mac_(std::move(rom), std::move(cudaRom), ramBytes, modelFor(kind), videoRamBytes) {}
    static const typename Mac::Model& modelFor(MachineKind kind) {
        switch (kind) {
            case MachineKind::PowerMacintosh5400_120: return Mac::k5400at120;
            case MachineKind::PowerMacintosh6400_180: return Mac::k6400at180;
            case MachineKind::PowerMacintosh6400_200: return Mac::k6400at200;
            case MachineKind::PowerMacintosh5500_225: return Mac::k5500at225;
            case MachineKind::PowerMacintosh5500_250: return Mac::k5500at250;
            case MachineKind::PowerMacintosh6500_225: return Mac::k6500at225;
            case MachineKind::PowerMacintosh6500_250: return Mac::k6500at250;
            case MachineKind::PowerMacintosh6500_275: return Mac::k6500at275;
            case MachineKind::PowerMacintosh6500_300: return Mac::k6500at300;
            case MachineKind::PowerMacintosh4400_200: return Mac::k4400at200;
            case MachineKind::MacintoshPowerBook3400c_180: return Mac::k3400at180;
            case MachineKind::MacintoshPowerBook3400c_200: return Mac::k3400at200;
            case MachineKind::MacintoshPowerBook3400c_240: return Mac::k3400at240;
            case MachineKind::MacintoshPowerBookG3: return Mac::kPowerBookG3;
            default: return Mac::k5400at100;
        }
    }

    const MachineProfile& profile() const override { return profileFor(kind_); }
    PowerMacBoardOn<Core>& board() override { return mac_; }
    Mac& get() { return mac_; }
    Ram& ram() override { return mac_.ram(); }
    Scc* serialController() override { return &mac_.scc(); }
    // one mesh for the internal cd drive and the external port (DN ch. 2)
    ScsiBus* scsiBus() override { return &mac_.scsiBus(); }
    bool fitIdeDisk(std::vector<uint8_t> blocks) override {
        mac_.fitIdeDisk(std::move(blocks));
        return true;
    }
    AtaDisk* ideDisk() override { return mac_.ideDisk(); }
    bool attachIdeCdRom(AtapiCdRom& drive) override { return mac_.attachCdRom(drive); }
    void fitEthernet(bool fitted) override { mac_.fitEthernet(fitted); }
    void fitModemEthernet(bool fitted) override { mac_.fitModemEthernet(fitted); }
    Modem* internalModem() override { return mac_.modemCard() ? &mac_.modemCard()->modem() : nullptr; }
    void setEthernetAddress(const std::array<uint8_t, 6>& address) override {
        if (EthernetCs2Card* card = mac_.ethernetCard()) card->setStationAddress(address);
        if (ModemEthernetCard* card = mac_.modemCard()) card->setStationAddress(address);
    }
    // each card's driver refuses any other (ValidateHardware)
    std::array<uint8_t, 3> ethernetPrefix() const override {
        if (const_cast<Mac&>(mac_).modemCard()) return ModemEthernetCard::kPrefix;
        return {0x00, 0x05, 0x02};
    }
    EthernetPort* ethernet() override {
        if (mac_.modemCard()) return &mac_.modemCard()->ethernet();
        return mac_.ethernetCard() ? &mac_.ethernetCard()->controller() : MachineHost::ethernet();
    }
    void connectMonitor(const Monitor& m) override { mac_.connectMonitor(m); }
    void fitCacheSimm(bool fitted) override { mac_.fitCache(fitted); }
    FloppyDrive& internalDrive() override { return mac_.floppyDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.floppyDrive(); }
    Hertz cpuClock() const override { return modelFor(kind_).cpuClock; }

    double codecSampleRate() override {
        return double(mac_.machine().clock().masterRate()) / double(mac_.grandCentral().frameTicks());
    }
    DisplayFrame display() override {
        unsigned w = 0, h = 0;
        if (!mac_.screen(rgb_, w, h)) return DisplayFrame{};
        for (uint32_t& p : rgb_) p |= 0xFF000000u;
        return DisplayFrame{reinterpret_cast<const uint8_t*>(rgb_.data()), w, h, w * 4u, 32u, nullptr};
    }
    unsigned long long frameCount() override { return mac_.frames(); }

    // --- the pci slot's graphics card, or a powerbook's external monitor (slot 0), in a window of its own ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) override { return mac_.fitSlotCards(fits); }
    size_t slotCardCount() override { return mac_.pciCards().count() + (mac_.externalMonitorConnected() ? 1 : 0); }
    unsigned slotCardSlot(size_t i) override { return isCard(i) ? mac_.pciCards().slot(i) : 0; }
    const char* slotCardName(size_t i) override { return isCard(i) ? "PCI graphics card" : nullptr; }
    DisplayFrame slotCardDisplay(size_t i) override {
        if (isCard(i)) return mac_.pciCards().display(i, cardRgb_);
        unsigned w = 0, h = 0;
        if (!mac_.externalScreen(externalRgb_, w, h)) return DisplayFrame{};
        for (uint32_t& p : externalRgb_) p |= 0xFF000000u;
        return DisplayFrame{reinterpret_cast<const uint8_t*>(externalRgb_.data()), w, h, w * 4u, 32u, nullptr};
    }
    unsigned long long slotCardFrameCount(size_t i) override {
        return isCard(i) ? mac_.pciCards().card(i).frames() : i < slotCardCount() ? mac_.frames() : 0;
    }

    // the clock is cuda's, the parameter ram the nvram's
    uint8_t batteryParameterRam(unsigned i) override {
        return mac_.nvram()[Mac::kNvramParameterRam + (i & 0xFF)];
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        mac_.restoreBattery(seconds, nullptr);
        if (pram) std::copy_n(pram, 256, mac_.nvram().begin() + Mac::kNvramParameterRam);
    }

    // the panel's buttons, then the interrupt switch; the 6400 has the volume's two only (its DN ch. 1), the 4400 none
    static constexpr unsigned kTowerButtons = 2;
    std::vector<std::string> frontPanelButtons() override {
        if (mac_.model().lpx) return {};
        std::vector<std::string> names(Mac::kFrontPanelButtons.begin(), Mac::kFrontPanelButtons.end());
        if (!mac_.model().builtIn) return {names.begin(), names.begin() + kTowerButtons};
        names.push_back("Interrupt Button (rear panel)");
        return names;
    }
    void frontPanelButton(unsigned i, bool down) override {
        if (mac_.model().lpx || (!mac_.model().builtIn && i >= kTowerButtons)) return;
        if (i < OHare::kButtons) mac_.frontPanelButton(i, down);
        else if (i == OHare::kButtons) mac_.interruptSwitch(down);
    }

private:
    bool isCard(size_t i) { return i < mac_.pciCards().count(); }
    MachineKind kind_;
    Mac mac_;
    std::vector<uint32_t> rgb_, cardRgb_, externalRgb_;
};

using PowerMacintosh5400Host = PowerMacintosh5400BoardHost<Ppc603e>;
using PowerMacintosh6400Host = PowerMacintosh5400BoardHost<Ppc603ev>;

}  // namespace happymac
