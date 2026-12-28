// powerbook_3400_host.hpp - the pci powerbooks behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/cpu/ppc/ppc750.hpp"
#include "happymac/machines/powermac/power_macintosh_5400_host.hpp"

namespace happymac {

// the 5400's board with a power management unit in cuda's place
template <class Core> class PciPowerBookHost : public PowerMacintosh5400BoardHost<Core> {
public:
    using Base = PowerMacintosh5400BoardHost<Core>;
    PciPowerBookHost(RomImage rom, size_t ramBytes, MachineKind kind) : Base(std::move(rom), ramBytes, {}, kind) {}

    Egret* egretChip() override { return nullptr; }
    std::vector<std::string> frontPanelButtons() override {
        return {PowerBookPower::kButtonNames.begin(), PowerBookPower::kButtonNames.end()};
    }
    void frontPanelButton(unsigned n, bool down) override { power().button(n, down); }

    bool monitorPlugsIn() override { return true; }

    // --- the bay ---
    using Bay = typename Base::Mac::BayModule;
    std::vector<std::string> expansionBayModules() override {
        return {"Empty", "Floppy Drive Module", "IDE Module", "CD-ROM Drive Module"};
    }
    size_t expansionBayModule() override { return size_t(this->get().bayModule()); }
    void setExpansionBayModule(size_t i) override {
        if (i < 4) this->get().setBayModule(Bay(i));
    }
    bool fitBayIdeDisk(std::vector<uint8_t> blocks) override {
        this->get().fitBayIdeDisk(std::move(blocks));
        return true;
    }
    AtaDisk* bayIdeDisk() override { return this->get().bayIdeDisk(); }
    ScsiCdRom* bayCdRom() override { return this->get().bayCdRom(); }

    // --- the pc card sockets ---
    unsigned pcCardSockets() override { return Pci1130::kSockets; }
    bool insertPcCard(unsigned socket, std::vector<uint8_t> image, PcCardKind kind) override {
        return this->get().insertPcCard(socket, std::move(image), kind);
    }
    void removePcCard(unsigned socket) override { this->get().removePcCard(socket); }
    PcCard* pcCard(unsigned socket) override { return this->get().pcCard(socket); }
    std::string pcCardReport(unsigned socket) override {
        const PcCard* card = this->get().pcCard(socket);
        return card ? card->describe() + (this->get().pcCardIn(socket) ? "" : ", ejected") : std::string();
    }
    void onPcCardEjected(std::function<void(unsigned)> f) override { this->get().onPcCardEjected(std::move(f)); }

    // --- power ---
    void connectScsiDiskAdapter(bool connected) override { this->get().connectScsiDiskAdapter(connected); }
    bool asleep() override { return power().asleep(); }
    void setPowerAdapter(bool connected) override { power().setAdapter(connected); }
    void setBatteryPack(bool fitted, double charge) override {
        power().battery().setFitted(fitted);
        if (charge >= 0) power().battery().setCharge(charge);
    }
    std::string batteryReport() override {
        DuoBattery& b = power().battery();
        char text[120];
        std::snprintf(text, sizeof text, "battery %s, charge %.1f%%, %u counts, %.1f C",
                      b.fitted() ? "fitted" : "out", b.charge() * 100.0, b.voltageCounts(), b.celsius());
        return text;
    }
    // the clock and the parameter ram are the unit's
    uint8_t batteryParameterRam(unsigned i) override { return power().chip().parameterRam(i); }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override { this->get().restoreBattery(seconds, pram); }
    uint32_t batterySeconds() override { return power().chip().seconds(); }

private:
    PowerBookPower& power() { return *this->get().powerBookPower(); }
};

using PowerBook3400Host = PciPowerBookHost<Ppc603ev>;
using PowerBookG3Host = PciPowerBookHost<Ppc750>;

}  // namespace happymac
