// power_macintosh_6100_host.hpp - the power macintosh 6100 behind MachineHost
// references: none; the machine's own header names its sources

#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "happymac/machines/powermac/power_mac_host.hpp"
#include "happymac/machines/powermac/power_macintosh_6100.hpp"

namespace happymac {

// the pdm machines
class PowerMacintosh6100Host : public PowerMacHost {
public:
    // cuda's firmware is the card image, as the 68k cuda machines take theirs
    PowerMacintosh6100Host(RomImage rom, size_t ramBytes, std::vector<uint8_t> cudaRom,
                           MachineKind kind = MachineKind::PowerMacintosh6100)
        : kind_(kind),
          mac_(std::move(rom), std::move(cudaRom), PowerMacintosh6100::simmsFor(ramBytes), modelFor(kind)) {}
    // the pdm board each kind is
    static const PowerMacintosh6100::Model& modelFor(MachineKind kind) {
        switch (kind) {
            case MachineKind::PowerMacintosh7100: return PowerMacintosh6100::k7100;
            case MachineKind::PowerMacintosh8100: return PowerMacintosh6100::k8100;
            case MachineKind::PowerMacintosh6100_66: return PowerMacintosh6100::k6100at66;
            case MachineKind::PowerMacintosh7100_80: return PowerMacintosh6100::k7100at80;
            case MachineKind::PowerMacintosh8100_100: return PowerMacintosh6100::k8100at100;
            case MachineKind::PowerMacintosh8100_110: return PowerMacintosh6100::k8100at110;
            case MachineKind::WorkgroupServer9150_80: return PowerMacintosh6100::k9150at80;
            case MachineKind::WorkgroupServer9150_120: return PowerMacintosh6100::k9150at120;
            default: return PowerMacintosh6100::k6100;
        }
    }

    const MachineProfile& profile() const override { return profileFor(kind_); }
    Ram& ram() override { return mac_.ram(); }
    // the amic's sound output: a frame each codec period, left in the high half
    double codecSampleRate() override {
        const Tick period = mac_.amic().soundFrameTicks();
        return period ? double(mac_.machine().clock().masterRate()) / double(period) : 0;
    }
    void fitCacheSimm(bool fitted) override { mac_.fitCacheSimm(fitted); }
    Scc* serialController() override { return &mac_.scc(); }

    // the monitor on the built-in video's connector: its sense lines
    void connectMonitor(const Monitor& m) override { mac_.amic().connectMonitor(m); }

    // the card in the nubus adapter card's slot
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) override {
        mac_.fitSlotCards(fits);
        return mac_.slotCards().refused();
    }
    // the nubus cards' screens, then the pds card's
    size_t slotCardCount() override { return mac_.slotCards().screens() + (mac_.hpvCard() ? 1 : 0); }
    unsigned slotCardSlot(size_t i) override {
        if (isHpv(i)) return PowerMacintosh6100::kPdsSlot;
        return i < mac_.slotCards().screens() ? mac_.slotCards().screenSlot(i) : 0;
    }
    bool slotCardIsDisplayCard(size_t i) override {
        return i < mac_.slotCards().screens() && mac_.slotCards().displayCard(i) != nullptr;
    }
    HappyMacDisplayCard* slotDisplayCard(size_t i) override {
        return i < mac_.slotCards().screens() ? mac_.slotCards().displayCard(i) : nullptr;
    }
    const char* slotCardName(size_t i) override { return isHpv(i) ? "VRAM expansion card" : nullptr; }
    DisplayFrame slotCardDisplay(size_t i) override {
        if (isHpv(i)) {
            unsigned w = 0, h = 0;
            if (!mac_.hpvCard()->screen(cardRgb_, w, h)) return DisplayFrame{};
            for (uint32_t& p : cardRgb_) p |= 0xFF000000u;
            return DisplayFrame{reinterpret_cast<const uint8_t*>(cardRgb_.data()), w, h, w * 4u, 32u, nullptr};
        }
        if (i >= mac_.slotCards().screens()) return DisplayFrame{};
        if (HappyMacDisplayCard* d = mac_.slotCards().displayCard(i))
            return DisplayFrame{reinterpret_cast<const uint8_t*>(d->resolvedFrame()), d->width(),
                                d->height(), d->width() * 4u, 32u, nullptr};
        const NuBusCardFrame f = frameOfCard(&mac_.slotCards().card(i));
        return DisplayFrame{f.pixels, f.width, f.height, f.bytesPerLine, f.bitsPerPixel, f.palette};
    }
    unsigned long long slotCardFrameCount(size_t i) override {
        if (isHpv(i)) return mac_.hpvCard()->frames();
        return i < mac_.slotCards().screens() ? mac_.slotCards().screenFrameCount(i) : 0;
    }
    EtherTalkNbCard* slotEthernetCard() override { return mac_.slotCards().ethernetCard(); }

    // the built-in video, resolved to 32-bit words; or the card shown in its place
    DisplayFrame display() override {
        if (const long card = displayCardIndex(); card >= 0) return slotCardDisplay(size_t(card));
        unsigned w = 0, h = 0;
        if (!mac_.screen(rgb_, w, h)) return DisplayFrame{};
        for (uint32_t& p : rgb_) p |= 0xFF000000u;
        return DisplayFrame{reinterpret_cast<const uint8_t*>(rgb_.data()), w, h, w * 4u, 32u, nullptr};
    }
    unsigned long long frameCount() override {
        if (const long card = displayCardIndex(); card >= 0) return slotCardFrameCount(size_t(card));
        return mac_.frameCount();
    }

    // the 8100's internal bus is its 53CF96's, curio's then the external
    ScsiBus* scsiBus() override { return mac_.fastScsiBus() ? mac_.fastScsiBus() : &mac_.scsiBus(); }
    ScsiBus* scsiBusExternal() override { return mac_.fastScsiBus() ? &mac_.scsiBus() : nullptr; }
    FloppyDrive& internalDrive() override { return mac_.floppyDrive(); }
    FloppyDrive& floppyDrive() override { return mac_.floppyDrive(); }

    EthernetPort* ethernet() override { return &mac_.mace(); }

    Hertz cpuClock() const override { return modelFor(kind_).cpuClock; }

    PowerMacBoard& board() override { return mac_; }
    PowerMacintosh6100& get() { return mac_; }

private:
    bool isHpv(size_t i) { return mac_.hpvCard() && i == mac_.slotCards().screens(); }
    MachineKind kind_;
    PowerMacintosh6100 mac_;
    std::vector<uint32_t> rgb_, cardRgb_;
};

}  // namespace happymac
