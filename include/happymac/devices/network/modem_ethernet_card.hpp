// modem_ethernet_card.hpp - the powerbook 3400's ethernet and modem card: an o'hare, its scc, a modem and a 21041
// references: PowerBook 3400 Developer Note ("DN") ch. 3; Heathrow ERS 0.3 ("ERS") tables 7 and 8;
//             Apple's extensions "PowerBook 3400 Modem" 1.0.7 (the o'hare, the modem's pins) and
//             "PowerBook 3400/G3 Ethernet" (the serial rom); the NetBSD boot log of a 3400c, 2006

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string>

#include "happymac/machines/machine.hpp"
#include "happymac/devices/controllers/ohare.hpp"
#include "happymac/devices/network/dec21041.hpp"
#include "happymac/devices/network/ethernet_cs2_card.hpp"
#include "happymac/devices/serial/modem.hpp"
#include "happymac/devices/serial/scc.hpp"

namespace happymac {

class ModemEthernetCard {
public:
    // the card's maker's prefix; apple's driver takes no other
    static constexpr std::array<uint8_t, 3> kPrefix = {0x00, 0x00, 0x94};
    // the 21041's interrupt pin goes to the card's o'hare alone: its bit 28
    static constexpr unsigned kEthernetLine = 28 - GrandCentral::kExternal0;
    // the pins of the feature control register that run the modem here, by their ERS names:
    // the driver raises IN_USE_LED, drops SND_PWR, and then IDE_INT_EN goes low and high again
    static constexpr uint32_t kModemPower = 1u << 0, kModemPowerDown = 1u << 12, kModemRun = 1u << 5,
                              kChannelAEnable = 1u << 14, kResetScc = 1u << 25;

    struct Clocks {
        Tick dmaCommand, codec;
        double pciHz, sccHz, rtxcHz;
    };

    ModemEthernetCard(Machine& machine, const Clocks& clocks, GrandCentral::Memory memory,
                      std::function<void(const std::string&)> notBuilt)
        : machine_(machine),
          requestTransmit_(machine.addSignal("modem SCC REQA*", Combine::Exclusive, true)),
          requestReceive_(machine.addSignal("modem SCC W/REQA*", Combine::WiredAnd, true)),
          modem_(scc_, Scc::kChannelA, machine.scheduler(), machine.clock().masterRate()) {
        Scheduler& s = machine.scheduler();
        setStationAddress({kPrefix[0], kPrefix[1], kPrefix[2], 0x00, 0x00, 0x01});
        ethernet_.attach(s, machine.clock().masterRate(), clocks.pciHz, memory);
        ethernet_.onNotBuilt(notBuilt);
        ethernet_.onInterrupt([this](bool on) { ohare_.setExternal(kEthernetLine, on); });

        ohare_.attach(s, clocks.dmaCommand, clocks.codec, std::move(memory));
        ohare_.onNotBuilt(notBuilt);
        ohare_.attachWindow(GrandCentral::kSccCompatibleWindow, compatible_, 0x2, 0xFFE);
        ohare_.attachWindow(GrandCentral::kSccWindow, spaced_, 0x10, 0xFF0);
        ohare_.onFeatures([this](uint32_t v) { followFeatures(v); });

        scc_.enableExtendedAddress();
        scc_.onNotBuilt(std::move(notBuilt));
        scc_.onInterruptChange([this] {
            ohare_.setSource(GrandCentral::kSccAInterrupt, scc_.channelInterruptPending(Scc::kChannelA));
            ohare_.setSource(GrandCentral::kSccBInterrupt, scc_.channelInterruptPending(Scc::kChannelB));
        });
        scc_.attachTransmitRequest(Scc::kChannelA, requestTransmit_);
        scc_.attachWaitRequest(Scc::kChannelA, requestReceive_);
        for (Signal* line : {&requestTransmit_, &requestReceive_})
            line->observe([this](bool level) {
                if (!level) schedulePump();
            });
        for (GrandCentral::Channel c : {GrandCentral::kSccATransmit, GrandCentral::kSccAReceive})
            ohare_.onTransfer(c, [this] { schedulePump(); });
        scc_.attachClock(s, machine.clock(), clocks.sccHz, clocks.rtxcHz, clocks.rtxcHz);
        followFeatures(ohare_.featureControl());
    }

    OHare& ohare() { return ohare_; }
    Dec21041& ethernet() { return ethernet_; }
    Scc& scc() { return scc_; }
    Modem& modem() { return modem_; }

    // before power-on; the address lies as it is, first byte first
    void setStationAddress(const std::array<uint8_t, 6>& address) {
        ethernet_.serialRom().program(EthernetCs2Card::romImage(address, EthernetCs2Card::AddressBits::AsSent));
    }
    void reset() {
        for (bool on : {true, false}) scc_.reset(on);
        recovery_ = 0;
        ethernet_.reset();
        ohare_.reset();
        followFeatures(ohare_.featureControl());
    }
    std::string describe() const { return "modem card's " + ohare_.describe() + "\n    " + modem_.describe(); }

private:
    void followFeatures(uint32_t v) {
        if ((v & kResetScc) && !(features_ & kResetScc))
            for (bool on : {true, false}) scc_.reset(on);
        features_ = v;
        modem_.setReset(!(v & kModemRun));
        modem_.setPower((v & kModemPower) && !(v & kModemPowerDown));
        modem_.setConnected(v & kChannelAEnable);
    }

    // --- the modem's two channels ---
    static constexpr uint32_t kData = 0x6;
    void schedulePump() {
        if (pumpScheduled_) return;
        pumpScheduled_ = true;
        machine_.scheduler().scheduleAfter(0, [this] {
            pumpScheduled_ = false;
            pump(GrandCentral::kSccATransmit, requestTransmit_, true);
            pump(GrandCentral::kSccAReceive, requestReceive_, false);
        }, "modem DMA");
    }
    void pump(GrandCentral::Channel channel, Signal& request, bool transmits) {
        DbdmaChannel& c = ohare_.channel(channel);
        while ((transmits ? c.sends() : c.receives()) && !request.level()) {
            uint8_t b = 0;
            if (transmits && !c.take(&b, 1)) return;
            BusCycle cycle;
            cycle.size = 1;
            cycle.kind = transmits ? AccessKind::Write : AccessKind::Read;
            cycle.data = b;
            scc_.access(cycle, kData);
            b = uint8_t(cycle.data);
            if (!transmits && !c.put(&b, 1)) return;
        }
    }

    // the scc's two register spacings (Grand Central ERS 9.2); nothing here speaks localtalk,
    // so past the recovery count its logic's registers read zero
    struct SccWindow : Device {
        ModemEthernetCard& card;
        bool isSpaced;
        std::string name_ = "SCC (modem card)";
        SccWindow(ModemEthernetCard& c, bool s) : card(c), isSpaced(s) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            constexpr uint32_t kRecovery = 0x80;
            // spaced: b command, b data, a command, a data; then b and a enhanced
            static constexpr uint8_t kChip[] = {0x0, 0x4, 0x2, 0x6, 0x8, 0xA};
            const uint32_t reg = uint32_t(a), index = reg >> 4;
            if (reg < kRecovery && (!isSpaced || index < std::size(kChip))) {
                card.scc_.access(c, isSpaced ? kChip[index] : reg);
                return;
            }
            const bool write = c.kind == AccessKind::Write;
            if (write && reg == kRecovery) card.recovery_ = uint8_t(c.data);
            if (write) c.completeWrite();
            else c.completeRead(reg == kRecovery ? card.recovery_ : 0);
        }
    };

    Machine& machine_;
    OHare ohare_;
    Dec21041 ethernet_{"modem card's Ethernet (21041)"};
    Scc scc_{"modem card's SCC", 1u};
    SccWindow compatible_{*this, false}, spaced_{*this, true};
    Signal& requestTransmit_;
    Signal& requestReceive_;
    Modem modem_;
    uint32_t features_ = 0;
    uint8_t recovery_ = 0;
    bool pumpScheduled_ = false;
};

}  // namespace happymac
