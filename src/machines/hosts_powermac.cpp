// hosts_powermac.cpp - the power macintosh 6100 behind MachineHost
// references: none; the machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/powermac/power_macintosh_6100_host.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createPowermacHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    [[maybe_unused]] Experimental experimental, std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // cuda's firmware in card
        case MachineKind::PowerMacintosh6100:
        case MachineKind::PowerMacintosh7100:
        case MachineKind::PowerMacintosh8100:
        case MachineKind::PowerMacintosh6100_66:
        case MachineKind::PowerMacintosh7100_80:
        case MachineKind::PowerMacintosh8100_100:
        case MachineKind::PowerMacintosh8100_110:
            return std::make_unique<PowerMacintosh6100Host>(std::move(rom), ramBytes, std::move(card), kind);
        default:
            return nullptr;
    }
}

}  // namespace happymac
