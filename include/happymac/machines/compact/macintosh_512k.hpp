// macintosh_512k.hpp - the macintosh 512k, september 1984
// references: Inside Macintosh Vol III "The Macintosh Hardware"; Guide to the Macintosh Family Hardware 2e ch. 3

#pragma once

#include "happymac/machines/compact/classic_board.hpp"

namespace happymac {

// a 128k with 512 KB of ram and a revised 64 KB rom
class Macintosh512K : public ClassicBoard {
public:
    // 512 KB soldered, one bank, one size
    static constexpr size_t kRamSize = 512u * 1024u;
    static constexpr size_t kRomSize = 64u * 1024u;

    static bool ramSizeIsPermitted(size_t bytes) { return bytes == kRamSize; }

    static ClassicBoardSpec spec() {
        ClassicBoardSpec s;
        s.name = "Macintosh 512K";
        s.kind = MachineKind::Macintosh512K;
        s.romSize = kRomSize;
        s.romSignificant = 0xF00000;   // A23-A20 only: the ROM mirrors
        s.hasScsi = false;
        s.doubleSidedDrive = false;
        s.ramRows = {{kRamSize, 0, 0}};
        return s;
    }

    explicit Macintosh512K(RomImage rom, size_t ramBytes = kRamSize)
        : ClassicBoard(spec(), std::move(rom)) {
        (void)ramBytes;
    }
};

}  // namespace happymac
