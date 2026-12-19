// hosts_lc.cpp - the lc family behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/lc/macintosh_lc.hpp"
#include "happymac/machines/lc/macintosh_lc550.hpp"
#include "happymac/machines/lc/macintosh_lc_ii.hpp"
#include "happymac/machines/lc/macintosh_lc_iii.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createLcHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // egret's firmware in card
        case MachineKind::MacintoshLC:
            return std::make_unique<MachineHostFor<MacintoshLC>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        // egret's firmware in card
        case MachineKind::MacintoshLCII:
            return std::make_unique<MachineHostFor<MacintoshLCII>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        // egret's firmware in card
        case MachineKind::MacintoshLCIII:
            return std::make_unique<MachineHostFor<MacintoshLCIII>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        // cuda's firmware in card
        case MachineKind::MacintoshLC550:
            return std::make_unique<MachineHostFor<MacintoshLC550>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshLC520:
            return std::make_unique<MachineHostFor<MacintoshLC520>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshColorClassicII:
            return std::make_unique<MachineHostFor<MacintoshColorClassicII>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
