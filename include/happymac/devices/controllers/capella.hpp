// capella.hpp - capella, the bridge from the powerpc 603's bus to a 68040 bus
// references: Power Macintosh 5200 and 6200 Computers Developer Note ("DN") ch. 2;
// the machines' ROM 63ABFD3F (its cold start, cache tests and interrupt handler)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/device.hpp"
#include "happymac/cpu/ppc/ppc_processor.hpp"

namespace happymac {

// longs at $5300 0000, derived from the rom:
// $00 set for a 30 or 33 MHz bus; $08 bit 3 sends rom cycles on to the 68040 bus
// $0C the second-level cache: bit 0 on, bits 1 and 2 open its rams to tests
// $14 bit 0 empties it while set, bits 2 and 3 software's own
// $1C an interrupt level that changed, until 0 is written; $24 the level's lines, active low
class Capella : public Device {
public:
    enum Reg : unsigned { kBusSpeed = 0x00, kRomCycles = 0x08, kCacheControl = 0x0C, kCacheClear = 0x14,
                          kInterrupt = 0x1C, kLevel = 0x24 };
    static constexpr uint32_t kRomToBus = 1u << 3;
    static constexpr uint32_t kCacheOn = 1u, kCacheTest = 6u, kClear = 1u;
    static constexpr unsigned kSpan = 0x40;
    // 256 KB on the rom's dimm (DN ch. 2); direct mapped and written through, not said anywhere
    static constexpr uint32_t kCacheBytes = 256u * 1024, kLineBytes = 32, kLines = kCacheBytes / kLineBytes;

    // INT to the processor, high while asserted
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }
    void reset(bool asserted) override {
        if (!asserted) return;
        registers_.fill(0);
        tags_.assign(kLines, 0);
        changed_ = false;
        signalInterrupt();
    }

    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(a) & (kSpan - 1u) & ~3u;
        const unsigned size = std::min(c.size, 4u), shift = 8u * (4u - (unsigned(a) & 3u) - size);
        const uint32_t mask = size == 4 ? ~0u : ((1u << (8u * size)) - 1u);
        if (c.kind == AccessKind::Read) {
            c.completeRead(BusData((read(at) >> shift) & mask));
            return;
        }
        const uint32_t v = (read(at) & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
        c.completeWrite();
        if (at == kInterrupt) {
            // the handler writes 0, then reads the level
            if (v == 0) changed_ = false;
            signalInterrupt();
            return;
        }
        registers_[at / 4] = v;
        if (at == kCacheClear && (v & kClear)) std::fill(tags_.begin(), tags_.end(), 0u);
    }

    // the 68040 bus's interrupt level, 0 to 7
    void setLevel(unsigned level) {
        if (level == level_) return;
        level_ = level;
        changed_ = true;
        signalInterrupt();
    }
    unsigned level() const { return level_; }
    bool romCyclesToBus() const { return (registers_[kRomCycles / 4] & kRomToBus) != 0; }

    // --- the second-level cache: its tags; the bytes always match memory's ---
    bool cacheOn() const { return (registers_[kCacheControl / 4] & (kCacheOn | kCacheTest)) == kCacheOn; }
    bool testing() const { return (registers_[kCacheControl / 4] & kCacheTest) != 0; }
    bool holds(uint32_t a) const { return cacheOn() && tags_[lineOf(a)] == tagOf(a); }
    void allocate(uint32_t a) { if (cacheOn()) tags_[lineOf(a)] = tagOf(a); }

    // --- its lookups in an idle pass: they hang on the tags and registers alone ---
    PpcProcessor::SteadyTransfers& steady() { return steady_; }

    // its rams in the rom's tests: data at $5100 0000, tags at $5200 0000
    struct DataRam : Device {
        std::string name_ = "L2 data RAM (Capella)";
        std::vector<uint8_t> bytes = std::vector<uint8_t>(kCacheBytes);
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                uint8_t& b = bytes[(a + i) & (kCacheBytes - 1u)];
                if (c.kind == AccessKind::Write) b = uint8_t(c.data >> (8u * (c.size - 1u - i)));
                v = v << 8 | b;
            }
            if (c.kind == AccessKind::Write) c.completeWrite();
            else c.completeRead(v);
        }
    };
    // a line's 15 bits as four parts, one a double word: 3 bits, then 4, 4 and 4
    struct TagRam : Device {
        Capella& chip;
        std::string name_ = "L2 tag RAM (Capella)";
        explicit TagRam(Capella& o) : chip(o) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const unsigned part = unsigned(a >> 3) & 3u, shift = 4u * (3u - part);
            const uint32_t bits = part == 0 ? 7u : 15u;
            uint32_t& tag = chip.tags_[(a / kLineBytes) % kLines];
            if (c.kind == AccessKind::Write) {
                tag = (tag & ~(bits << shift)) | ((uint32_t(c.data) & bits) << shift);
                c.completeWrite();
            } else {
                c.completeRead(BusData((tag >> shift) & bits));
            }
        }
    };
    DataRam& dataRam() { return dataRam_; }
    TagRam& tagRam() { return tagRam_; }

    std::string describe() const {
        char text[160];
        std::snprintf(text, sizeof text, "capella: speed %X, rom %X, l2 control %X clear %X, level %u%s",
                      unsigned(registers_[0]), unsigned(registers_[kRomCycles / 4]),
                      unsigned(registers_[kCacheControl / 4]), unsigned(registers_[kCacheClear / 4]), level_,
                      changed_ ? ", interrupting" : "");
        return text;
    }

private:
    static constexpr uint32_t kValid = 1u << 14;
    static uint32_t lineOf(uint32_t a) { return (a / kLineBytes) % kLines; }
    static uint32_t tagOf(uint32_t a) { return kValid | a / kCacheBytes; }
    uint32_t read(unsigned at) const {
        if (at == kInterrupt) return changed_ ? 1u : 0u;
        if (at == kLevel) return ~level_ & 7u;
        return registers_[at / 4];
    }
    void signalInterrupt() { if (interrupt_) interrupt_(changed_); }

    struct Steady final : PpcProcessor::SteadyTransfers {
        explicit Steady(Capella& c) : chip(c) {}
        void hold(unsigned slot) override { held[slot] = {chip.tags_, chip.registers_}; }
        bool same(unsigned slot) const override {
            return held[slot].registers == chip.registers_ && held[slot].tags == chip.tags_;
        }
        void measure(unsigned) override {}
        void repeat(unsigned, unsigned long long) override {}
        struct Held {
            std::vector<uint32_t> tags;
            std::array<uint32_t, kSpan / 4> registers{};
        };
        Capella& chip;
        std::array<Held, kSlots> held;
    };

    std::string name_ = "Capella";
    std::array<uint32_t, kSpan / 4> registers_{};
    std::vector<uint32_t> tags_ = std::vector<uint32_t>(kLines);
    unsigned level_ = 0;
    bool changed_ = false;
    std::function<void(bool)> interrupt_;
    DataRam dataRam_;
    TagRam tagRam_{*this};
    Steady steady_{*this};
};

}  // namespace happymac
