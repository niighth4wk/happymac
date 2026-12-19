// hosts_iivx.cpp - the iivx, iivi and performa 600 behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/ii/macintosh_iivi.hpp"
#include "happymac/machines/ii/macintosh_iivx.hpp"
#include "happymac/machines/ii/macintosh_performa600.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createIivxHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        // egret's firmware in card
        case MachineKind::MacintoshIIvx:
            return std::make_unique<MachineHostFor<MacintoshIIvx>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshIIvi:
            return std::make_unique<MachineHostFor<MacintoshIIvi>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        case MachineKind::MacintoshPerforma600:
            return std::make_unique<MachineHostFor<MacintoshPerforma600>>(
                std::move(rom), ramBytes, experimental, std::move(card), 0x9,
                videoRamBytes);
        default:
            return nullptr;
    }
}

}  // namespace happymac
