// hosts_quadra605.cpp - the quadra 605 and 630 families behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/quadra/macintosh_quadra605.hpp"
#include "happymac/machines/quadra/macintosh_quadra630.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createQuadra605Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // cuda's firmware in card
        case MachineKind::MacintoshLC475:
            return std::make_unique<MachineHostFor<MacintoshLC475>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra605:
            return std::make_unique<MachineHostFor<MacintoshQuadra605>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshLC575:
            return std::make_unique<MachineHostFor<MacintoshLC575>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        // cuda's firmware in card
        case MachineKind::MacintoshLC630:
            return std::make_unique<MachineHostFor<MacintoshLC630>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra630:
            return std::make_unique<MachineHostFor<MacintoshQuadra630>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshLC580:
            return std::make_unique<MachineHostFor<MacintoshLC580>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
