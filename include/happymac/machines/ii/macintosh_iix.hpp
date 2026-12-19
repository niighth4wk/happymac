// macintosh_iix.hpp - the macintosh iix
// references: Guide to the Macintosh Family Hardware 2e ch. 1, table 4-11

#pragma once

#include "happymac/machines/ii/macintosh_ii.hpp"

namespace happymac {

// the ii's board with a 68030 and no amu, a swim, a 68882 (GMFH ch. 1)
// one superdrive, the second bay empty; one wait state for memory
class MacintoshIIx : public MacintoshII {
public:
    explicit MacintoshIIx(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u,
                          std::vector<uint8_t> card = {},
                          unsigned cardSlot = 0x9)
        : MacintoshII(std::move(rom), ramBytes, std::move(card), cardSlot,
                      FloppyController::Swim, "Macintosh IIx",
                      Board::MacintoshIIx) {}

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshIIx);
    }
};

}  // namespace happymac
