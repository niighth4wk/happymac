// hosts_compact.cpp - the plus and its predecessors, the se and the classic behind MachineHost
// references: none; each machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/machine_host_for.hpp"
#include "happymac/machines/compact/macintosh_128k.hpp"
#include "happymac/machines/compact/macintosh_512k.hpp"
#include "happymac/machines/compact/macintosh_512ke.hpp"
#include "happymac/machines/compact/macintosh_classic.hpp"
#include "happymac/machines/compact/macintosh_plus.hpp"
#include "happymac/machines/compact/macintosh_se.hpp"
#include "happymac/machines/compact/macintosh_se_fdhd.hpp"
#include "happymac/machines/other/macintosh_twiggy.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createCompactHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    Experimental experimental, [[maybe_unused]] std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, [[maybe_unused]] size_t videoRamBytes) {
    switch (kind) {
        case MachineKind::MacintoshPlus:
            return std::make_unique<MachineHostFor<MacintoshPlus>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::MacintoshSE:
            return std::make_unique<MachineHostFor<MacintoshSE>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::MacintoshSeFdhd:
            return std::make_unique<MachineHostFor<MacintoshSeFdhd>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::MacintoshClassic:
            return std::make_unique<MachineHostFor<MacintoshClassic>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::Macintosh128K:
            return std::make_unique<MachineHostFor<Macintosh128K>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::MacintoshTwiggy:
            return std::make_unique<MachineHostFor<MacintoshTwiggy>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::Macintosh512K:
            return std::make_unique<MachineHostFor<Macintosh512K>>(
                std::move(rom), ramBytes, experimental);
        case MachineKind::Macintosh512Ke:
            return std::make_unique<MachineHostFor<Macintosh512Ke>>(
                std::move(rom), ramBytes, experimental);
        default:
            return nullptr;
    }
}

}  // namespace happymac
