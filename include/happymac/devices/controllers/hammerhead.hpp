// hammerhead.hpp - hammerhead, the pci power macintosh memory and second-level cache controller
// references: TNT Hammerhead ASIC ERS 1.1 (25 September 1995); Power Macintosh 9500 Developer Note ch. 2, 4

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/cpu/ppc/ppc_processor.hpp"

namespace happymac {

// one-byte registers every 16 bytes; dram banks; a write-back cache; the rom's timing.
// bit numbers in the comments are the powerpc's, 0 the most significant
class Hammerhead {
public:
    static constexpr uint32_t kRegisterBase = 0xF8000000, kRegisterBytes = 0x500;
    static constexpr uint32_t kDramSpace = 0x80000000, kRomSpace = 0xFF000000;
    static constexpr unsigned kBanks = 26, kLineBytes = 32;

    // --- register offsets (table 12) ---
    enum Register : uint32_t {
        kCpuId = 0x000, kRevision = 0x010, kBoardId = 0x020, kCpuSpeed = 0x030, kBoardDram = 0x040,
        kMemoryTiming0 = 0x050, kMemoryTiming1 = 0x060, kRefreshTiming = 0x070, kRomTiming = 0x080,
        kArbiter = 0x090, kTimeout = 0x0A0, kWhoAmI = 0x0B0, kSecondInterrupt = 0x0C0, kTestMode = 0x0D0,
        kCacheConfig = 0x0E0, kCacheDiagnostic = 0x0F0, kTagHigh = 0x100, kTagLow = 0x110, kCacheDebug = 0x120,
        kBank0 = 0x1C0,  // each bank's MSB, then its LSB 16 bytes on
    };

    // --- fields ---
    static constexpr uint8_t kCpuIdTnt = 0x39;        // high-end risc, supplemental id, TNT (table 13)
    static constexpr uint8_t kRevision5 = 0x51;       // table 14's note
    static constexpr uint8_t kVideoBridge = 0x80;     // MBID[0], PCI0 present (table 15)
    static constexpr uint8_t kSecondBandit = 0x40;    // MBID[1], PCI2 present (table 15)
    static constexpr uint8_t kPrimaryCpu = 0x10;      // table 25
    static constexpr uint8_t kCacheFitted = 0x80, kCacheData = 0x40, kCacheCode = 0x20, kCacheRom = 0x10;
    static constexpr uint8_t kDiagnostic = 0x80, kDiagnosticValid = 0x40, kDiagnosticDirty = 0x20;
    static constexpr uint8_t kInterleave = 0x04, kAddressMode = 0x02, kBaseHigh = 0x01;

    using NotBuilt = std::function<void(const std::string&)>;

    // what the board straps at reset (3.2.3, 3.2.4, 3.2.14)
    struct Straps {
        uint8_t boardId = 0, cpuSpeed = 0;
        size_t cacheBytes = 0;
    };

    Hammerhead(Straps straps, NotBuilt notBuilt)
        : straps_(straps), notBuilt_(std::move(notBuilt)), registerWindow_(*this), dramWindow_(*this) {
        tags_.assign(straps.cacheBytes / kLineBytes, 0);
        reset();
    }
    Hammerhead(const Hammerhead&) = delete;
    Hammerhead& operator=(const Hammerhead&) = delete;

    // --- memory fitted, before power-on ---
    // a bank's chips, 64 bits wide: row and column address lines (table 33)
    struct Geometry {
        unsigned rows = 0, columns = 0;
        size_t bytes() const { return rows ? size_t(8) << (rows + columns) : 0; }
        bool operator==(const Geometry&) const = default;
    };
    static constexpr Geometry k8Mb{10, 10}, k32Mb{11, 11}, k64Mb{12, 11};
    // by hammerhead's bank numbers: 0 and 1 the board's, then a front pair and a back pair
    // for each two sockets (figure 3)
    void fitDram(const std::vector<Geometry>& banks) {
        size_t total = 0;
        for (unsigned i = 0; i < kBanks; ++i) {
            Bank& b = bank_[i];
            b.chips = i < banks.size() ? banks[i] : Geometry{};
            b.at = total;
            // the mode that reaches the chips without a hole; storage lies in its order
            b.nativeMode = linear(b.chips, 1) ? 1 : 0;
            total += b.chips.bytes();
        }
        ram_ = std::make_unique<Ram>("RAM", total);
        striped_ = {};
        mapBanks();
    }
    // a cache simm, before power-on: its size straps and its tags
    void fitCache(size_t bytes) {
        straps_.cacheBytes = bytes;
        tags_.assign(bytes / kLineBytes, 0);
        set(kCacheConfig, cacheStraps());
    }
    Ram& ram() { return *ram_; }
    const uint32_t& changes() const { return changes_; }

    void reset() {
        register_ = {};
        set(kCpuId, kCpuIdTnt);
        set(kRevision, kRevision5);
        set(kBoardId, straps_.boardId);
        set(kCpuSpeed, straps_.cpuSpeed);
        set(kMemoryTiming0, 0b100'011'1'0);
        set(kMemoryTiming1, 0b010'011'00);
        set(kRefreshTiming, 0x61);
        set(kRomTiming, 0b1000'100'0);
        set(kWhoAmI, kPrimaryCpu);
        set(kSecondInterrupt, 0x80);
        set(kCacheConfig, cacheStraps());
        latchedTag_ = 0;
        dramReady_ = nextRefresh_ = 0;
        mapBanks();
    }

    uint8_t get(uint32_t reg) const { return register_[reg >> 4]; }

    // --- the windows the board decodes ---
    Device& registers() { return registerWindow_; }
    Device& dram() { return dramWindow_; }

    // n bytes of dram at a physical address in one piece, or null
    uint8_t* memoryBytes(uint32_t a, unsigned n) {
        if (a >= kDramSpace) return nullptr;
        const Granule g = map_[a / kGranuleBytes];
        if (g.bank < 0) return nullptr;
        const Bank& b = bank_[g.bank];
        const size_t span = b.chips.bytes() << g.striped;
        if (g.linear) {
            const size_t o = a & (span - 1);
            return o + n <= span ? ram_->data() + b.at + o : nullptr;
        }
        // the columns' low lines are the address's own in both modes
        if ((a & (kColumnRun - 1)) + n > kColumnRun) return nullptr;
        return ram_->data() + b.at + multiplexed(b, g, a);
    }

    // --- the bus, in its own clocks: TS* to the last TA* of a tenure begun at `now` ---
    unsigned readClocks(uint32_t a, bool burst, uint64_t now) {
        const bool rom = a >= kRomSpace;
        const uint64_t ready = dramReady_;
        const bool cached = lookUp(a, burst, false, now);
        // a line the look sent to dram moves its next free clock
        steady_.count += burst && (cached || rom) && dramReady_ == ready;
        if (cached) return kCacheFirst + (burst ? kLaterBeats : 0);
        if (rom) {
            const uint8_t v = get(kRomTiming);
            return (v >> 4) + 1 + (burst ? kLaterBeats * (v >> 1 & 7) : 0);
        }
        return unsigned(waitForDram(now) + dramClocks(a, burst, false));
    }
    unsigned writeClocks(uint32_t a, bool burst, uint64_t now) {
        if (lookUp(a, burst, true, now)) return kCacheFirst + (burst ? kLaterBeats : 0);
        return unsigned(waitForDram(now) + dramClocks(a, burst, true));
    }
    // another master's cycle leaves no line it wrote (2.3.5)
    void otherMaster(uint32_t a, bool write) {
        if (!write || !cacheOn()) return;
        uint16_t& t = tags_[index(a)];
        if (t & kValid && (t & kTagBits) == tagOf(a)) t = 0;
    }
    // the time from TS* to TEA* where no slave answers (3.2.10)
    unsigned timeoutClocks() const { return (get(kTimeout) ? get(kTimeout) : 256u) * 64u; }
    unsigned long long cacheHits() const { return hits_; }
    // cycles that leave the dram alone take the same time at any time
    PpcProcessor::SteadyTransfers& steady() { return steady_; }
    unsigned long long cacheMisses() const { return misses_; }

    std::string describe() const {
        char line[240];
        std::snprintf(line, sizeof line,
                      "hammerhead: timing $%02X $%02X, refresh $%02X, rom $%02X, arbiter $%02X, timeout $%02X, "
                      "cache $%02X diag $%02X, %llu hits %llu misses\n    banks:",
                      get(kMemoryTiming0), get(kMemoryTiming1), get(kRefreshTiming), get(kRomTiming), get(kArbiter),
                      get(kTimeout), get(kCacheConfig), get(kCacheDiagnostic), hits_, misses_);
        std::string s = line;
        for (unsigned i = 0; i < kBanks; ++i) {
            if (!bank_[i].chips.rows) continue;
            std::snprintf(line, sizeof line, " %u:$%08X%s%s", i, unsigned(baseOf(i)), modeOf(i) ? "m" : "",
                          stripes(i) ? "i" : "");
            s += line;
        }
        return s;
    }

private:
    struct Steady final : PpcProcessor::SteadyTransfers {
        explicit Steady(Hammerhead& h) : h_(h) {}
        void hold(unsigned slot) override {
            Held& s = held_[slot];
            s.tags = h_.tags_;
            s.latched = h_.latchedTag_;
            s.registers = h_.register_;
            s.hits = h_.hits_;
            s.misses = h_.misses_;
        }
        bool same(unsigned slot) const override {
            const Held& s = held_[slot];
            return s.latched == h_.latchedTag_ && s.registers == h_.register_ && s.tags == h_.tags_;
        }
        void measure(unsigned slot) override {
            Held& s = held_[slot];
            s.hits = h_.hits_ - s.hits;
            s.misses = h_.misses_ - s.misses;
        }
        void repeat(unsigned slot, unsigned long long passes) override {
            h_.hits_ += passes * held_[slot].hits;
            h_.misses_ += passes * held_[slot].misses;
        }

    private:
        struct Held {
            std::vector<uint16_t> tags;
            uint16_t latched = 0;
            std::array<uint8_t, kRegisterBytes / 16> registers{};
            unsigned long long hits = 0, misses = 0;  // as held, then a pass's
        };
        Hammerhead& h_;
        std::array<Held, kSlots> held_;
    };

    static constexpr uint32_t kGranuleBytes = 4u << 20;  // a base's step, address bit 9
    static constexpr uint32_t kColumnRun = 2048;
    static constexpr unsigned kLaterBeats = 3, kCacheFirst = 2;

    struct Bank {
        Geometry chips;
        size_t at = 0;
        uint8_t nativeMode = 0;
    };
    struct Granule {
        int8_t bank = -1;
        bool striped = false, linear = false;
        uint8_t mode = 0;
    };

    void set(uint32_t reg, uint8_t v) { register_[reg >> 4] = v; }
    uint32_t baseOf(unsigned bank) const {
        const uint32_t msb = get(kBank0 + bank * 0x20), lsb = get(kBank0 + bank * 0x20 + 0x10);
        return ((msb & kBaseHigh) << 8 | lsb) * kGranuleBytes;
    }
    unsigned modeOf(unsigned bank) const { return get(kBank0 + bank * 0x20) & kAddressMode ? 1 : 0; }
    // the board's own pair is always interleaved (table 32)
    bool stripes(unsigned even) const {
        return !(even & 1) && (even == 0 || (get(kBank0 + even * 0x20) & kInterleave));
    }

    // --- the dram address multiplexer (tables 34, 35): DR0 to DR11, powerpc bit numbers ---
    // [interleaved][mode][line]
    static constexpr uint8_t kRowBits[2][2][12] = {
        {{9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20}, {7, 8, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19}},
        {{8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19}, {6, 7, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18}}};
    static constexpr uint8_t kColumnBits[2][2][12] = {
        {{5, 6, 7, 8, 21, 22, 23, 24, 25, 26, 27, 28}, {6, 7, 9, 20, 21, 22, 23, 24, 25, 26, 27, 28}},
        {{4, 5, 6, 7, 20, 21, 22, 23, 24, 25, 26, 27}, {5, 6, 8, 19, 20, 21, 22, 23, 24, 25, 26, 27}}};
    // whether the lines the chips use are just the low address bits
    static bool linear(const Geometry& g, unsigned mode) {
        uint32_t used = 7;
        for (unsigned l = 0; l < g.rows; ++l) used |= 0x80000000u >> kRowBits[0][mode][11 - l];
        for (unsigned l = 0; l < g.columns; ++l) used |= 0x80000000u >> kColumnBits[0][mode][11 - l];
        return used == g.bytes() - 1;
    }
    // each chip line takes the address bit of the mode in force
    size_t multiplexed(const Bank& b, const Granule& g, uint32_t a) const {
        size_t o = a & (g.striped ? 15 : 7);
        auto line = [&](const uint8_t (&bits)[2][12], unsigned l) {
            if (a & (0x80000000u >> bits[g.mode][11 - l])) o |= 0x80000000u >> bits[b.nativeMode][11 - l];
        };
        for (unsigned l = 0; l < b.chips.rows; ++l) line(kRowBits[g.striped], l);
        for (unsigned l = 0; l < b.chips.columns; ++l) line(kColumnBits[g.striped], l);
        return o;
    }

    // a bank answers from its base up to the next bank's (table 32)
    void mapBanks() {
        map_.fill(Granule{});
        for (unsigned i = 0; i < kBanks; ++i) {
            const unsigned even = i & ~1u;
            const bool striped = stripes(even) && bank_[even].chips.rows && bank_[even].chips == bank_[even + 1].chips;
            if (!(i & 1)) stripe(even, striped);
            const Bank& b = bank_[striped ? even : i];
            Granule g;
            g.bank = b.chips.rows ? int8_t(striped ? even : i) : int8_t(-1);
            g.striped = striped;
            g.mode = uint8_t(modeOf(striped ? even : i));
            g.linear = g.mode == b.nativeMode;
            const uint32_t end = i + 1 < kBanks ? baseOf(i + 1) : kDramSpace;
            for (uint32_t a = baseOf(i); a < end; a += kGranuleBytes) map_[a / kGranuleBytes] = g;
        }
        ++changes_;
    }
    // an interleaved pair's doublewords alternate: its storage follows, so a line stays in one piece
    void stripe(unsigned even, bool on) {
        if (striped_[even / 2] == on) return;
        striped_[even / 2] = on;
        const size_t each = bank_[even].chips.bytes();
        uint8_t* p = ram_->data() + bank_[even].at;
        const std::vector<uint8_t> old(p, p + 2 * each);
        for (size_t o = 0; o < each; o += 8)
            for (size_t side = 0; side < 2; ++side) {
                const size_t apart = side * each + o, together = 2 * o + side * 8;
                std::copy_n(old.data() + (on ? apart : together), 8, p + (on ? together : apart));
            }
    }

    // --- dram timing (tables 3 to 5; 2.2.1) ---
    // begins once the last cycle's precharge and any refresh are over
    uint64_t waitForDram(uint64_t now) {
        const uint64_t period = get(kTestMode) & 0x80 ? 64 : std::max(1u, get(kRefreshTiming) * 4u);
        if (nextRefresh_ + 4 * period < now) nextRefresh_ = now - now % period;
        for (; nextRefresh_ <= now; nextRefresh_ += period)
            dramReady_ = std::max(dramReady_, nextRefresh_) + rasClocks() + prechargeClocks() + 1;
        const uint64_t wait = dramReady_ > now ? dramReady_ - now : 0;
        dramStart_ = now + wait;
        return wait;
    }
    unsigned rasClocks() const { return get(kMemoryTiming0) >> 5; }
    unsigned prechargeClocks() const { return get(kMemoryTiming0) >> 2 & 7; }
    unsigned dramClocks(uint32_t a, bool burst, bool write) {
        const unsigned cas = (write ? get(kMemoryTiming1) >> 5 : get(kMemoryTiming1) >> 2 & 7) + 1;
        const Granule g = a < kDramSpace ? map_[a / kGranuleBytes] : Granule{};
        // the first doubleword, TS* counted: 7 clocks at 50 MHz (table 6)
        unsigned n = 3 + rasClocks() + (write ? 0 : get(kMemoryTiming0) >> 1 & 1);
        // two cas cycles for four doublewords, or four
        if (burst) n += g.striped ? cas + 1 + (a >> 3 & 1) : kLaterBeats * cas;
        dramReady_ = dramStart_ + n + prechargeClocks() + 1;
        return n;
    }

    // --- the second-level cache's tags (2.3); memory always holds the lines' bytes ---
    static constexpr uint16_t kValid = 0x8000, kDirty = 0x4000, kTagBits = 0x3FFF;
    uint8_t cacheStraps() const {
        const size_t kb = straps_.cacheBytes >> 10;
        return uint8_t(kb == 0 ? 0 : kCacheFitted | (kb == 256 ? 1 : kb == 1024 ? 2 : kb == 4096 ? 3 : 0));
    }
    bool cacheOn() const { return get(kCacheConfig) & kCacheFitted && get(kCacheConfig) & (kCacheData | kCacheCode); }
    size_t index(uint32_t a) const { return a / kLineBytes & (tags_.size() - 1); }
    uint16_t tagOf(uint32_t a) const { return uint16_t(a / straps_.cacheBytes); }
    // a processor cycle's look; true when the cache takes or gives the data
    bool lookUp(uint32_t a, bool burst, bool write, uint64_t now) {
        if (tags_.empty()) return false;
        uint16_t& t = tags_[index(a)];
        const uint16_t before = t;
        const bool match = (t & kValid) && (t & kTagBits) == tagOf(a);
        bool taken = false;
        const uint8_t diagnostic = get(kCacheDiagnostic);
        if (diagnostic & kDiagnostic) {
            t = uint16_t(tagOf(a) | (diagnostic & kDiagnosticValid ? kValid : 0) |
                         (diagnostic & kDiagnosticDirty ? kDirty : 0));
        } else if (cacheOn() && (a < kDramSpace || get(kCacheConfig) & kCacheRom)) {
            const bool rom = a >= kRomSpace;
            if (burst && !(write && rom)) {
                taken = match || write;
                match ? ++hits_ : ++misses_;
                // a dirty victim goes to dram once the new line is in (2.3.4.4, 2.3.4.7)
                if (!match && before & kValid && before & kDirty) writeVictim(now);
                t = uint16_t(tagOf(a) | kValid | (write || (match && before & kDirty) ? kDirty : 0));
            } else if (write && match) {
                // a single write's line is written back and dropped (table 10)
                if (before & kDirty) writeVictim(now);
                t = 0;
            }
            set(kCacheDebug, uint8_t((match ? 0x80 : 0) | (write ? 0x20 : 0) | (burst && !match ? 0x10 : 0) |
                                     (burst ? 0x08 : 0)));
        }
        latchedTag_ = t;
        return taken;
    }
    void writeVictim(uint64_t now) {
        const unsigned cas = (get(kMemoryTiming1) >> 5) + 1;
        dramReady_ = std::max(dramReady_, now) + 3 + rasClocks() + cas + 1 + prechargeClocks() + 1;
    }

    // --- registers ---
    uint8_t readRegister(uint32_t reg) const {
        switch (reg) {
            case kTagHigh: return uint8_t(latchedTag_ >> 8);
            case kTagLow: return uint8_t(latchedTag_);
            default: return get(reg);
        }
    }
    void writeRegister(uint32_t reg, uint8_t v) {
        switch (reg) {
            case kCpuId: case kRevision: case kBoardId: case kCpuSpeed: case kBoardDram: case kWhoAmI:
            case kTagHigh: case kTagLow: case kCacheDebug: return;
            case kMemoryTiming0: set(reg, v & 0xFE); return;
            case kMemoryTiming1: set(reg, v & 0xFC); return;
            case kArbiter: set(reg, v & 0xFC); return;
            case kSecondInterrupt:
                // the second processor's INT*; none is fitted
                set(reg, v & 0x80);
                return;
            case kTestMode: set(reg, v & 0x80); return;
            case kCacheConfig: {
                const uint8_t streams = v & (kCacheData | kCacheCode);
                if (streams == kCacheData || streams == kCacheCode)
                    unbuilt("Hammerhead's cache for only code or only data");
                set(reg, uint8_t(cacheStraps() | (v & (kCacheData | kCacheCode | kCacheRom))));
                return;
            }
            case kCacheDiagnostic: set(reg, v & 0xE0); return;
            default:
                if (reg >= kBank0) {
                    const bool msb = !(reg & 0x10), odd = (reg - kBank0) & 0x20;
                    v = msb ? uint8_t(v & (odd ? 0x03 : 0x07)) : v;
                    if (get(reg) == v) return;
                    set(reg, v);
                    mapBanks();
                    return;
                }
                set(reg, v);
        }
    }
    void unbuilt(const std::string& what) {
        if (notBuilt_) notBuilt_(what);
    }

    // each register drives D0-D7; the rest of the bus is undefined, read here as zero
    struct RegisterWindow : Device {
        Hammerhead& h;
        std::string name_ = "Hammerhead";
        explicit RegisterWindow(Hammerhead& q) : h(q) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool write = c.kind == AccessKind::Write;
            const uint32_t reg = uint32_t(a) & ~0xFu;
            const bool named = reg <= kCacheDebug || (reg >= kBank0 && reg < kRegisterBytes);
            if (!named) {
                char what[64];
                std::snprintf(what, sizeof what, "Hammerhead's address $%08X", unsigned(kRegisterBase + a));
                h.unbuilt(what);
            }
            const unsigned down = 8 * (c.size - 1);
            const bool drives = named && !(a & 0xF);
            if (write) {
                if (drives) h.writeRegister(reg, uint8_t(c.data >> down));
                c.completeWrite();
                return;
            }
            c.completeRead(drives ? BusData(h.readRegister(reg)) << down : BusData(0));
            c.steady = true;
        }
    };

    struct DramWindow : Device {
        Hammerhead& h;
        std::string name_ = "RAM";
        explicit DramWindow(Hammerhead& q) : h(q) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }
        bool holdsMemory(Address a, unsigned size) const override {
            return h.memoryBytes(uint32_t(a), size) != nullptr;
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            uint8_t* m = h.memoryBytes(uint32_t(a), c.size);
            if (!m) {
                c.termination = Termination::Dtack;  // an empty bank: no chip drives the bus
                return;
            }
            if (c.kind == AccessKind::Write) {
                writeBigEndian(m, c.size, c.data);
                c.completeWrite();
            } else {
                c.completeRead(readBigEndian(m, c.size));
            }
        }
    };

    Straps straps_;
    NotBuilt notBuilt_;
    RegisterWindow registerWindow_;
    DramWindow dramWindow_;
    std::array<uint8_t, kRegisterBytes / 16> register_{};
    std::array<Bank, kBanks> bank_{};
    std::array<bool, kBanks / 2> striped_{};
    std::array<Granule, kDramSpace / kGranuleBytes> map_{};
    std::unique_ptr<Ram> ram_ = std::make_unique<Ram>("RAM", 0);
    uint32_t changes_ = 0;
    std::vector<uint16_t> tags_;
    uint16_t latchedTag_ = 0;
    uint64_t dramReady_ = 0, dramStart_ = 0, nextRefresh_ = 0;
    unsigned long long hits_ = 0, misses_ = 0;
    Steady steady_{*this};
};

}  // namespace happymac
