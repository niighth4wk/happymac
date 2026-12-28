// platinum_cache.hpp - platinum's second-level cache: the cache dimm's tag and data rams
// references: Platinum ASIC ERS 1.0 (1995) 2.4, 4.2, 4.7.1, 4.7.5; Power Macintosh 7200 Computers DN ch. 4

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/bus.hpp"

namespace happymac {

// direct mapped, write through, 32-byte lines allocated on a burst read's miss.
// memory always holds the lines' bytes; the data rams answer only their test area
class PlatinumCache {
public:
    static constexpr uint32_t kLineBytes = 32;
    // the configuration register's fields (4.7.1). the figure has the two test bits the other way
    // round; the 7200's rom clears the tags with bit 29 set ($FFF0_3CB0)
    static constexpr uint32_t kEnable = 1u << 0, kDataTest = 1u << 1, kTagTest = 1u << 2, kPresent = 1u << 5;
    static constexpr unsigned kSizeShift = 3;
    // the test areas, 1 MB each (4.7.5)
    static constexpr uint32_t kTagArea = 0xF8100000, kDataArea = 0xF8200000, kAreaBytes = 0x100000;
    // table 4-1, the clocks with TS*'s
    static constexpr unsigned kHitFirst = 2, kHitBeat = 1, kHitSingle = 3;

    using NotBuilt = std::function<void(const std::string&)>;
    explicit PlatinumCache(NotBuilt notBuilt) : notBuilt_(std::move(notBuilt)), tagArea_(*this), dataArea_(*this) {}
    PlatinumCache(const PlatinumCache&) = delete;
    PlatinumCache& operator=(const PlatinumCache&) = delete;

    // a dimm of 256, 512 or 1024 KB, before power-on; 0 removes it
    void fit(uint32_t bytes) {
        tags_.assign(bytes / kLineBytes, 0);
        data_.assign(bytes, 0);
    }
    bool fitted() const { return !tags_.empty(); }
    // reset leaves the tag rams alone: software clears them (4.2.1)
    void reset() { control_ = 0; }

    uint32_t readConfig() const {
        if (!fitted()) return control_;
        const uint32_t size = data_.size() == 256u << 10 ? 1 : data_.size() == 512u << 10 ? 0 : 2;
        return control_ | kPresent | size << kSizeShift;
    }
    void writeConfig(uint32_t v) { control_ = v & (kEnable | kTagTest | kDataTest); }
    bool on() const { return (control_ & kEnable) && fitted(); }

    // ram and rom are cacheable, nothing else (2.4)
    static bool cacheable(uint32_t a) { return a < 0x80000000u || a >= 0xFF000000u; }

    // a processor's read; true when the cache gives the data. only a burst allocates
    bool read(uint32_t a, bool burst) {
        if (!on() || !cacheable(a)) return false;
        uint32_t& t = tags_[index(a)];
        if (t == tagOf(a)) {
            ++hits_;
            return true;
        }
        if (burst) {
            t = tagOf(a);
            ++misses_;
        }
        return false;
    }
    // a write shorter than the 8-byte word drops the line it hits; a longer one updates it
    void write(uint32_t a, bool wholeWords) {
        if (!wholeWords) invalidate(a);
    }
    void invalidate(uint32_t a) {
        if (!on() || !cacheable(a)) return;
        uint32_t& t = tags_[index(a)];
        if (t == tagOf(a)) t = 0;
    }

    unsigned long long hits() const { return hits_; }
    unsigned long long misses() const { return misses_; }

    Device& tagArea() { return tagArea_; }
    Device& dataArea() { return dataArea_; }

private:
    // the tag is address bits 0-13 and the valid bit is 14, as the test area shows them
    static constexpr uint32_t kTagBits = 0xFFFC0000, kValid = 1u << 17;
    static uint32_t tagOf(uint32_t a) { return (a & kTagBits) | kValid; }
    size_t index(uint32_t a) const { return a / kLineBytes & (tags_.size() - 1); }
    static uint64_t ones(unsigned bytes) { return ~uint64_t(0) >> (64 - 8 * std::min(bytes, 8u)); }

    // a cycle the ERS says hangs the bus
    void refuse(BusCycle& c, const char* what) {
        if (notBuilt_) notBuilt_(what);
        if (c.kind == AccessKind::Write) c.completeWrite();
        else c.completeRead(0);
    }

    struct TagArea : Device {
        PlatinumCache& cache;
        std::string name_ = "Platinum cache tags";
        explicit TagArea(PlatinumCache& c) : cache(c) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if ((cache.control_ & (kEnable | kTagTest)) != kTagTest || c.size != 4)
                return cache.refuse(c, "a cache tag access that hangs the bus,");
            uint32_t* t = cache.fitted() ? &cache.tags_[cache.index(uint32_t(a))] : nullptr;
            if (c.kind == AccessKind::Write) {
                if (t) *t = uint32_t(c.data) & (kTagBits | kValid);
                c.completeWrite();
            } else {
                c.completeRead(t ? *t : ones(4));
            }
        }
    };
    struct DataArea : Device {
        PlatinumCache& cache;
        std::string name_ = "Platinum cache data";
        explicit DataArea(PlatinumCache& c) : cache(c) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if ((cache.control_ & (kEnable | kDataTest)) != kDataTest)
                return cache.refuse(c, "a cache data access that hangs the bus,");
            const bool write = c.kind == AccessKind::Write;
            // a smaller cache repeats through the area
            uint8_t* d = cache.fitted() ? &cache.data_[a & (cache.data_.size() - 1) & ~size_t(7)] : nullptr;
            uint64_t v = write ? uint64_t(c.data) : 0;
            for (unsigned i = 0; i < c.size && d; ++i) {
                const unsigned shift = 8 * (c.size - 1 - i);
                uint8_t& b = d[((a & 7) + i) & 7];
                if (write) b = uint8_t(v >> shift);
                else v |= uint64_t(b) << shift;
            }
            if (write) c.completeWrite();
            else c.completeRead(BusData(d ? v : ones(c.size)));
        }
    };

    NotBuilt notBuilt_;
    uint32_t control_ = 0;
    std::vector<uint32_t> tags_;
    std::vector<uint8_t> data_;
    unsigned long long hits_ = 0, misses_ = 0;
    TagArea tagArea_;
    DataArea dataArea_;
};

}  // namespace happymac
