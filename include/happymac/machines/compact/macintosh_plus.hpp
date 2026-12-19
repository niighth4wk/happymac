// macintosh_plus.hpp - the macintosh plus, january 1986
// references: Inside Macintosh Vol IV ch. 28; Guide to the Macintosh Family Hardware 2e ch. 3, figure 3-2

#pragma once

#include "happymac/machines/compact/classic_board.hpp"

namespace happymac {

// the classic board with a 128 KB rom, simms, an 800 KB drive and scsi
// the rom's hole at A17 is how its rom finds scsi ($4003E4)
// two links set the size: one row, 256K-bit (IM IV ch. 28)
class MacintoshPlus : public ClassicBoard {
public:
    static constexpr size_t kRomSize = 128u * 1024u;

    // the five configurations IM IV permits
    static constexpr size_t kRamSizes[5] = {
        512u * 1024u,              // two 256K-bit SIMMs, one row
        1024u * 1024u,             // four 256K-bit SIMMs, two rows
        2u * 1024u * 1024u,        // two 1M-bit SIMMs, one row
        2560u * 1024u,             // two 1M-bit and two 256K-bit SIMMs
        4u * 1024u * 1024u,        // four 1M-bit SIMMs, two rows
    };

    static bool ramSizeIsPermitted(size_t bytes) {
        for (size_t s : kRamSizes) if (s == bytes) return true;
        return false;
    }

    // split a size into the rows that produce it
    static std::vector<RamRow> ramRows(size_t bytes) {
        constexpr size_t k512K = 512u * 1024u;
        constexpr size_t k2M = 2u * 1024u * 1024u;
        switch (bytes) {
            case k512K:                     // one row, 256K-bit
                return {{k512K, 0, 0}};
            case 2u * k512K:                // two rows, 256K-bit
                return {{k512K, 0, 0x080000}, {k512K, 0x080000, 0x080000}};
            case k2M:                       // one row, 1M-bit
                return {{k2M, 0, 0}};
            case k2M + k512K:               // mixed: 1M-bit row then 256K-bit row
                return {{k2M, 0, 0x200000}, {k512K, 0x200000, 0x200000}};
            case 2u * k2M:                  // two rows, 1M-bit
                return {{k2M, 0, 0x200000}, {k2M, 0x200000, 0x200000}};
            default:
                return {};                  // not a machine Apple allowed
        }
    }

    static ClassicBoardSpec spec(size_t ramBytes) {
        ClassicBoardSpec s;
        s.name = "Macintosh Plus";
        s.kind = MachineKind::MacintoshPlus;
        s.romSize = kRomSize;
        // A23-A20 select and A17 must be low (GMFH figure 3-2)
        s.romSignificant = 0xF20000;
        s.hasScsi = true;
        s.doubleSidedDrive = true;
        s.ramRows = ramRows(ramBytes);
        return s;
    }

    MacintoshPlus(RomImage rom, size_t ramBytes)
        : ClassicBoard(spec(ramBytes), std::move(rom)) {}
};

}  // namespace happymac
