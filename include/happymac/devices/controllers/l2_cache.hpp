// l2_cache.hpp - the hmc's second-level cache: the cache simm's tag and data rams
// references: PDM ERS 2.0 2.4 and appendix A.1 4.0-4.6 (HMC ERS); Power Macintosh Computers Developer Note (1994) ch. 2, 4

#pragma once

#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace happymac {

// direct mapped, write through, 32-byte lines tagged with all 32 address bits (A.1 4.1)
class L2Cache {
public:
    static constexpr unsigned kLineBytes = 32;
    static constexpr uint32_t kLineMask = kLineBytes - 1;
    // a simm the developer note names: 256 KB (DN ch. 2, "128 KB to 256 KB")
    static constexpr uint32_t kSimmBytes = 256u * 1024;
    // CSIZ encodes the size as 64 KB << CSIZ (the 6100 rom at $4030_32DC)
    static constexpr uint32_t kSizeUnitBytes = 64u * 1024;

    // where a byte of an address is stored, so aliases can be told apart; null if nowhere
    using Storage = std::function<const uint8_t*(uint32_t address)>;

    // fit a cache of `bytes` (0 removes it); every line starts invalid, as reset leaves it
    void fit(uint32_t bytes) {
        bytes_ = bytes;
        const size_t lines = bytes / kLineBytes;
        tags_.assign(lines, 0);
        stale_.assign(lines, 0);
        data_.assign(bytes, 0);
    }
    uint32_t bytes() const { return bytes_; }
    bool fitted() const { return bytes_ != 0; }
    // the size pins the hmc latches at reset; 1 MB takes the code 128 KB would
    // (Workgroup Server 9150 DN table 3)
    static constexpr uint8_t kMegabyteCode = 1;
    uint8_t sizePins() const {
        if (bytes_ == 1u << 20) return kMegabyteCode;
        uint8_t code = 0;
        for (uint32_t b = bytes_; b > kSizeUnitBytes; b >>= 1) ++code;
        return code;
    }
    // reset clears every valid bit (A.1 4.1)
    void invalidate() {
        std::fill(tags_.begin(), tags_.end(), 0);
        std::fill(stale_.begin(), stale_.end(), 0);
    }

    // the cacheable spaces: ram, the macintosh rom, the powerpc rom (A.1 4.4)
    static bool cacheable(uint32_t a) { return a < 0x40000000u || (a >> 28) == 0x4u || a >= 0xFF000000u; }

    // a tag compare: the line's index holds this line
    bool holds(uint32_t a) const {
        if (!fitted()) return false;
        return tags_[index(a)] == ((a & ~kLineMask) | kValid);
    }
    // a line allocated on a burst read's miss, its data the memory's (A.1 4.4)
    void allocate(uint32_t a) {
        const size_t i = index(a);
        tags_[i] = (a & ~kLineMask) | kValid;
        stale_[i] = 0;
        ++allocations_;
    }
    // a hit's bytes, where the line no longer matches memory; null where it does
    const uint8_t* staleBytes(uint32_t a) const {
        const size_t i = index(a);
        return stale_[i] ? data_.data() + i * kLineBytes : nullptr;
    }

    // a write on the bus updates a hit; another alias's line goes stale (A.1 4.3, 4.6)
    // a rom write only with L2ROMW; null `bytes` is dma whose bytes land later
    void write(uint32_t a, unsigned n, const uint8_t* bytes, bool rom, bool romWrites, const Storage& storage) {
        if (!fitted()) return;
        const size_t i = index(a);
        const uint32_t tag = tags_[i];
        if (!(tag & kValid)) return;
        const uint32_t lineBase = tag & ~kLineMask;
        if (lineBase == (a & ~kLineMask)) {
            if (!bytes || (rom && !romWrites)) return;
            // memory takes the same bytes, so a matching line still matches it
            if (!stale_[i] && !rom) return;
            if (!stale_[i]) keep(i, lineBase, storage);
            std::memcpy(data_.data() + i * kLineBytes + (a & kLineMask), bytes, n);
            return;
        }
        if (stale_[i]) return;
        const uint8_t* line = storage(lineBase | (a & kLineMask));
        if (line && line == storage(a)) keep(i, lineBase, storage);
    }

    unsigned long long allocations() const { return allocations_; }
    unsigned long long hits() const { return hits_; }
    void countHit() { ++hits_; }
    // the lines it holds, and lookups like ones already made, counted but not run
    const std::vector<uint32_t>& tags() const { return tags_; }
    void countAgain(unsigned long long hits, unsigned long long allocations) {
        hits_ += hits;
        allocations_ += allocations;
    }

private:
    static constexpr uint32_t kValid = 1;
    size_t index(uint32_t a) const { return (a / kLineBytes) & (tags_.size() - 1); }
    // the line's bytes as they are now, before memory moves on without it
    void keep(size_t i, uint32_t lineBase, const Storage& storage) {
        for (unsigned k = 0; k < kLineBytes; ++k) {
            const uint8_t* p = storage(lineBase + k);
            data_[i * kLineBytes + k] = p ? *p : 0;
        }
        stale_[i] = 1;
    }

    uint32_t bytes_ = 0;
    std::vector<uint32_t> tags_;
    std::vector<uint8_t> stale_, data_;
    unsigned long long allocations_ = 0, hits_ = 0;
};

}  // namespace happymac
