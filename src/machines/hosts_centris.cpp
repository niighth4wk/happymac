// hosts_centris.cpp - the centris and quadra 610, 650 and 800 behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/centris/macintosh_centris.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createCentrisHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        case MachineKind::MacintoshCentris610:
            return std::make_unique<MachineHostFor<MacintoshCentris610>>(
                std::move(rom), ramBytes, experimental, std::vector<uint8_t>{}, 0x9,
                videoRamBytes);
        case MachineKind::MacintoshCentris650:
            return std::make_unique<MachineHostFor<MacintoshCentris650>>(
                std::move(rom), ramBytes, experimental, std::vector<uint8_t>{}, 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra610:
            return std::make_unique<MachineHostFor<MacintoshQuadra610>>(
                std::move(rom), ramBytes, experimental, std::vector<uint8_t>{}, 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra650:
            return std::make_unique<MachineHostFor<MacintoshQuadra650>>(
                std::move(rom), ramBytes, experimental, std::vector<uint8_t>{}, 0x9,
                videoRamBytes);
        case MachineKind::MacintoshQuadra800:
            return std::make_unique<MachineHostFor<MacintoshQuadra800>>(
                std::move(rom), ramBytes, experimental, std::vector<uint8_t>{}, 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
