// macintosh_512ke.hpp - the macintosh 512k enhanced, april 1986
// references: Guide to the Macintosh Family Hardware 2e ch. 1, figure 3-2

#pragma once

#include "happymac/machines/compact/classic_board.hpp"

namespace happymac {

// a 512k with the plus's 128 KB rom and 800 KB drive (GMFH ch. 1)
// no scsi, though its rom takes a 128 KB rom to mean scsi
class Macintosh512Ke : public ClassicBoard {
public:
    // the 512k's memory, unchanged
    static constexpr size_t kRamSize = 512u * 1024u;
    static constexpr size_t kRomSize = 128u * 1024u;

    static bool ramSizeIsPermitted(size_t bytes) { return bytes == kRamSize; }

    static ClassicBoardSpec spec() {
        ClassicBoardSpec s;
        s.name = "Macintosh 512Ke";
        s.kind = MachineKind::Macintosh512Ke;
        s.romSize = kRomSize;
        // A23-A20 select and A17 must be low (GMFH figure 3-2)
        s.romSignificant = 0xF20000;
        s.hasScsi = false;
        s.doubleSidedDrive = true;
        s.ramRows = {{kRamSize, 0, 0}};
        return s;
    }

    explicit Macintosh512Ke(RomImage rom, size_t ramBytes = kRamSize)
        : ClassicBoard(spec(), std::move(rom)) {
        (void)ramBytes;
    }
};

}  // namespace happymac
