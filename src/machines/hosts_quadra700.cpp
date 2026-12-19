// hosts_quadra700.cpp - the quadra 700, 900 and 950 behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/quadra/macintosh_quadra700.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createQuadra700Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        case MachineKind::MacintoshQuadra900:
            // caboose's firmware in card
            return std::make_unique<MachineHostFor<MacintoshQuadra900>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra950:
            // caboose's firmware in card
            return std::make_unique<MachineHostFor<MacintoshQuadra950>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra700:
            return std::make_unique<MachineHostFor<MacintoshQuadra700>>(
                std::move(rom), ramBytes, experimental, std::vector<uint8_t>{}, 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
