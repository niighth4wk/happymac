// macintosh_se30.hpp - the macintosh se/30
// references: Guide to the Macintosh Family Hardware 2e ch. 1, 9

#pragma once

#include "happymac/machines/ii/macintosh_ii.hpp"

namespace happymac {

// a iix's logic in a compact case, video on the board (GMFH ch. 1)
// video in slot $E's space; vPage2 on VIA1 PA6; no nubus
// the video rom is its own chip, chosen in settings
class MacintoshSE30 : public MacintoshII {
public:
    explicit MacintoshSE30(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u,
                           std::vector<uint8_t> videoRom = {},
                           unsigned /*unused*/ = 0)
        : MacintoshII(std::move(rom), ramBytes, {}, 0x9,
                      FloppyController::Swim, "Macintosh SE/30",
                      Board::MacintoshSE30, std::move(videoRom)) {}

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshSE30);
    }

    // what the host draws: the built-in screen
    ClassicVideo& video() { return *builtInVideo(); }
};

}  // namespace happymac
