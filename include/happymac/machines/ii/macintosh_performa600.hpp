// macintosh_performa600.hpp - the macintosh performa 600, 1992
// references: Macintosh IIvx Developer Note (also the IIvi and Performa 600)

#pragma once

#include "happymac/machines/ii/macintosh_iivx.hpp"

namespace happymac {

// the iivx's board at 31.3344 MHz, no ram cache, fpu optional (DN)
class MacintoshPerforma600 : public MacintoshIIvx {
public:
    static constexpr Hertz kCpuClock = MacintoshIIvx::kCpuClock;
    explicit MacintoshPerforma600(RomImage rom, size_t ramBytes = kSolderedRam,
                                  size_t vramBytes = kVramBytes,
                                  std::vector<uint8_t> egretRom = {})
        : MacintoshIIvx(std::move(rom), ramBytes, vramBytes, std::move(egretRom),
                        Board::Performa600) {}
};

}  // namespace happymac
