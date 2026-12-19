// macintosh_iicx.hpp - the macintosh iicx
// references: Guide to the Macintosh Family Hardware 2e ch. 1-3

#pragma once

#include "happymac/machines/ii/macintosh_ii.hpp"

namespace happymac {

// the iix's board with three slots ($9-$B) and an external port
// CPU.ID1 is high: the one difference the rom sees
class MacintoshIIcx : public MacintoshII {
public:
    explicit MacintoshIIcx(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u,
                           std::vector<uint8_t> card = {},
                           unsigned cardSlot = 0x9)
        : MacintoshII(std::move(rom), ramBytes, std::move(card), cardSlot,
                      FloppyController::Swim, "Macintosh IIcx",
                      Board::MacintoshIIcx) {}

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshIIcx);
    }
};

}  // namespace happymac
