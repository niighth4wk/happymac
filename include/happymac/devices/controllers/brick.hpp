// brick.hpp - brick, the inline second-level cache on the 1997 power macintosh processor cards
// references: Enhanced Power Macintosh 8600 and 9600 Computers Developer Note ("DN97E") ch. 1;
//             the rom of the enhanced 8600 and 9600 (checksum 960FC647)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "happymac/cpu/ppc/ppc_processor.hpp"

namespace happymac {

// 1 MB of burst sram at twice the system bus's clock, write through: only tags are kept
// direct mapped here; no source says
class Brick {
public:
    static constexpr unsigned kLineBytes = 32;
    // the bus clocks ahead of the system bus's; the rom halves the 100 MHz it measures ($304548)
    static constexpr unsigned kClockRatio = 2;
    // the straps: bit 0 says an inline cache, the bus speed's two bits its size, 11 for 1 MB ($304230)
    static constexpr uint8_t kStraps = 0xE0;
    // in the processor's bus clocks: TS* to the first TA*, one for the address, two through a pipelined
    // burst sram, then a beat a clock; a miss's look, and the way through its latches
    static constexpr unsigned kHitClocks = 3 + 3, kLookClocks = 2, kThroughClocks = 1;

    explicit Brick(size_t bytes) : tags_(bytes / kLineBytes, 0) {}
    bool fitted() const { return !tags_.empty(); }

    // a burst read's look: true if the line is here, else it will be
    bool read(uint32_t a) {
        uint32_t& tag = tags_[index(a)];
        if (tag == tagOf(a)) {
            ++hits_;
            return true;
        }
        ++misses_;
        tag = tagOf(a);
        ++changes_;
        return false;
    }
    // another master wrote memory under it
    void drop(uint32_t a, unsigned bytes) {
        if (!fitted() || !bytes) return;
        for (uint32_t line = a & ~(kLineBytes - 1u); line - (a & ~(kLineBytes - 1u)) < bytes + (a & (kLineBytes - 1u));
             line += kLineBytes) {
            uint32_t& tag = tags_[index(line)];
            if (tag != tagOf(line)) continue;
            tag = 0;
            ++changes_;
        }
    }
    void reset() {
        std::fill(tags_.begin(), tags_.end(), 0u);
        ++changes_;
    }
    unsigned long long hits() const { return hits_; }
    unsigned long long misses() const { return misses_; }
    std::string describe() const {
        char line[96];
        std::snprintf(line, sizeof line, "brick: %u KB inline cache, %llu hits %llu misses",
                      unsigned(tags_.size() * kLineBytes >> 10), hits_, misses_);
        return line;
    }

    // --- what an idle pass must find again: these tags, and what the system bus's side asks ---
    class Steady final : public PpcProcessor::SteadyTransfers {
    public:
        Steady(Brick& brick, PpcProcessor::SteadyTransfers& below) : brick_(brick), below_(below) {}
        void hold(unsigned slot) override {
            Held& h = held_[slot];
            if (h.changes != brick_.changes_) h.tags = brick_.tags_;
            h.changes = brick_.changes_;
            h.hits = brick_.hits_;
            h.misses = brick_.misses_;
            below_.hold(slot);
        }
        bool same(unsigned slot) const override {
            const Held& h = held_[slot];
            return below_.same(slot) && (h.changes == brick_.changes_ || h.tags == brick_.tags_);
        }
        void measure(unsigned slot) override {
            Held& h = held_[slot];
            h.hits = brick_.hits_ - h.hits;
            h.misses = brick_.misses_ - h.misses;
            below_.measure(slot);
        }
        void repeat(unsigned slot, unsigned long long passes) override {
            brick_.hits_ += passes * held_[slot].hits;
            brick_.misses_ += passes * held_[slot].misses;
            below_.repeat(slot, passes);
        }

    private:
        struct Held {
            std::vector<uint32_t> tags;
            uint64_t changes = 0;
            unsigned long long hits = 0, misses = 0;  // as held, then a pass's
        };
        Brick& brick_;
        PpcProcessor::SteadyTransfers& below_;
        std::array<Held, kSlots> held_;
    };

private:
    static uint32_t tagOf(uint32_t a) { return (a & ~(kLineBytes - 1u)) | 1u; }
    size_t index(uint32_t a) const { return a / kLineBytes & (tags_.size() - 1); }
    std::vector<uint32_t> tags_;  // a line's address, bit 0 when valid
    uint64_t changes_ = 1;
    unsigned long long hits_ = 0, misses_ = 0;
};

}  // namespace happymac
