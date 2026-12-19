// macintosh_iivi.hpp - the macintosh iivi, october 1992
// references: Macintosh IIvx Developer Note

#pragma once

#include "happymac/machines/ii/macintosh_iivx.hpp"

namespace happymac {

// the iivx's board at 15.6672 MHz, no ram cache, fpu optional (DN)
class MacintoshIIvi : public MacintoshIIvx {
public:
    static constexpr Hertz kCpuClock = MacintoshIIvx::kCpuClockVi;
    explicit MacintoshIIvi(RomImage rom, size_t ramBytes = kSolderedRam,
                           size_t vramBytes = kVramBytes,
                           std::vector<uint8_t> egretRom = {})
        : MacintoshIIvx(std::move(rom), ramBytes, vramBytes, std::move(egretRom),
                        Board::IIvi) {}
};

}  // namespace happymac
