// psx.hpp - psx, the memory controller half of the 603e pci machines' bridge
// references: Power Macintosh 5400 Developer Note ch. 2, 4; ROM 6F5724C0 (its cold start at $FFF0_3000,
//             memory sizing and Open Firmware), from which every register here is derived

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "happymac/core/device.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// longs at $F800 0000: $00 the board's id; $10 straps and the cache's enable;
// $18-$30 rom, dram and refresh timing; $40-$60 where each 4 MB of ram is
class Psx {
public:
    static constexpr uint32_t kRegisterBase = 0xF8000000;
    enum Reg : unsigned {
        kId = 0x00, kConfiguration = 0x10, kRomTiming = 0x18, kDramTiming = 0x20, kRefresh = 0x28, kPrecharge = 0x30,
        kFirstMap = 0x40, kMapStride = 0x08, kSleepRefresh = 0x70,
    };
    static constexpr unsigned kRegisters = 0x100 / 4;

    // --- $10: straps, but for the cache's enable ---
    enum BusSpeed : uint32_t { k38MHz = 0, k33MHz = 1, k40MHz = 2, k50MHz = 3,
                               // 50 MHz as the first powerbook g3's rom reads 0, and bit 4 high without a cache on the bus:
                               // its table gives the backside cache 2.5:1 for that alone ($FFF0 710C)
                               k50MHzBackside = 0x10 };
    static constexpr uint32_t kCachePresent = 1u << 4, kCacheEnable = 1u << 5;

    // --- $70: the refresh oscillator while the clocks are stopped (3400 DN ch. 2) ---
    // its delay, a start bit and its count; the rom wants $100
    static constexpr uint32_t kRefreshDelay = 0x3F, kRefreshMeasure = 1u << 14, kRefreshCount = 0x3FFu << 16;
    // a count in inverse proportion to the delay, $100 at half of it: chosen, no source gives one
    static constexpr uint32_t kRefreshCycles = 0x2000;

    // --- ram: five banks, their enables in $28 ---
    static constexpr unsigned kBanks = 5, kFirstEnable = 16;
    static constexpr unsigned kMaps = 5, kNibbles = 8;
    static constexpr uint32_t kUnit = 4u << 20, kSpace = kMaps * kNibbles * kUnit;
    static constexpr uint32_t kNoBank = 8;

    Psx(uint32_t id, BusSpeed speed) : id_(id), speed_(speed) { reset(); }

    void fitBank(unsigned n, size_t bytes) {
        banks_[n] = bytes ? std::make_unique<Ram>("RAM bank " + std::to_string(n), bytes) : nullptr;
        ++changes_;
    }
    void fitCache(bool fitted) { cacheFitted_ = fitted; }
    void reset() {
        values_.fill(0);
        ++changes_;
    }

    bool cacheEnabled() const { return cacheFitted_ && (values_[kConfiguration / 4] & kCacheEnable); }
    Ram& ram() { return *banks_[0]; }
    size_t fittedRam() const {
        size_t n = 0;
        for (const auto& b : banks_) n += b ? b->size() : 0;
        return n;
    }
    // counts every change of the map
    const uint32_t& changes() const { return changes_; }

    // the bytes behind an address, in one piece; null where no bank answers
    uint8_t* memoryBytes(uint32_t a, unsigned n) {
        Ram* bank = bankAt(a);
        if (!bank || (a & (kUnit - 1)) + n > kUnit) return nullptr;
        // a bank smaller than its place repeats in it
        return bank->data() + (a & (bank->size() - 1));
    }

    Device& registers() { return registers_; }
    Device& dram() { return dram_; }
    uint32_t registerAt(unsigned r) const { return read(r); }

private:
    Ram* bankAt(uint32_t a) {
        if (a >= kSpace) return nullptr;
        const uint32_t map = values_[(kFirstMap + a / (kNibbles * kUnit) * kMapStride) / 4];
        const uint32_t n = map >> (4 * (a / kUnit % kNibbles)) & 0xF;
        if ((n & kNoBank) || n >= kBanks) return nullptr;
        if (!(values_[kRefresh / 4] >> (kFirstEnable + n) & 1u)) return nullptr;
        return banks_[n].get();
    }

    uint32_t read(unsigned r) const {
        if (r == kId) return id_;
        if (r == kConfiguration) return (values_[r / 4] & ~kStraps) | speed_ | (cacheFitted_ ? kCachePresent : 0);
        if (r == kSleepRefresh) {
            const uint32_t v = values_[r / 4] & ~kRefreshCount, count = kRefreshCycles / ((v & kRefreshDelay) + 1);
            return v & kRefreshMeasure ? v | (count < 0x3FF ? count : 0x3FF) << 16 : v;
        }
        return values_[r / 4];
    }
    static constexpr uint32_t kStraps = 0x1F;

    struct Registers : Device {
        Psx& chip;
        std::string name_ = "PSX";
        explicit Registers(Psx& c) : chip(c) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const unsigned r = unsigned(a) & 0xFC;
            const unsigned size = c.size > 4 ? 4 : c.size, shift = 8 * (4 - (unsigned(a) & 3) - size);
            const uint32_t lanes = size == 4 ? ~0u : (1u << (8 * size)) - 1;
            if (c.kind == AccessKind::Read) {
                c.completeRead(BusData(chip.read(r) >> shift & lanes));
                return;
            }
            uint32_t& v = chip.values_[r / 4];
            v = (v & ~(lanes << shift)) | ((uint32_t(c.data) & lanes) << shift);
            ++chip.changes_;
            c.completeWrite();
        }
    };
    struct Dram : Device {
        Psx& chip;
        std::string name_ = "RAM (PSX)";
        explicit Dram(Psx& c) : chip(c) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            uint8_t* m = chip.memoryBytes(uint32_t(a), c.size);
            if (c.kind == AccessKind::Write) {
                if (m) writeBigEndian(m, c.size, c.data);
                c.completeWrite();
            } else {
                // no bank drives the bus: it floats high
                c.completeRead(m ? readBigEndian(m, c.size)
                                 : BusData(~uint64_t(0) >> (64u - 8u * (c.size < 8 ? c.size : 8u))));
            }
        }
    };

    uint32_t id_;
    BusSpeed speed_;
    bool cacheFitted_ = false;
    std::array<std::unique_ptr<Ram>, kBanks> banks_;
    std::array<uint32_t, kRegisters> values_{};
    uint32_t changes_ = 1;
    Registers registers_{*this};
    Dram dram_{*this};
};

}  // namespace happymac
