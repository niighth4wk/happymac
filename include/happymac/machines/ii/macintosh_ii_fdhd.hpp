// macintosh_ii_fdhd.hpp - a macintosh ii with the fdhd upgrade kit
// references: Service Technical Procedures, Macintosh Family Vol. Two (072-0228) sec. 5.15

#pragma once

#include "happymac/machines/ii/macintosh_ii.hpp"

namespace happymac {

// the kit: new 512K roms, a SWIM for the IWM, a superdrive added
// the 800K drive stays; everything else is the ii's
class MacintoshIIFdhd : public MacintoshII {
public:
    explicit MacintoshIIFdhd(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u,
                             std::vector<uint8_t> card = {},
                             unsigned cardSlot = 0x9)
        : MacintoshII(std::move(rom), ramBytes, std::move(card), cardSlot,
                      FloppyController::Swim, "Macintosh II FDHD") {}

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshIIFdhd);
    }
};

}  // namespace happymac
