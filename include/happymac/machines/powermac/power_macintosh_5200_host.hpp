// power_macintosh_5200_host.hpp - the power macintosh 5200, 6200 and 5260 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <array>
#include <string>
#include <utility>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_5200.hpp"

namespace happymac {

template <class Mac> class PowerMacintosh5200BoardHost : public PowerPcHost {
public:
    // cuda's firmware is the card image, as the 68k cuda machines take theirs
    PowerMacintosh5200BoardHost(RomImage rom, size_t ramBytes, size_t vramBytes, std::vector<uint8_t> cudaRom,
                                const typename Mac::Model& model)
        : mac_(std::move(rom), ramBytes, vramBytes, std::move(cudaRom), model) {}

    Mac& get() { return mac_; }
    const MachineProfile& profile() const override { return mac_.profile(); }
    Machine& machine() override { return mac_.machine(); }
    PpcProcessor& ppc() override { return mac_.cpu(); }
    AdbWire& adbWire() override { return mac_.adbWire(); }
    AdbMouse& adbMouse() override { return mac_.adbMouse(); }
    void setInstructionBatches(bool on) override { mac_.setInstructionBatches(on); }
    void setTranslatedBlocks(bool on) override { mac_.setTranslatedBlocks(on); }
    void setEstimatedTiming(bool on) override { mac_.setEstimatedTiming(on); }
    bool processorHalted() override { return mac_.processorHalted(); }
    std::string stopReason() override { return mac_.stopReason(); }
    unsigned long long runFrame(ProcessorPace& pace, Tick, Tick until, AfterStep afterStep, void* context) override {
        return runBoard(mac_, pace, until, afterStep, context);
    }
    Hertz cpuClock() const override { return mac_.cpuClock(); }
    Ram& ram() override { return mac_.ram(); }

    AppleSoundChip* soundChip() override { return &mac_.sound(); }
    void plugHeadphones(bool plugged) override { mac_.plugHeadphones(plugged); }
    const std::vector<Dfac2::Transfer>* iicTransfers() override { return &mac_.dfac().transfers(); }
    Via* secondVia() override { return &mac_.via2(); }
    Scc* serialController() override { return &mac_.scc(); }
    Egret* egretChip() override { return &mac_.egret(); }
    void setMicrocontrollerRunAhead(bool on) override { mac_.setMicrocontrollerRunAhead(on); }

    DisplayFrame display() override {
        if (mac_.screenPixels() == nullptr) return DisplayFrame{};
        return DisplayFrame{mac_.screenPixels(), mac_.screenWidth(), mac_.screenHeight(),
                            mac_.rowBytes(), mac_.bitsPerPixel(), mac_.paletteForDepth()};
    }
    unsigned long long frameCount() override { return mac_.valkyrie().verticalInterrupts(); }

    uint8_t batteryParameterRam(unsigned i) override { return mac_.egret().parameterRam(i); }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override { mac_.restoreBattery(seconds, pram); }
    uint32_t batterySeconds() override { return mac_.batterySeconds(); }

    ScsiBus* scsiBus() override { return mac_.scsiBusOrNull(); }
    bool fitIdeDisk(std::vector<uint8_t> blocks) override {
        mac_.fitIdeDisk(std::move(blocks));
        return true;
    }
    AtaDisk* ideDisk() override { return mac_.ideDisk(); }
    FloppyDrive& internalDrive() override { return mac_.internalDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.internalDrive(); }
    void fitEthernet(bool fitted) override { mac_.fitEthernet(fitted); }
    bool fitPdsCard(const std::vector<uint8_t>& rom, const std::array<uint8_t, 6>& address) override {
        return mac_.fitPdsCard(rom, address);
    }
    Sonic* pdsSonic() override { return mac_.pdsCard() ? &mac_.pdsCard()->sonic() : nullptr; }
    void setEthernetAddress(const std::array<uint8_t, 6>& address) override { mac_.setStationAddress(address); }
    EthernetPort* ethernet() override {
        return mac_.ethernetFitted() ? &mac_.sonic() : MachineHost::ethernet();
    }

    void powerOn() override { mac_.powerOn(); }
    bool supplyOn() override { return mac_.supplyOn(); }
    void powerKey(bool down) override { mac_.powerKey(down); }
    void connectMonitor(const Monitor& m) override { mac_.connectMonitor(m); }
    std::vector<std::string> frontPanelButtons() override {
        if (!mac_.model().builtIn) return {};
        return {Mac::kFrontPanelButtons.begin(), Mac::kFrontPanelButtons.end()};
    }
    void frontPanelButton(unsigned i, bool down) override { mac_.frontPanelButton(i, down); }
    void key(uint8_t transitionCode, bool down) override { mac_.key(transitionCode, down); }
    void moveMouse(int dx, int dy) override { mac_.moveMouse(dx, dy); }
    void setMouseButton(bool down) override { mac_.setMouseButton(down); }

private:
    Mac mac_;
};

using PowerMacintosh5200Host = PowerMacintosh5200BoardHost<PowerMacintosh5200>;
using PowerMacintosh5260Host = PowerMacintosh5200BoardHost<PowerMacintosh5260>;

}  // namespace happymac
