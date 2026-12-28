// power_macintosh_9500.hpp - the power macintosh 9500 (tsunami) and 9600
// references: Power Macintosh 9500 Developer Note ("DN"); TNT Hammerhead ASIC ERS 1.1; TNT Bandit ASIC ERS 1.0;
//             Power Macintosh 8500/7500 ERS 062-1457 ("TNT ERS"), the same chips' board registers and interrupts;
//             Apple Technote 1062, a 9500's device tree; the machine's ROM 9630C68B;
//             Power Macintosh 7300, 7600, 8600, and 9600 Computers Developer Note ("DN97")

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "happymac/machines/powermac/hammerhead_board.hpp"
#include "happymac/machines/powermac/pci_cards.hpp"

namespace happymac {

// a 604 on hammerhead's bus with its second-level cache; two bandits, three pci slots each,
// grand central on the first (DN ch. 2)
template <class Cpu>
class PowerMacintosh9500On : public HammerheadBoard<Cpu> {
    using Board = HammerheadBoard<Cpu>;

public:
    using Board::stopped; using Board::kNvramParameterRam;
    struct Model {
        const char* name;
        Hertz cpuClock;
        unsigned halfClocks;  // processor clocks in two bus clocks
        uint8_t speed;  // hammerhead's cpu speed straps, the bus clock's (Hammerhead ERS 3.2.4)
        size_t inlineCache = 0;  // on the processor card, with a 604ev; no cache on the board then
    };
    static constexpr Model k9500at120{"Power Macintosh 9500/120", 120'000'000, 6, 0x00};
    static constexpr Model k9500at132{"Power Macintosh 9500/132", 132'000'000, 6, 0x40};
    static constexpr Model k9500at150{"Power Macintosh 9500/150", 150'000'000, 6, 0x60};
    // the 604e's (DN97 tables 1-1, 1-2)
    static constexpr Model k9500at200{"Power Macintosh 9500/200", 200'000'000, 8, 0x60};
    static constexpr Model k9600at200{"Power Macintosh 9600/200", 200'000'000, 8, 0x60};
    // the 604ev on a 100 MHz bus of its own (Enhanced 8600 and 9600 DN tables 1-1, 1-2)
    static constexpr Model k9600at300{"Power Macintosh 9600/300", 300'000'000, 6, Brick::kStraps, 1u << 20};
    static constexpr Model k9600at350{"Power Macintosh 9600/350", 350'000'000, 7, Brick::kStraps, 1u << 20};
    static constexpr size_t kCacheBytes = 512u << 10;
    static constexpr unsigned kDimmSockets = 12;

    PowerMacintosh9500On(RomImage rom, std::vector<uint8_t> cudaRom, size_t ramBytes, const Model& model = k9500at120)
        : Board(model.name, std::move(rom), std::move(cudaRom), ramBytes, model.cpuClock,
                model.halfClocks, kDimmSockets, {Hammerhead::kSecondBandit, model.speed, model.inlineCache ? 0 : kCacheBytes},
                model.inlineCache) {
        configureClocks(hammerhead_.timeoutClocks(), this->busClock());
        followClock();
        configureDecoder();
        configureWiring();
        configureSecondBridge();
        attachProcessor();
    }

    Bandit& secondBandit() { return secondBandit_; }

    // --- the six pci slots (DN ch. 2) ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) {
        return cards_.fit(fits, machine_, grandCentral_, [this](const std::string& what) { stop(what); }, bandit_.bus(),
                          &secondBandit_.bus());
    }
    PciCards& pciCards() { return cards_; }

private:
    using Board::machine_; using Board::hammerhead_; using Board::grandCentral_; using Board::bandit_; using Board::stop;
    using Board::kLink; using Board::kBoxId1; using Board::configureClocks; using Board::followClock;
    using Board::configureDecoder; using Board::configureWiring; using Board::attachProcessor;
    using Board::followTimeout; using Board::resetHammerheadBoard;
    Bandit* bridgeFor(uint32_t a) override {
        if (bandit_.claims(a)) return &bandit_;
        if (secondBandit_.claims(a)) return &secondBandit_;
        followTimeout();
        return nullptr;
    }
    void resetDevices() override {
        secondBandit_.clearRegisters();
        cards_.reset();
        resetHammerheadBoard();
    }

    // --- the board registers (TNT ERS 2.7.2, 2.7.5) ---
    // mesh fitted, no video out, box id 01, no link; a slot's present pins, 11 when empty
    uint16_t boardRegister() const override { return uint16_t(~(kLink | kBoxId1) & cards_.presence(0)); }
    // the second bus's slots; nothing drives the rest
    struct SecondBoardRegister : Device {
        PowerMacintosh9500On& mac;
        std::string name_ = "second board register";
        explicit SecondBoardRegister(PowerMacintosh9500On& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::Write) c.completeWrite();
            else c.completeRead(mac.cards_.presence(PciCards::kSlotsPerBus) & (c.size == 1 ? 0xFFu : 0xFFFFu));
        }
    };

    // --- grand central's external interrupts (TNT ERS table 20; the firmware numbers
    // the second bridge's 6 and each slot's after its bridge's) ---
    static constexpr unsigned kSecondBanditLine = 6;

    void configureSecondBridge() {
        using G = GrandCentral;
        grandCentral_.attachWindow(G::kDevice2, noDac_, 0x10, 0x30);
        grandCentral_.attachWindow(G::kDevice5, secondBoardRegister_, 0x1000, 0, 2);
        secondBandit_.onNotBuilt([this](const std::string& what) { stop(what); });
        secondBandit_.onInterrupt([this](bool on) { grandCentral_.setExternal(kSecondBanditLine, on); });
    }

    Bandit secondBandit_{"Bandit 2", 2};
    typename Board::EmptyByteSelect noDac_{"no RaDACal"};
    SecondBoardRegister secondBoardRegister_{*this};
    PciCards cards_;
};
using PowerMacintosh9500 = PowerMacintosh9500On<Ppc604>;
using PowerMacintosh9600 = PowerMacintosh9500On<Ppc604e>;

}  // namespace happymac
