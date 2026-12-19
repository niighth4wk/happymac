// macintosh_128k.hpp - the macintosh 128k, january 1984
// references: Inside Macintosh Vol III "The Macintosh Hardware"; Guide to the Macintosh Family Hardware 2e ch. 3

#pragma once

#include "happymac/machines/experimental.hpp"
#include "happymac/machines/compact/classic_board.hpp"

namespace happymac {

// the classic board with a 64 KB rom, 128 KB ram, no scsi
// and a 400 KB single-sided drive
class Macintosh128K : public ClassicBoard {
public:
    // one bank, one size
    static constexpr size_t kRamSize = 128u * 1024u;
    static constexpr size_t kRomSize = 64u * 1024u;

    static bool ramSizeIsPermitted(size_t bytes) { return bytes == kRamSize; }

    // the parts fitted to this board
    static ClassicBoardSpec spec(Experimental = {}) {
        ClassicBoardSpec s;
        s.name = "Macintosh 128K";
        s.kind = MachineKind::Macintosh128K;
        s.romSize = kRomSize;
        s.romSignificant = 0xF00000;   // A23-A20 only: the ROM mirrors
        s.hasScsi = false;
        s.doubleSidedDrive = false;
        s.ramRows = {{kRamSize, 0, 0}};
        return s;
    }

    // any size asked for gives the one that existed
    explicit Macintosh128K(RomImage rom, size_t ramBytes = kRamSize,
                           Experimental experimental = {})
        : ClassicBoard(spec(experimental), std::move(rom)),
          experimental_(experimental) {
        (void)ramBytes;
    }

    const Experimental& experimental() const { return experimental_; }

private:
    Experimental experimental_;
};

}  // namespace happymac
