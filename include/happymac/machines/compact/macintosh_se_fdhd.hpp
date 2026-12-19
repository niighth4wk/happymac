// macintosh_se_fdhd.hpp - the macintosh se fdhd, august 1989
// references: SWIM Chip User's Reference p. 3; Macintosh Technical Note #272 figure 6

#pragma once

#include "happymac/machines/compact/macintosh_se.hpp"

namespace happymac {

// an se with a SWIM and superdrives, and nothing else
// its own 256 KB rom; the swim fits the iwm's socket
class MacintoshSeFdhd : public MacintoshSE {
public:
    explicit MacintoshSeFdhd(RomImage rom, size_t ramBytes = 4u * 1024u * 1024u)
        : MacintoshSE(std::move(rom), ramBytes, FloppyController::Swim,
                      "Macintosh SE FDHD") {}
};

}  // namespace happymac
