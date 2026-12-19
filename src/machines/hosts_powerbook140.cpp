// hosts_powerbook140.cpp - the powerbook 140 to 180c behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/portable/macintosh_powerbook140.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createPowerbook140Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // the power manager's microcode in card
        case MachineKind::MacintoshPowerBook140:
            return std::make_unique<MachineHostFor<MacintoshPowerBook140>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook170:
            return std::make_unique<MachineHostFor<MacintoshPowerBook170>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook145:
            return std::make_unique<MachineHostFor<MacintoshPowerBook145>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook145B:
            return std::make_unique<MachineHostFor<MacintoshPowerBook145B>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook160:
            return std::make_unique<MachineHostFor<MacintoshPowerBook160>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook180:
            return std::make_unique<MachineHostFor<MacintoshPowerBook180>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook165:
            return std::make_unique<MachineHostFor<MacintoshPowerBook165>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        // the panel rom is fitted after construction
        case MachineKind::MacintoshPowerBook165c:
            return std::make_unique<MachineHostFor<MacintoshPowerBook165c>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook180c:
            return std::make_unique<MachineHostFor<MacintoshPowerBook180c>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        default:
            return nullptr;
    }
}

}  // namespace happymac
