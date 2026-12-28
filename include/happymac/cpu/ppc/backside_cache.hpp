// backside_cache.hpp - the powerpc 750's second-level cache: its controller, on-chip tags and sram
// references: MPC750 RISC Microprocessor Family User's Manual, rev. 1 ("750UM"), 2.1.5, 9.1

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace happymac {

// two ways of 64-byte lines, 128 in a megabyte, in sectors of a cache block each
class BacksideCache {
public:
    static constexpr unsigned kSectorBytes = 32, kWays = 2, kSectorsMost = 4, kSetsMost = 4096;
    // --- L2CR ---
    static constexpr uint32_t kEnable = 1u << 31, kDataOnly = 1u << 22, kInvalidate = 1u << 21, kWriteThrough = 1u << 19,
                              kTest = 1u << 18, kInvalidating = 1u << 0;
    static constexpr uint32_t kImplemented = 0xFFFFE000u & ~kInvalidating;

    // the sram beside the processor; none on a card without it
    void fit(size_t bytes) { sram_.assign(bytes, 0); }
    size_t fitted() const { return sram_.size(); }
    void reset() {
        control_ = 0;
        invalidate();
    }

    uint32_t control() const { return control_; }
    void setControl(uint32_t v) {
        const unsigned was = control_ >> 28 & 3;
        control_ = v & kImplemented;
        if ((v >> 28 & 3) != was) shape();
        if (v & kInvalidate) invalidate();
        update();
    }
    bool on() const { return on_; }
    bool servesFetches() const { return on_ && !(control_ & kDataOnly); }
    bool writeThrough() const { return control_ & kWriteThrough; }
    bool testing() const { return control_ & kTest; }
    // half processor clocks in one of the sram's; 0 while it is stopped
    unsigned halfClocks() const {
        static constexpr uint8_t kRatio[8] = {0, 2, 3, 0, 4, 5, 6, 0};
        return kRatio[control_ >> 25 & 7];
    }

    // --- by cache block ---
    struct Place {
        unsigned set = 0, way = 0, sector = 0;
        bool tagged = false, valid = false, modified = false;
    };
    Place find(uint32_t physical) const {
        Place p;
        p.set = physical / lineBytes_ & (sets_ - 1);
        p.sector = physical % lineBytes_ / kSectorBytes;
        const uint32_t tag = physical / lineBytes_ / sets_;
        for (unsigned w = 0; w < kWays; ++w) {
            const Tag& t = tags_[p.set][w];
            if (!t.valid || t.tag != tag) continue;
            p.way = w;
            p.tagged = true;
            p.valid = t.valid >> p.sector & 1;
            p.modified = t.modified >> p.sector & 1;
        }
        return p;
    }
    uint8_t* data(const Place& p) { return sram_.data() + offset(p.set, p.way, p.sector); }
    void use(const Place& p) {
        if (oldest_[p.set] == (p.way ^ 1u)) return;
        state_ -= setState(p.set);
        oldest_[p.set] = uint8_t(p.way ^ 1u);
        state_ += setState(p.set);
    }

    // a block written whole. castOut(address, bytes) takes the modified ones it pushes out
    template <class CastOut> void write(uint32_t physical, const uint8_t* bytes, bool modified, CastOut&& castOut) {
        Place p = find(physical);
        if (!p.tagged) {
            p.way = oldest_[p.set];
            const Tag old = tags_[p.set][p.way];
            for (unsigned s = 0; s < kSectorsMost; ++s)
                if (old.modified >> s & 1)
                    castOut((old.tag * sets_ + p.set) * lineBytes_ + s * kSectorBytes, sram_.data() + offset(p.set, p.way, s));
            change(p.set, [&](Set& t) { t[p.way] = {physical / lineBytes_ / sets_, 0, 0}; });
        }
        fillSector(p, physical, bytes);
        change(p.set, [&](Set& t) {
            Tag& tag = t[p.way];
            tag.valid = uint8_t(tag.valid | 1u << p.sector);
            tag.modified = uint8_t((tag.modified & ~(1u << p.sector)) | unsigned(modified) << p.sector);
            oldest_[p.set] = uint8_t(p.way ^ 1u);
        });
    }
    // every modified sector out, and none left
    template <class CastOut> void flush(CastOut&& castOut) {
        for (unsigned set = 0; set < sets_; ++set)
            for (unsigned way = 0; way < kWays; ++way)
                for (unsigned s = 0; s < kSectorsMost; ++s)
                    if (tags_[set][way].modified >> s & 1)
                        castOut((tags_[set][way].tag * sets_ + set) * lineBytes_ + s * kSectorBytes, sram_.data() + offset(set, way, s));
        invalidate();
    }
    // part of a block that is held
    void merge(const Place& p, unsigned at, const uint8_t* bytes, unsigned count, bool modified) {
        std::array<uint8_t, kSectorBytes> all;
        std::memcpy(all.data(), data(p), kSectorBytes);
        std::memcpy(all.data() + at, bytes, count);
        fillSector(p, (tags_[p.set][p.way].tag * sets_ + p.set) * lineBytes_ + p.sector * kSectorBytes, all.data());
        if (modified) mark(p, true, true);
    }
    void mark(const Place& p, bool valid, bool modified) {
        change(p.set, [&](Set& t) {
            Tag& tag = t[p.way];
            tag.valid = uint8_t((tag.valid & ~(1u << p.sector)) | unsigned(valid) << p.sector);
            tag.modified = uint8_t((tag.modified & ~(1u << p.sector)) | unsigned(modified) << p.sector);
        });
    }
    // alike for alike contents: tags, order and data, kept as they change. a line's way shows
    // nowhere, but in an sram smaller than the controller was told
    uint64_t state() const {
        if (!repeats_) return state_;
        uint64_t v = state_;
        for (size_t at = 0; at < sram_.size(); at += kSectorBytes) v += dataState(uint32_t(at), sram_.data() + at);
        return v;
    }

private:
    struct Tag {
        uint32_t tag = 0;
        uint8_t valid = 0, modified = 0;  // a bit a sector
    };
    using Set = std::array<Tag, kWays>;

    static uint64_t mixed(uint64_t v) {
        v = (v ^ v >> 30) * 0xBF58476D1CE4E5B9ull;
        v = (v ^ v >> 27) * 0x94D049BB133111EBull;
        return v ^ v >> 31;
    }
    uint64_t setState(unsigned set) const {
        uint64_t v = set * 0x9E3779B97F4A7C15ull;
        for (unsigned k = 0; k < kWays; ++k) {
            const Tag& t = tags_[set][oldest_[set] ^ k];
            v = mixed(v + (t.valid ? uint64_t(t.tag) << 16 | unsigned(t.valid) << 8 | t.modified : 0));
        }
        return v;
    }
    template <class F> void change(unsigned set, F&& f) {
        state_ -= setState(set);
        f(tags_[set]);
        state_ += setState(set);
        for (unsigned way = 0; way < kWays; ++way)
            for (unsigned s = 0; s < kSectorsMost; ++s)
                if (!(tags_[set][way].valid >> s & 1)) counted(set, way, s, 0);
    }
    // what a sector's bytes add to the state; nothing while it is invalid
    void counted(unsigned set, unsigned way, unsigned sector, uint64_t now) {
        uint64_t& was = counts_[(size_t(set) * kWays + way) * kSectorsMost + sector];
        state_ += now - was;
        was = now;
    }
    static uint64_t dataState(uint32_t at, const uint8_t* bytes) {
        uint64_t v = at + 1, word = 0;
        for (unsigned i = 0; i < kSectorBytes; i += 8) {
            std::memcpy(&word, bytes + i, 8);
            v = mixed(v ^ word);
        }
        return v;
    }
    void fillSector(const Place& p, uint32_t physical, const uint8_t* bytes) {
        std::memcpy(sram_.data() + offset(p.set, p.way, p.sector), bytes, kSectorBytes);
        counted(p.set, p.way, p.sector, dataState(physical & ~(kSectorBytes - 1), bytes));
    }
    // the sram's own address lines: one smaller than the controller was told repeats
    size_t offset(unsigned set, unsigned way, unsigned sector) const {
        return ((size_t(way) * sets_ + set) * lineBytes_ + sector * kSectorBytes) % sram_.size();
    }
    void shape() {
        const unsigned size = control_ >> 28 & 3;
        sets_ = size == 1 ? 2048 : 4096;
        lineBytes_ = size == 3 ? 128 : 64;
        invalidate();
    }
    void invalidate() {
        tags_.fill({});
        oldest_.fill(0);
        counts_.assign(size_t(kSetsMost) * kWays * kSectorsMost, 0);
        repeats_ = sram_.size() < size_t(kWays) * sets_ * lineBytes_;
        state_ = 0;
        for (unsigned s = 0; s < kSetsMost; ++s) state_ += setState(s);
        update();
    }
    void update() { on_ = (control_ & kEnable) && !sram_.empty() && (control_ >> 28 & 3); }

    uint32_t control_ = 0;
    bool on_ = false;
    uint32_t sets_ = 4096, lineBytes_ = 64;
    std::array<Set, kSetsMost> tags_{};
    std::array<uint8_t, kSetsMost> oldest_{};
    std::vector<uint8_t> sram_;
    std::vector<uint64_t> counts_;
    bool repeats_ = true;
    uint64_t state_ = 0;
};

}  // namespace happymac
