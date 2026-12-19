// macintosh_classic.hpp - the macintosh classic, october 1990
// references: Macintosh Classic Developer Note; Designing Cards and Drivers 3e ch. 20

#pragma once

#include "happymac/machines/compact/macintosh_se.hpp"

namespace happymac {

// the se's board with a 512 KB rom (the upper half a rom disk)
// 1 MB on board plus a card; one superdrive; no pds
// the disk-speed pwm sets the screen's brightness instead
class MacintoshClassic : public MacintoshSE {
public:
    explicit MacintoshClassic(RomImage rom, size_t ramBytes = 4u * 1024u * 1024u)
        : MacintoshSE(std::move(rom), ramBytes, FloppyController::Swim,
                      "Macintosh Classic", Board::Classic) {}
};

}  // namespace happymac
