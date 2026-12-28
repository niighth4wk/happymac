// valkyrie.hpp - valkyrie, the lc 630's video ic
// references: Macintosh LC 630/Quadra 630 Developer Note ch. 2, tables 3-13, 3-14; LC 475/Quadra 605 Developer Note table 2-3; LC 630 ROM video driver

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/devices/system/iic_register_slave.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/core/log.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// valkyrie at $50F2 A000; registers derived from the rom
// $00 mode, bit 7 darkens the screen while its blanks go on; $04 depth 0-4
// $10/$14 vbl clear and flag; $18 enable, via style; $1C sense
// clut at $50F2 4000: $0 address, $4 data, $8 gamma
// each mode runs at the DN's dot clock
class Valkyrie : public Device {
public:
    static constexpr Address kRegisterBlock = 0x1000;  // decoded span
    static constexpr unsigned kScreenOffset = 0x1000;  // "$F900 1000", VideoInfo +0
    enum Reg : unsigned {
        kMode = 0x00, kDepth = 0x04, kConfig = 0x0C, kClearVbl = 0x10, kStatus = 0x14,
        kEnable = 0x18, kSense = 0x1C,
    };
    static constexpr uint8_t kModeHold = 0x80;
    static constexpr uint8_t kSyncsOff = 0x60;  // both syncs, as the driver leaves them asleep
    static constexpr uint8_t kVblBit = 0x01;

    // one mode's timing (DN tables 3-13, 3-14)
    struct Timing {
        uint8_t mode;  // the byte written to $00, bits 4-0
        unsigned width, height;  // active pixels and lines
        unsigned pitch;  // pixels a line takes in memory
        unsigned dots, lines;  // totals
        double dotHz;
    };

    // stride: 4 bytes a register in the 68k machines, 8 in valkyrie-ar (the 5400's rom)
    explicit Valkyrie(std::string name, unsigned stride = 4) : name_(std::move(name)), scale_(stride / 4) {}
    const std::string& name() const override { return name_; }

    void attachClock(Scheduler& scheduler, const MasterClock& clock) {
        scheduler_ = &scheduler;
        clock_ = &clock;
    }
    // vbl interrupt, active low
    void attachInterrupt(Signal& line) {
        interrupt_ = &line;
        interruptDriver_ = line.addDriver();
        updateInterrupt();
    }
    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }

    void reset(bool asserted) override {
        if (!asserted) {
            restartTiming();
            return;
        }
        regs_.fill(0);
        regs_[kMode] = kModeHold;
        flag_ = false;
        rasterRuns_ = false;
        ++generation_;
        updateInterrupt();
    }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned r = unsigned(offset / scale_) & 0xFFu;
        if (c.kind == AccessKind::Write) {
            const uint8_t v = uint8_t(c.data >> (8u * (c.size - 1u)));
            write(r, v);
            c.completeWrite();
            return;
        }
        uint8_t v = r < regs_.size() ? regs_[r] : 0;
        // valkyrie-ar's driver polls the flag where it clears it
        if (r == kStatus || r == kClearVbl) v = flag_ ? kVblBit : 0;
        if (r == kSense) {
            const uint8_t released = uint8_t(~regs_[kSense] & 7u);
            v = uint8_t((monitor_->levels(released) & 7u) << 4 | (regs_[kSense] & 0x0Fu));
        }
        BusData d = 0;
        for (unsigned i = 0; i < c.size; ++i) d = (d << 8) | v;
        c.completeRead(d);
    }

    // the clut and dac at VDACAddr
    struct Clut : Device {
        Valkyrie& v;
        std::string name_;
        explicit Clut(Valkyrie& owner) : v(owner), name_(owner.name_ + " CLUT") {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const unsigned r = unsigned(offset / v.scale_) & 0xCu;
            if (c.kind == AccessKind::Write) {
                const uint8_t b = uint8_t(c.data >> (8u * (c.size - 1u)));
                if (r == 0x0) { v.clutAddress_ = b; v.clutComponent_ = 0; }
                else if (r == 0x4) v.writeEntry(v.clut_, b, 256);
                else if (r == 0x8) v.writeEntry(v.gamma_, b, 32);
                else v.dacControl_ = b;
                c.completeWrite();
                return;
            }
            uint8_t b = 0;
            if (r == 0x0) b = v.clutAddress_;
            else if (r == 0x4) b = v.readEntry(v.clut_, 256);
            else if (r == 0x8) b = v.readEntry(v.gamma_, 32);
            else b = v.dacControl_;
            BusData d = 0;
            for (unsigned i = 0; i < c.size; ++i) d = (d << 8) | b;
            c.completeRead(d);
        }
    };
    Clut& clut() { return clutDevice_; }

    // --- what the screen shows ---
    const Timing* timing() const {
        for (const Timing& t : kTimings)
            if (t.mode == (regs_[kMode] & kModeField)) return &t;
        return nullptr;
    }
    bool running() const { return !(regs_[kMode] & kModeHold) && timing() != nullptr; }
    unsigned bitsPerPixel() const { return 1u << (regs_[kDepth] > 4 ? 4 : regs_[kDepth]); }
    unsigned width() const { return running() ? timing()->width : 0u; }
    unsigned height() const { return running() ? timing()->height : 0u; }
    unsigned rowBytes() const { return running() ? timing()->pitch * bitsPerPixel() / 8u : 0u; }
    uint8_t modeByte() const { return regs_[kMode]; }
    uint8_t registerAt(unsigned r) const { return regs_[r & 0xFFu]; }
    // a monitor given no syncs goes dark
    bool syncsOff() const { return (regs_[kMode] & kSyncsOff) == kSyncsOff; }
    // a clut entry as the monitor gets it, 0xRRGGBB
    uint32_t clutEntry(unsigned i) const {
        if (syncsOff()) return 0;
        const auto& e = clut_[i & 0xFFu];
        return uint32_t(e[0]) << 16 | uint32_t(e[1]) << 8 | e[2];
    }
    // 16-bit pixel, 1-5-5-5: through the gamma table, in valkyrie-ar the clut's first 32 entries
    uint32_t directColour(uint16_t p) const {
        if (syncsOff()) return 0;
        const unsigned r = (p >> 10) & 31u, g = (p >> 5) & 31u, b = p & 31u;
        const auto& t = scale_ > 1 ? clut_ : gamma_;
        return uint32_t(t[r][0]) << 16 | uint32_t(t[g][1]) << 8 | t[b][2];
    }
    unsigned long long verticalInterrupts() const { return verticalInterrupts_; }
    const std::vector<std::array<uint8_t, 2>>& modeWrites() const { return modeWrites_; }

private:
    static constexpr uint8_t kModeField = 0x1F;
    // modes from the rom's parameter blocks; totals from the DNs
    static constexpr Timing kTimings[] = {
        {0x02, 512, 384, 512, 640, 407, 15.67e6},   // 12-inch color
        {0x06, 640, 480, 640, 864, 525, 30.24e6},   // 14-inch color
        {0x0B, 640, 480, 640, 800, 525, 25.18e6},   // VGA
        {0x09, 832, 624, 832, 1152, 667, 57.28e6},  // 16-inch color
        {0x0C, 800, 600, 800, 1056, 628, 40.00e6},  // SVGA, 60 Hz
        {0x0D, 800, 600, 800, 1040, 666, 50.00e6},  // SVGA, 72 Hz
        {0x0E, 1024, 768, 1024, 1344, 806, 65.00e6},  // EVGA, 60 Hz; valkyrie-ar's (Performa 6400 DN table 3-14)
        {0x0F, 1024, 768, 1024, 1328, 806, 75.00e6},  // EVGA, 70 Hz
    };

    void write(unsigned r, uint8_t v) {
        switch (r) {
        case kClearVbl:
            if (v & kVblBit) { flag_ = false; updateInterrupt(); }
            return;
        case kEnable: {
            const uint8_t which = uint8_t(v & 0x7Fu);
            regs_[kEnable] = (v & 0x80u) ? uint8_t(regs_[kEnable] | which)
                                         : uint8_t(regs_[kEnable] & ~which);
            updateInterrupt();
            return;
        }
        case kMode: {
            const Timing* const before = raster();
            regs_[kMode] = v;
            if (modeWrites_.size() < 64) modeWrites_.push_back({v, regs_[kDepth]});
            if (v & kModeField && !(v & kModeHold) && !timing()) {
                char text[80];
                std::snprintf(text, sizeof text, "Valkyrie mode $%02X has no timing", v);
                Log::info("video", text);
            }
            // the raster goes on under the hold: the driver waits for its blank there
            if (raster() != before || !rasterRuns_) restartTiming();
            return;
        }
        default:
            if (r < regs_.size()) regs_[r] = v;
        }
    }

    void writeEntry(std::array<std::array<uint8_t, 3>, 256>& table, uint8_t b, unsigned size) {
        table[clutAddress_ % size][clutComponent_] = b;
        if (++clutComponent_ == 3) { clutComponent_ = 0; ++clutAddress_; }
    }
    uint8_t readEntry(const std::array<std::array<uint8_t, 3>, 256>& table, unsigned size) {
        const uint8_t b = table[clutAddress_ % size][clutComponent_];
        if (++clutComponent_ == 3) { clutComponent_ = 0; ++clutAddress_; }
        return b;
    }

    void updateInterrupt() {
        if (!interrupt_) return;
        interrupt_->drive(interruptDriver_, !(flag_ && (regs_[kEnable] & kVblBit)));
    }

    // the raster runs in the reset's mode 0 too: the 5400's driver waits for a blank in it.
    // no source gives its totals; these are mode 6's, which that driver falls back to
    const Timing* raster() const { return timing() ? timing() : &kTimings[1]; }
    Tick frameTicks() const {
        const Timing* t = raster();
        if (!clock_) return 0;
        return Tick(std::llround(double(t->dots) * double(t->lines) / t->dotHz *
                                 double(clock_->masterRate())));
    }
    void restartTiming() {
        ++generation_;
        if (!scheduler_) return;
        rasterRuns_ = true;
        scheduleFrame();
    }
    void scheduleFrame() {
        const Tick frame = frameTicks();
        if (frame == 0) return;
        const uint64_t g = generation_;
        scheduler_->scheduleAfter(frame, [this, g] {
            if (g != generation_) return;
            flag_ = true;
            ++verticalInterrupts_;
            updateInterrupt();
            scheduleFrame();
        }, "Valkyrie vertical");
    }

    std::string name_;
    unsigned scale_;
    std::array<uint8_t, 0x100> regs_{};
    bool flag_ = false;
    bool rasterRuns_ = false;
    std::array<std::array<uint8_t, 3>, 256> clut_{};
    std::array<std::array<uint8_t, 3>, 256> gamma_{};
    uint8_t clutAddress_ = 0;
    unsigned clutComponent_ = 0;
    uint8_t dacControl_ = 0;
    const Monitor* monitor_ = &kMonitor13InchRgb;
    Scheduler* scheduler_ = nullptr;
    const MasterClock* clock_ = nullptr;
    Signal* interrupt_ = nullptr;
    int interruptDriver_ = 0;
    uint64_t generation_ = 0;
    unsigned long long verticalInterrupts_ = 0;
    std::vector<std::array<uint8_t, 2>> modeWrites_;
    Clut clutDevice_{*this};
};

// the dot clock generator, iic address $28; kept, not decoded
class ValkyrieClock : public IicRegisterSlave {
public:
    ValkyrieClock(Signal& data, Signal& clock, uint8_t address)
        : IicRegisterSlave(data, clock, address) {}
};

}  // namespace happymac
