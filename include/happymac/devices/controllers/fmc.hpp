// fmc.hpp - the iifx fmc: configuration register and ram cache
// references: GMFH 2nd ed. ch. 3 and ch. 5; Macintosh IIfx ROM (4147DD77)

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"

namespace happymac {

// the fmc's 16-bit serial register at $5001C000
// write: bit 0 into +$00, sixteen times; +$10 latches
// read: bit 0 of +$00, sixteen times, rotating
// bits 7-6: bank a's size, 00 4, 01 2, 10 16, 11 64 MB
// bank b follows bank a; other bits not derived
class Fmc : public Device {
public:
    explicit Fmc(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    uint16_t configuration() const { return latched_; }
    // bank a's decoded bytes, from bits 7-6
    uint32_t bankADecodedBytes() const {
        static constexpr uint32_t kMb = 1024u * 1024u;
        static constexpr uint32_t kSizes[4] = {4 * kMb, 2 * kMb, 16 * kMb, 64 * kMb};
        return kSizes[(latched_ >> 6) & 3u];
    }
    // instrument: each latched value
    void onLatch(std::function<void(uint16_t)> h) { latchHook_ = std::move(h); }

    // --- the cache's tags ---
    // 32 KB direct-mapped, one tag per four longs (GMFH ch. 5;
    // Macintosh Hardware Overview 1991 ch. 2)
    static constexpr unsigned kCacheBytes = 32 * 1024;
    static constexpr unsigned kLineBytes = 16;
    static constexpr unsigned kLines = kCacheBytes / kLineBytes;
    // a miss is retried, four more clocks (GMFH ch. 5)
    static constexpr unsigned kMissRetryClocks = 4;

    // the extra clocks a read of ram or rom costs: a miss is retried
    unsigned readClocks(Address a, bool /*burstRequest*/) {
        if (hit(a)) { ++hits_; return 0; }
        ++misses_;
        return kMissRetryClocks;
    }

    // --- the cache's data ---
    // a read hit comes from the data ram; a miss from memory, and a burst
    // miss loads its four longs (GMFH ch. 5, "Filling the cache")
    // writes go to memory and update a cached line, any bus master
    void cachedAccess(Device& memory, BusCycle& c, Address deviceAddress) {
        const bool read = c.kind == AccessKind::Read;
        if (read && c.size <= 4 && covered(c.address, c.size)) {
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) v = (v << 8) | data_[(c.address + i) % kCacheBytes];
            c.completeRead(v);
            return;
        }
        memory.access(c, deviceAddress);
        if (!c.finished() || c.termination == Termination::Berr) return;
        if (read) {
            const Address offset = c.address % kLineBytes;
            if (!c.burstRequest || offset + c.size > kLineBytes) return;
            const Address line = c.address - offset;
            for (unsigned i = 0; i < kLineBytes; i += 4) {
                BusCycle f;
                f.address = line + i;
                f.size = 4;
                memory.access(f, deviceAddress - offset + i);
                for (unsigned b = 0; b < 4; ++b)
                    data_[(line + i + b) % kCacheBytes] = uint8_t(f.data >> (8 * (3 - b)));
            }
            tags_[(line / kLineBytes) % kLines] = (line / kCacheBytes) | kValid;
        } else if (c.kind == AccessKind::Write) {
            for (unsigned i = 0; i < c.size; ++i)
                if (hit(c.address + i))
                    data_[(c.address + i) % kCacheBytes] = uint8_t(c.data >> (8 * (c.size - 1 - i)));
        }
    }
    uint64_t cacheHits() const { return hits_; }
    uint64_t cacheMisses() const { return misses_; }
    // power-on: every tag invalid; the data ram is not cleared
    void invalidateCache() { tags_.fill(0); }

    void access(BusCycle& c, Address a) override {
        const bool write = c.kind == AccessKind::Write;
        if ((a & 0x10u) != 0) {                      // the latch strobe
            if (write) { latched_ = shift_; if (latchHook_) latchHook_(latched_); }
            if (write) c.completeWrite(); else c.termination = Termination::Dtack;
            return;
        }
        if (write) {
            shift_ = uint16_t((shift_ >> 1) | ((c.data & 1u) << 15));
            c.completeWrite();
        } else {
            const uint16_t bit = shift_ & 1u;
            shift_ = uint16_t((shift_ >> 1) | (bit << 15));
            c.completeRead(bit);
        }
    }

private:
    bool hit(Address a) const {
        return tags_[(a / kLineBytes) % kLines] == ((a / kCacheBytes) | kValid);
    }
    bool covered(Address a, unsigned size) const {
        for (unsigned i = 0; i < size; ++i) if (!hit(a + i)) return false;
        return true;
    }

    std::string name_;
    uint16_t shift_ = 0;
    // the sizing layout until the rom's first latch
    uint16_t latched_ = 0xF3FFu;
    std::function<void(uint16_t)> latchHook_;
    // a tag's valid bit, above any address's line tag
    static constexpr uint32_t kValid = 0x80000000u;
    std::array<uint32_t, kLines> tags_{};
    std::array<uint8_t, kCacheBytes> data_{};
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
};

}  // namespace happymac
