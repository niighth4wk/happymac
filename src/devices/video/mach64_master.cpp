// mach64_master.cpp - the 3D RAGE as bus master: blocks moved between its memory and the computer's
// references: ATI RAGE PRO and Derivatives Programmer's Guide (2000) 8.10; ATI's video driver for Mac OS 8.1

#include <algorithm>

#include "happymac/devices/video/mach64.hpp"

namespace happymac {

namespace {
constexpr uint32_t kMasterOff = 1u << 6;  // BUS_CNTL
constexpr uint32_t kMasterEnable = 1u << 2;  // the pci command register's
// --- BM_SYSTEM_TABLE: the first descriptor's address, 16-byte aligned, and what starts the transfer ---
constexpr uint32_t kStart = 15;
enum Start : uint32_t { kToVideo = 0, kToSystem = 1 };  // the rest wait for a capture
// --- a descriptor's third long ---
constexpr uint32_t kCount = 0xFFF, kSameOffset = 1u << 30, kLast = 1u << 31;
constexpr unsigned kDescriptorBytes = 16, kMostBytes = 4096;
// a 32-byte burst: eight longs, and as many clocks for the address and the memory's first answer
constexpr unsigned kClocksPerBurst = 16;
}  // namespace

void Mach64::attachMaster(double pciHz, Master master) {
    masterClock_ = double(rate_) / pciHz;
    master_ = std::move(master);
}

void Mach64::startMaster(uint32_t table) {
    ++masterGeneration_;
    if (!master_ || !gt() || (reg(kBusCntl) & kMasterOff) || !(configuration_.get(kCommandStatus) & kMasterEnable)) return;
    if ((table & kStart) > kToSystem) {
        unbuilt("the 3D RAGE's bus master transfers started by a capture");
        return;
    }
    nextDescriptor(table & ~kStart, (table & kStart) == kToSystem);
}

void Mach64::nextDescriptor(uint32_t at, bool toSystem) {
    uint8_t d[kDescriptorBytes];
    if (!master_(at, sizeof d, d, false)) return;
    auto word = [&d](unsigned i) {
        return uint32_t(d[4 * i]) | uint32_t(d[4 * i + 1]) << 8 | uint32_t(d[4 * i + 2]) << 16 | uint32_t(d[4 * i + 3]) << 24;
    };
    const uint32_t video = word(0) & 0xFFFFFF, memory = word(1), command = word(2);
    const unsigned bytes = command & kCount ? command & kCount : kMostBytes;
    const uint64_t mine = masterGeneration_;
    scheduler_->scheduleAfter(Tick(masterClock_ * kClocksPerBurst * ((bytes + 31) / 32 + 1)), [=, this] {
        if (mine != masterGeneration_) return;
        // the source's low two bits are both ends' (8.10.2)
        const uint32_t low = (toSystem ? video : memory) & 3;
        uint32_t frame = (video & ~3u) | low, system = (memory & ~3u) | low;
        for (unsigned left = bytes; left;) {
            const unsigned n = std::min(left, 4 - (frame & 3));
            PciCycle c;
            c.address = frame;
            c.size = n;
            c.write = !toSystem;
            uint8_t b[4] = {};
            if (toSystem) {
                memoryCycle(c, frame);
                for (unsigned i = 0; i < n; ++i) b[i] = uint8_t(c.data >> (8 * i));
            }
            if (!master_(system, n, b, toSystem)) return;
            if (!toSystem) {
                c.data = 0;
                for (unsigned i = 0; i < n; ++i) c.data |= uint32_t(b[i]) << (8 * i);
                memoryCycle(c, frame);
            }
            if (!(command & kSameOffset)) frame += n;
            system += n;
            left -= n;
        }
        if (!(command & kLast)) nextDescriptor(at + kDescriptorBytes, toSystem);
    }, "mach64 bus master");
}

}  // namespace happymac
