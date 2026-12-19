// hosts_av.cpp - the quadra 840av and centris 660av behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/quadra/macintosh_quadra840av.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createAvHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // cuda's firmware in card
        case MachineKind::MacintoshQuadra840AV:
            return std::make_unique<MachineHostFor<MacintoshQuadra840AV>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshCentris660AV:
            return std::make_unique<MachineHostFor<MacintoshCentris660AV>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
