// hosts_powerbook500.cpp - the powerbook 500 series and 190 behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/portable/macintosh_powerbook500.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createPowerbook500Host(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // a rom file holding the power manager's program, in card
        case MachineKind::MacintoshPowerBook520:
            return std::make_unique<MachineHostFor<MacintoshPowerBook520>>(
                std::move(rom), ramBytes, experimental, std::move(card), cardSlot);
        case MachineKind::MacintoshPowerBook520c:
            return std::make_unique<MachineHostFor<MacintoshPowerBook520c>>(
                std::move(rom), ramBytes, experimental, std::move(card), cardSlot);
        case MachineKind::MacintoshPowerBook540:
            return std::make_unique<MachineHostFor<MacintoshPowerBook540>>(
                std::move(rom), ramBytes, experimental, std::move(card), cardSlot);
        case MachineKind::MacintoshPowerBook540c:
            return std::make_unique<MachineHostFor<MacintoshPowerBook540c>>(
                std::move(rom), ramBytes, experimental, std::move(card), cardSlot);
        // the 190's rom downloads its power manager's program
        case MachineKind::MacintoshPowerBook190:
            return std::make_unique<MachineHostFor<MacintoshPowerBook190>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::MacintoshPowerBook190cs:
            return std::make_unique<MachineHostFor<MacintoshPowerBook190cs>>(
                std::move(rom), ramBytes, experimental);
        default:
            return nullptr;
    }
}

}  // namespace happymac
