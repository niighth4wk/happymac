// hosts_portable.cpp - the portable and powerbook 100 behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/portable/macintosh_portable.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createPortableHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // the power manager's microcode in card
        case MachineKind::MacintoshPortable:
            return std::make_unique<MachineHostFor<MacintoshPortable>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        case MachineKind::MacintoshPowerBook100:
            return std::make_unique<MachineHostFor<MacintoshPowerBook100>>(
                std::move(rom), ramBytes, experimental, std::move(card),
                cardSlot);
        default:
            return nullptr;
    }
}

}  // namespace happymac
