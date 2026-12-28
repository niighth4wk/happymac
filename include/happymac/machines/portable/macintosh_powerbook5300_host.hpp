// macintosh_powerbook5300_host.hpp - the macintosh powerbook 5300 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/machines/portable/macintosh_powerbook5300.hpp"
#include "happymac/machines/powermac/power_mac_host.hpp"

namespace happymac {

template <class Cpu>
class MacintoshPowerBook5300BoardHost : public PowerPcHost {
public:
    using Board = MacintoshPowerBook5300Board<Cpu>;
    using Model = typename Board::Model;
    MacintoshPowerBook5300BoardHost(RomImage rom, size_t ramBytes, MachineKind kind)
        : mac_(std::move(rom), ramBytes, modelOf(kind)) {}

    Board& get() { return mac_; }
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

    double codecSampleRate() override { return mac_.codec().sampleRate(); }
    void onCodecSample(std::function<void(int16_t, int16_t)> sink) override { mac_.codec().onSample(std::move(sink)); }
    Via* secondVia() override { return &mac_.via2(); }
    // docked, the ports on the outside are the dock's (DN2300 ch. 3)
    Scc* serialController() override { return mac_.dock() ? &mac_.dock()->scc() : &mac_.scc(); }
    ScsiBus* scsiBus() override { return mac_.scsiBusOrNull(); }
    FloppyDrive& internalDrive() override { return mac_.internalDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.internalDrive(); }

    // --- the panel and the video card ---
    // a docked duo shows only the dock's monitor
    DisplayFrame display() override {
        if (DuoDock* dock = mac_.dock()) return frameOf(dock->video());
        return DisplayFrame{mac_.panelPixels(), mac_.panelWidth(), mac_.panelHeight(), mac_.panelBytesPerLine(),
                            mac_.panelBitsPerPixel(), mac_.panelPalette()};
    }
    unsigned long long frameCount() override {
        return mac_.dock() ? mac_.dock()->video().frameCount() : mac_.panelFrames();
    }
    void fitVideoCard(bool fitted) override { mac_.fitVideoCard(fitted); }
    void connectMonitor(const Monitor& m) override {
        if (DuoDock* dock = mac_.dock()) dock->video().connectMonitor(m);
        else mac_.connectMonitor(m);
    }
    // the 603e has no coprocessor interface, so the dock's 68882 does nothing
    bool fitDock(const std::vector<uint8_t>& rom, bool vramSimm, bool) override {
        if (!mac_.profile().dockOption) return false;
        mac_.fitDock(rom, vramSimm);
        return true;
    }
    ScsiBus* scsiBusExternal() override { return mac_.dock() ? &mac_.dock()->scsiBus() : nullptr; }
    size_t slotCardCount() override {
        return mac_.videoCardFitted() && mac_.externalVideo().monitorConnected() ? 1 : 0;
    }
    unsigned slotCardSlot(size_t i) override { return i == 0 ? ExternalVideoController::kSlot : 0; }
    DisplayFrame slotCardDisplay(size_t i) override {
        return i == 0 ? frameOf(mac_.externalVideo()) : DisplayFrame{};
    }
    unsigned long long slotCardFrameCount(size_t i) override {
        return i == 0 ? mac_.externalVideo().frameCount() : 0;
    }

    // --- the bay and the ide disks ---
    bool fitIdeDisk(std::vector<uint8_t> blocks) override {
        mac_.fitIdeDisk(std::move(blocks));
        return true;
    }
    AtaDisk* ideDisk() override { return mac_.ideDisk(); }
    std::vector<std::string> expansionBayModules() override {
        std::vector<std::string> names = {"Empty", "Floppy Drive Module", "IDE Module"};
        if (mac_.bayCdRom()) names.push_back("CD-ROM Drive Module");
        return names;
    }
    ScsiCdRom* bayCdRom() override { return mac_.bayCdRom(); }
    size_t expansionBayModule() override { return size_t(mac_.bayModule()); }
    void setExpansionBayModule(size_t i) override {
        if (i < 3 || (i == 3 && mac_.bayCdRom())) mac_.setBayModule(WhitneyBoard::BayModule(i));
    }
    bool fitBayIdeDisk(std::vector<uint8_t> blocks) override {
        mac_.fitBayIdeDisk(std::move(blocks));
        return true;
    }
    AtaDisk* bayIdeDisk() override { return mac_.bayIdeDisk(); }

    // --- the pc card sockets and their buttons ---
    unsigned pcCardSockets() override { return mac_.pcCardSockets(); }
    bool insertPcCard(unsigned socket, std::vector<uint8_t> image, PcCardKind kind) override {
        return mac_.insertPcCard(socket, std::move(image), kind);
    }
    void removePcCard(unsigned socket) override { mac_.removePcCard(socket); }
    PcCard* pcCard(unsigned socket) override { return mac_.pcCard(socket); }
    std::string pcCardReport(unsigned socket) override {
        const PcCard* card = mac_.pcCard(socket);
        return card ? card->describe() + (mac_.pcCardIn(socket) ? "" : ", ejected") : std::string();
    }
    void onPcCardEjected(std::function<void(unsigned)> f) override { mac_.onPcCardEjected(std::move(f)); }
    std::vector<std::string> frontPanelButtons() override {
        if (!mac_.pcCardSockets()) return {};
        return {WhitneyBoard::kButtonNames.begin(), WhitneyBoard::kButtonNames.end()};
    }
    void frontPanelButton(unsigned n, bool down) override { mac_.button(n, down); }

    // --- power ---
    void powerOn() override { mac_.powerOn(); }
    bool supplyOn() override { return mac_.supplyOn(); }
    bool asleep() override { return mac_.asleep(); }
    void powerKey(bool down) override { mac_.powerKey(down); }
    void setPowerAdapter(bool connected) override { mac_.setChargerConnected(connected); }
    void setBatteryPack(bool fitted, double charge) override {
        mac_.setBatteryFitted(fitted);
        if (charge >= 0) mac_.setBatteryCharge(charge);
    }
    std::string batteryReport() override {
        DuoBattery& b = mac_.battery();
        char text[120];
        std::snprintf(text, sizeof text, "battery %s, charge %.1f%%, %u counts, %.1f C",
                      b.fitted() ? "fitted" : "out", b.charge() * 100.0, b.voltageCounts(), b.celsius());
        return text;
    }
    uint8_t batteryParameterRam(unsigned i) override { return mac_.batteryParameterRam(i); }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override { mac_.restoreBattery(seconds, pram); }
    uint32_t batterySeconds() override { return mac_.batterySeconds(); }

    void key(uint8_t transitionCode, bool down) override { mac_.key(transitionCode, down); }
    void moveMouse(int dx, int dy) override { mac_.moveMouse(dx, dy); }
    void setMouseButton(bool down) override { mac_.setMouseButton(down); }

private:
    static DisplayFrame frameOf(const ExternalVideoController& v) {
        if (v.frameWidth() == 0) return DisplayFrame{};
        return DisplayFrame{reinterpret_cast<const uint8_t*>(v.frame()), v.frameWidth(), v.frameHeight(),
                            v.frameWidth() * 4u, 32u, nullptr};
    }
    static Model modelOf(MachineKind kind) {
        switch (kind) {
        case MachineKind::MacintoshPowerBook5300cs: return Model::Pb5300cs;
        case MachineKind::MacintoshPowerBook5300c: return Model::Pb5300c;
        case MachineKind::MacintoshPowerBook5300ce: return Model::Pb5300ce;
        case MachineKind::MacintoshPowerBookDuo2300c: return Model::Duo2300c;
        case MachineKind::MacintoshPowerBook1400cs_117: return Model::Pb1400cs;
        case MachineKind::MacintoshPowerBook1400c_117: return Model::Pb1400c;
        case MachineKind::MacintoshPowerBook1400cs_133: return Model::Pb1400cs133;
        case MachineKind::MacintoshPowerBook1400c_133: return Model::Pb1400c133;
        case MachineKind::MacintoshPowerBook1400cs_166: return Model::Pb1400cs166;
        case MachineKind::MacintoshPowerBook1400c_166: return Model::Pb1400c166;
        default: return Model::Pb5300;
        }
    }
    Board mac_;
};

using MacintoshPowerBook5300Host = MacintoshPowerBook5300BoardHost<Ppc603e>;
using MacintoshPowerBook1400_166Host = MacintoshPowerBook5300BoardHost<Ppc603ev>;

}  // namespace happymac
