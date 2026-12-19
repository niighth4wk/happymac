// macintosh_lc_ii.hpp - the macintosh lc ii, march 1992
// references: Macintosh LC II Developer Note

#pragma once

#include "happymac/machines/lc/macintosh_lc.hpp"

namespace happymac {

// the lc's board with a 68030, 4 MB soldered, FC3 held high
// and no second floppy connector
class MacintoshLCII : public MacintoshLC {
public:
    explicit MacintoshLCII(RomImage rom, size_t ramBytes = 4u * 1024u * 1024u,
                           std::vector<uint8_t> egretRom = {}, unsigned unused = 0)
        : MacintoshLC(std::move(rom), ramBytes, std::move(egretRom), unused,
                      Board::LCII) {}
};

}  // namespace happymac
