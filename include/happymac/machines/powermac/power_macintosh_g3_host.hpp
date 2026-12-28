// power_macintosh_g3_host.hpp - the power macintosh g3 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <algorithm>
#include <utility>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_g3.hpp"

namespace happymac {

class PowerMacintoshG3Host : public PowerMacHostOn<Ppc750> {
public:
    using Mac = PowerMacintoshG3;
    using Board = PowerMacHostOn<Ppc750>;
    PowerMacintoshG3Host(RomImage rom, size_t ramBytes, size_t graphicsBytes, std::vector<uint8_t> cudaRom, MachineKind kind)
        : kind_(kind), mac_(std::move(rom), std::move(cudaRom), ramBytes,
               graphicsBytes ? graphicsBytes : profileFor(kind).videoRamSizes[0], modelFor(kind)) {}
    static const Mac::Model& modelFor(MachineKind kind) {
        switch (kind) {
            case MachineKind::PowerMacintoshG3_266: return Mac::kAt266;
            case MachineKind::PowerMacintoshG3_300: return Mac::kAt300;
            case MachineKind::PowerMacintoshG3_333: return Mac::kAt333;
            case MachineKind::PowerMacintoshG3AllInOne_233: return Mac::kAllInOneAt233;
            case MachineKind::PowerMacintoshG3AllInOne_266: return Mac::kAllInOneAt266;
            default: return Mac::kAt233;
        }
    }

    const MachineProfile& profile() const override { return profileFor(kind_); }
    PowerMacBoardOn<Ppc750>& board() override { return mac_; }
    Mac& get() { return mac_; }
    Ram& ram() override { return mac_.grackle().ram(); }
    Scc* serialController() override { return &mac_.scc(); }
    ScsiBus* scsiBus() override { return &mac_.scsiBus(); }
    bool fitIdeDisk(std::vector<uint8_t> blocks) override {
        mac_.fitIdeDisk(std::move(blocks));
        return true;
    }
    AtaDisk* ideDisk() override { return mac_.ideDisk(); }
    bool attachIdeCdRom(AtapiCdRom& drive) override {
        mac_.attachCdRom(drive);
        return true;
    }
    EthernetPort* ethernet() override { return &mac_.ethernet(); }
    void setEthernetAddress(const std::array<uint8_t, 6>& a) override { mac_.ethernet().setStationAddress(a); }
    void connectMonitor(const Monitor& m) override { mac_.connectMonitor(m); }
    void fitAvCard() override { mac_.fitAvCard(); }
    bool connectVideoInput(VideoSource* source) override {
        if (!mac_.avCard()) return false;
        mac_.avCard()->decoder().connect(source);
        return true;
    }
    // the av card's switches stand between the cd or the microphone and the codec
    bool attachCdAudio(const ScsiCdRom& drive) override {
        board().attachCdAudio([this, &drive](Tick from, Tick to) {
            const ScsiCdRom::AudioFrame f = drive.audioOutput(from, to);
            if (mac_.avCard() && !mac_.avCard()->cdHeard()) return Awacs::Analog{};
            return Awacs::Analog{f.left, f.right};
        });
        return true;
    }
    bool plugSoundInput(std::function<double()> level) override {
        if (!level || !mac_.avCard()) return Board::plugSoundInput(std::move(level));
        return Board::plugSoundInput([this, level = std::move(level)] { return level() * mac_.avCard()->microphoneGain(); });
    }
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
    unsigned long long frameCount() override { return mac_.rage().frames(); }

    // --- the pci slots' graphics cards, each in a window of its own ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) override { return mac_.fitSlotCards(fits); }
    size_t slotCardCount() override { return mac_.pciCards().count(); }
    unsigned slotCardSlot(size_t i) override { return i < slotCardCount() ? mac_.pciCards().slot(i) : 0; }
    const char* slotCardName(size_t) override { return "PCI graphics card"; }
    DisplayFrame slotCardDisplay(size_t i) override { return mac_.pciCards().display(i, cardRgb_); }
    unsigned long long slotCardFrameCount(size_t i) override {
        return i < slotCardCount() ? mac_.pciCards().card(i).frames() : 0;
    }

    // the clock is cuda's, the parameter ram the nvram's
    uint8_t batteryParameterRam(unsigned i) override { return mac_.nvram()[Mac::kNvramParameterRam + (i & 0xFF)]; }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        mac_.restoreBattery(seconds, nullptr);
        if (pram) std::copy_n(pram, 256, mac_.nvram().begin() + Mac::kNvramParameterRam);
    }

private:
    MachineKind kind_;
    Mac mac_;
    std::vector<uint32_t> rgb_, cardRgb_;
};

}  // namespace happymac
