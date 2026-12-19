// hosts_ii.cpp - the macintosh ii, iix and iicx behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/ii/macintosh_ii.hpp"
#include "happymac/machines/ii/macintosh_ii_fdhd.hpp"
#include "happymac/machines/ii/macintosh_iicx.hpp"
#include "happymac/machines/ii/macintosh_iix.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createIiHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        case MachineKind::MacintoshII:
            return std::make_unique<MachineHostFor<MacintoshII>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshIIFdhd:
            return std::make_unique<MachineHostFor<MacintoshIIFdhd>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshIIx:
            return std::make_unique<MachineHostFor<MacintoshIIx>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshIIcx:
            return std::make_unique<MachineHostFor<MacintoshIIcx>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        default:
            return nullptr;
    }
}

}  // namespace happymac
