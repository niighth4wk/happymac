// pci_cards.hpp - the cards in a power macintosh's pci slots
// references: Power Macintosh 7200, 7500/8500 and 9500 developer notes ch. 2;
//             the ROM's slot nodes for the interrupt lines

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "happymac/devices/expansion/pci.hpp"
#include "happymac/devices/controllers/grand_central.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/video/mach64.hpp"
#include "happymac/machines/machine_host.hpp"

namespace happymac {

class PciCards {
public:
    // slots A1, B1, C1, then D2, E2, F2 on the second bus: $A to $F
    static constexpr unsigned kFirstSlot = 0xA, kSlots = 6, kSlotsPerBus = 3, kFirstIdsel = 13;
    // the graphics card's memory, doubled by its expansion (9500 DN ch. 2)
    static constexpr size_t kGraphicsVram = 2u << 20;
    // grand central's external interrupts for the slots
    static constexpr unsigned slotLine(unsigned n) { return n < kSlotsPerBus ? 3 + n : 7 + n - kSlotsPerBus; }

    // before power-on; the slots whose card is not one that is built. slotCount: a bus's;
    // lines: the slots' external interrupts, where not grand central's
    std::vector<unsigned> fit(const std::vector<NuBusFit>& fits, Machine& machine, GrandCentral& io,
                              std::function<void(const std::string&)> notBuilt, PciBus& first,
                              PciBus* second = nullptr, unsigned slotCount = kSlotsPerBus,
                              std::span<const unsigned> lines = {}) {
        std::vector<unsigned> refused;
        for (const NuBusFit& f : fits) {
            const unsigned n = f.slot - kFirstSlot, slots = second ? kSlots : slotCount;
            if (n >= slots || cards_[n] || pciRomIdentity(f.declarationRom) != Mach64::kIdentity) {
                refused.push_back(f.slot);
                continue;
            }
            auto card = std::make_unique<Mach64>(
                std::string("graphics card in PCI slot ") + char('A' + n),
                Mach64::Fitting{f.declarationRom, f.vramSimms ? 2 * kGraphicsVram : kGraphicsVram});
            if (f.monitor) card->connectMonitor(*f.monitor);
            card->onNotBuilt(notBuilt);
            card->attachClock(machine);
            const unsigned line = n < lines.size() ? lines[n] : slotLine(n);
            card->onInterrupt([&io, line](bool on) { io.setExternal(line, on); });
            (n < kSlotsPerBus ? first : *second).attach(*card, kFirstIdsel + n % kSlotsPerBus);
            cards_[n] = std::move(card);
            fitted_.push_back(n);
        }
        return refused;
    }
    void reset() {
        for (unsigned n : fitted_) cards_[n]->reset();
    }
    // a bus's present pins, its first slot in the low bits: 00 a card of up to 7.5 W
    uint16_t presence(unsigned firstSlot) const {
        unsigned v = 0xFFFF;
        for (unsigned i = 0; i < kSlotsPerBus; ++i)
            if (cards_[firstSlot + i]) v &= ~(3u << (2 * i));
        return uint16_t(v);
    }

    // --- the fitted cards, in the order fitted ---
    size_t count() const { return fitted_.size(); }
    unsigned slot(size_t i) const { return kFirstSlot + fitted_[i]; }
    Mach64& card(size_t i) { return *cards_[fitted_[i]]; }
    DisplayFrame display(size_t i, std::vector<uint32_t>& rgb) {
        unsigned w = 0, h = 0;
        if (i >= count() || !card(i).screen(rgb, w, h)) return DisplayFrame{};
        for (uint32_t& p : rgb) p |= 0xFF000000u;
        return DisplayFrame{reinterpret_cast<const uint8_t*>(rgb.data()), w, h, w * 4u, 32u, nullptr};
    }

private:
    std::array<std::unique_ptr<Mach64>, kSlots> cards_;
    std::vector<unsigned> fitted_;
};

}  // namespace happymac
