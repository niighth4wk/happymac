// macintosh_twiggy.hpp - the macintosh prototype with the twiggy drive, 1983
// references: the prototype's ROM; Lisa Theory of Operations (Kato's copy); US patent 4,466,033

#pragma once

#include "happymac/machines/experimental.hpp"
#include "happymac/machines/compact/classic_board.hpp"

namespace happymac {

// the 128k's board with the prototype's 64 KB rom and a twiggy drive
// the drive and the disk-speed seed (11, not 30) are all that differ
class MacintoshTwiggy : public ClassicBoard {
public:
    static constexpr size_t kRamSize = 128u * 1024u;
    static constexpr size_t kRomSize = 64u * 1024u;

    static bool ramSizeIsPermitted(size_t bytes) { return bytes == kRamSize; }

    static ClassicBoardSpec spec(Experimental experimental = {}) {
        (void)experimental;
        ClassicBoardSpec s;
        s.name = "Twiggy";
        s.kind = MachineKind::MacintoshTwiggy;
        s.romSize = kRomSize;
        s.romSignificant = 0xF00000;
        s.hasScsi = false;
        s.doubleSidedDrive = true;
        s.twiggyDrive = true;
        s.diskSpeedSeed = AnalogSignalGenerator::kTwiggySeed;
        s.ramRows = {{kRamSize, 0, 0}};
        return s;
    }

    explicit MacintoshTwiggy(RomImage rom, size_t ramBytes = kRamSize,
                             Experimental experimental = {})
        : ClassicBoard(spec(experimental), std::move(rom)) {
        (void)ramBytes;
    }
};

}  // namespace happymac
