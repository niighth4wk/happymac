// hosts_ii_late.cpp - the iici, iisi and iifx behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/machines/ii/macintosh_iifx.hpp"
#include "happymac/machines/ii/macintosh_iisi.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createIiLateHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // egret's firmware in card
        case MachineKind::MacintoshIIsi:
            return std::make_unique<MachineHostFor<MacintoshIIsi>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        // the iici's video is on its board: no card
        case MachineKind::MacintoshIIci:
            return std::make_unique<MachineHostFor<MacintoshIIci>>(
                std::move(rom), ramBytes, experimental);
        // the iifx's video card rom in card, for cardSlot
        case MachineKind::MacintoshIIfx:
            return std::make_unique<MachineHostFor<MacintoshIIfx>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        default:
            return nullptr;
    }
}

}  // namespace happymac
