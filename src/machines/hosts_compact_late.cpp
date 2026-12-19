// hosts_compact_late.cpp - the se/30, classic ii, color classic and macintosh tv behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/compact/macintosh_classic_ii.hpp"
#include "happymac/machines/compact/macintosh_color_classic.hpp"
#include "happymac/machines/compact/macintosh_se30.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createCompactLateHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // egret's firmware in card
        case MachineKind::MacintoshClassicII:
            return std::make_unique<MachineHostFor<MacintoshClassicII>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        // the se/30's video declaration rom in card
        case MachineKind::MacintoshSE30:
            return std::make_unique<MachineHostFor<MacintoshSE30>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        // cuda's firmware in card
        case MachineKind::MacintoshColorClassic:
            return std::make_unique<MachineHostFor<MacintoshColorClassic>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshTV:
            return std::make_unique<MachineHostFor<MacintoshTV>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
