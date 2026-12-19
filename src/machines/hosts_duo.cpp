// hosts_duo.cpp - the powerbook duos and the powerbook 150 behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/portable/macintosh_powerbook_duo.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createDuoHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // the duo's power manager program is in the machine rom
        case MachineKind::MacintoshPowerBookDuo210:
            return std::make_unique<MachineHostFor<MacintoshPowerBookDuo210>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBookDuo230:
            return std::make_unique<MachineHostFor<MacintoshPowerBookDuo230>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBookDuo250:
            return std::make_unique<MachineHostFor<MacintoshPowerBookDuo250>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBookDuo270c:
            return std::make_unique<MachineHostFor<MacintoshPowerBookDuo270c>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBookDuo280:
            return std::make_unique<MachineHostFor<MacintoshPowerBookDuo280>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBookDuo280c:
            return std::make_unique<MachineHostFor<MacintoshPowerBookDuo280c>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook150:
            return std::make_unique<MachineHostFor<MacintoshPowerBook150>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        default:
            return nullptr;
    }
}

}  // namespace happymac
