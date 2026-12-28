// platinum.hpp - platinum and iridium, the power macintosh 7200's memory and video controller
// references: Platinum ASIC ERS 1.0 (15 May 1995); Power Macintosh 7200 Developer Note ch. 2, 4

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/controllers/platinum_cache.hpp"
#include "happymac/devices/controllers/quickdraw_accelerator.hpp"
#include "happymac/devices/video/monitor.hpp"

namespace happymac {

// registers every 16 bytes, 32 bits each; dram banks; the frame buffer; swatch.
// bit numbers in the comments are the powerpc's, 0 the most significant
class Platinum {
public:
    static constexpr uint32_t kRegisterBase = 0xF8000000, kRegisterBytes = 0x500;
    static constexpr uint32_t kVramBase = 0xF1000000, kVramWindow = 0x400000;
    static constexpr uint32_t kDramSpace = 0x80000000;
    static constexpr unsigned kBanks = 8;

    // --- register offsets (table 4-10) ---
    enum Register : uint32_t {
        kCpuId = 0x000, kRevision = 0x010, kRomTiming = 0x020, kCacheConfig = 0x030, kDramTiming = 0x040,
        kRefreshTiming = 0x050, kBase0 = 0x060, kBase7 = 0x0D0, kSoftware = 0x0E0, kPciMask = 0x0F0,
        kDisplayBase = 0x100, kRowWords = 0x120, kClockConfig = 0x130, kBufferConfig1 = 0x140,
        kBufferConfig2 = 0x150, kPageMode = 0x160, kSense = 0x170, kReset = 0x180, kDoubleBuffer = 0x190,
        kVideoTest = 0x1A0, kVramRefresh = 0x1B0,
        kSwatchMode = 0x200, kInterruptMask = 0x210, kInterruptStatus = 0x220, kClearCursor = 0x230,
        kClearAnimation = 0x240, kClearVbl = 0x250, kCursorLine = 0x260, kAnimationLine = 0x270,
        kCounterTest = 0x280, kHserr = 0x290, kHhalfLine = 0x2A0, kHeq = 0x2B0, kHsp = 0x2C0, kHbway = 0x2D0,
        kHbrst = 0x2E0, kHbp = 0x2F0, kHal = 0x300, kHfp = 0x310, kHpix = 0x320, kVhalfLines = 0x330,
        kVsync = 0x340, kVbpeq = 0x350, kVbp = 0x360, kVal = 0x370, kVfp = 0x380, kVfpeq = 0x390,
        kTimingAdjust = 0x3A0, kCurrentLine = 0x3B0,
        kForeground = 0x400, kBackground = 0x410, kSource = 0x420, kDestination = 0x430, kRowBytes = 0x440,
        kSize = 0x450, kControl1 = 0x460, kControl2 = 0x470, kCommand = 0x480, kList = 0x490,
        kSystemConfig = 0x4A0, kSleep = 0x4B0,
    };

    // --- fields ---
    static constexpr uint32_t kRevision3 = 0x30000000;  // a vti part, revision 3 (4.7.1)
    static constexpr uint32_t kCpuIdCatalyst = 0x30010000;
    static constexpr uint32_t kFullBanks = 1u << 12, kVideoEnable = 1u << 4, kInterlace = 1u << 2,
                              kLongSam = 1u << 1, kTwoMegabit = 1u << 0;
    static constexpr uint32_t kResetSwatch = 1u << 2, kResetRefresh = 1u << 1, kResetVram = 1u << 0;
    static constexpr uint32_t kSwatchDisabled = 1u << 0, kBlankToggles = 1u << 7;
    static constexpr uint32_t kVblBit = 1u << 0, kAnimationBit = 1u << 1, kCursorBit = 1u << 2;
    static constexpr uint32_t kBigEndianBus = 1u << 0, kDepthShift = 1, kDepthMask = 3;
    static constexpr uint32_t kSenseLines = 7;
    static constexpr uint32_t kDoubleBuffered = 1u << 0, kDisplayHigh = 1u << 1, kAccessHigh = 1u << 2;
    // the frame buffer window's second and upper halves (4.5.6, 4.5.7)
    static constexpr uint32_t kVirtualBuffer = 0x400000, kLittleAperture = 0x800000;
    // the watchdog's 8-bit counter of bus clocks (2.2)
    static constexpr unsigned kWatchdogClocks = 256;

    using NotBuilt = std::function<void(const std::string&)>;

    // cpuIdStraps: the register's strapped bits, latched from dAddr at reset
    Platinum(uint32_t cpuIdStraps, NotBuilt notBuilt)
        : straps_(cpuIdStraps), notBuilt_(std::move(notBuilt)), cache_([this](const std::string& what) { unbuilt(what); }),
          registerWindow_(*this), dramWindow_(*this), vramWindow_(*this) {
        reset();
    }
    Platinum(const Platinum&) = delete;
    Platinum& operator=(const Platinum&) = delete;

    // --- memory fitted, before power-on ---
    // a bank's chips, 64 bits wide: row and column address lines (table 4-4)
    struct Geometry {
        unsigned rows = 0, columns = 0;
        size_t bytes() const { return rows ? size_t(8) << (rows + columns) : 0; }
    };
    static constexpr Geometry k8Mb{10, 10}, k32Mb{11, 11};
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
        ++changes_;
    }
    Ram& ram() { return *ram_; }
    const uint32_t& changes() const { return changes_; }
    // 1 MB is half a bank, on the bus's lower 32 bits; 2 MB one bank, 4 MB two (4.5)
    void fitVram(size_t bytes) { vram_.assign(bytes, 0); }
    size_t vramBytes() const { return vram_.size(); }

    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }
    QuickDrawAccelerator& accelerator() { return accelerator_; }
    const QuickDrawAccelerator& accelerator() const { return accelerator_; }
    // the accelerator's own way to the frame buffer; vram that is not there reads ones
    void frameBufferTransfer(uint32_t a, unsigned n, uint8_t* data, bool write) {
        for (unsigned i = 0; i < n; ++i) {
            uint8_t* b = vramByte(buffered((a + i) & (kVramWindow - 1), accessBuffer()));
            if (!write) data[i] = b ? *b : 0xFF;
            else if (b) *b = data[i];
        }
    }

    void attach(Scheduler& scheduler, Tick masterRate) {
        scheduler_ = &scheduler;
        rate_ = masterRate;
    }
    void onVideoInterrupt(std::function<void(bool)> f) { videoInterrupt_ = std::move(f); }
    // VidClk, from the dac's pixel clock
    void setVideoClock(double hz) {
        videoClock_ = hz;
        startFrames();
    }

    // sleep mode: the system clocks slowed (ERS 4.7.4)
    void onSleepChange(std::function<void()> f) { sleepChanged_ = std::move(f); }
    bool asleep() const { return get(kSleep) & 1; }

    void reset() {
        for (uint32_t& r : register_) r = 0;
        accelerator_.reset();
        cache_.reset();
        shownHigh_ = false;
        if (sleepChanged_) sleepChanged_();
        set(kCpuId, kCpuIdCatalyst | straps_);
        set(kRevision, kRevision3);
        set(kDramTiming, 0xEFF);
        set(kRefreshTiming, 0x1F4);
        for (unsigned i = 0; i < kBanks; ++i) set(kBase0 + i * 0x10, i << 27);
        set(kDisplayBase, kVramBase);
        set(kBufferConfig1, 0x1F00);
        set(kBufferConfig2, 0x1FFF);
        set(kSense, kSenseLines);
        set(kReset, kResetSwatch | kResetRefresh | kResetVram);
        set(kVideoTest, 0xC00);
        set(kVramRefresh, 0x1F4);
        set(kSwatchMode, 0xFFD);
        set(kHhalfLine, 0xFFF);
        set(kSystemConfig, kBigEndianBus);
        status_ = 0;
        updateVideoInterrupt();
        startFrames();
        ++changes_;
    }

    uint32_t get(uint32_t reg) const { return register_[reg >> 4]; }

    // --- the windows the board decodes ---
    Device& registers() { return registerWindow_; }
    Device& dram() { return dramWindow_; }
    Device& vram() { return vramWindow_; }
    PlatinumCache& cache() { return cache_; }
    const PlatinumCache& cache() const { return cache_; }

    // n bytes of dram at a physical address in one piece, or null
    uint8_t* memoryBytes(uint32_t a, unsigned n) {
        const Bank* b = bankOf(a);
        if (!b || !b->chips.rows) return nullptr;
        const size_t size = b->chips.bytes();
        if (b->mode == b->nativeMode) {
            const size_t o = a & (size - 1);
            return o + n <= size ? ram_->data() + b->at + o : nullptr;
        }
        // the column's low eight lines are the address's own in both modes
        if ((a & (kColumnRun - 1)) + n > kColumnRun) return nullptr;
        return ram_->data() + b->at + multiplexed(*b, a);
    }

    // --- processor bus clocks, TS* to the last TA* (tables 4-2, 4-6, 4-9) ---
    struct Clocks {
        unsigned first = 0, beat = 0;
        unsigned precharge = 2;
    };
    Clocks romClocks() const {
        const uint32_t v = get(kRomTiming);
        return {9 - (v >> 2 & 3), 6 - (v & 3), 0};
    }
    // hit: page mode with the row still open
    Clocks dramClocks(bool write, bool hit) const { return memoryClocks(get(kDramTiming), 0, write, hit); }
    Clocks vramClocks(bool write, bool hit) const { return memoryClocks(get(kBufferConfig2), 2, write, hit); }
    bool dramPageMode() const { return get(kDramTiming) >> 8 & 1; }
    bool vramPageMode() const { return get(kPageMode) & 1; }
    // a row's bytes: 256 or more doublewords; the smallest column count fitted
    uint32_t dramRow(uint32_t a) const {
        const Bank* b = bankOf(a);
        return b ? a / kColumnRun * kBanks + uint32_t(b - bank_) : ~0u;
    }
    unsigned refreshPeriodClocks() const { return std::max(1u, unsigned(get(kRefreshTiming) & 0xFFF)); }
    // a cas-before-ras refresh and its precharge (figure 2-5)
    unsigned refreshClocks() const {
        const uint32_t v = get(kDramTiming);
        return 6 + (v >> 1 & 1) + ((v >> 1 & 1) & (v & 1)) + 2 + (v >> 2 & 1);
    }
    // whether the watchdog leaves an address to bandit (the pci mask register)
    bool pciOwns(uint32_t a) const {
        const uint32_t mask = get(kPciMask);
        const unsigned coarse = a >> 28;
        return coarse == 0xF ? mask >> (a >> 24 & 0xF) & 1u : mask >> (16 + coarse) & 1u;
    }

    // --- video ---
    bool videoRunning() const { return framePeriod_ != 0; }
    double videoClock() const { return videoClock_; }
    // the clocks between loads of the dac: ClkConfig divides VidClk (4.7.2)
    unsigned loadDivisor() const {
        const uint32_t d = get(kClockConfig) & 0xFF;
        return d == 0xFF ? 1 : d + 2;
    }
    unsigned bitsPerPixel() const { return 8u << (get(kSystemConfig) >> kDepthShift & kDepthMask); }
    unsigned activeLines() const { return get(kVfp) > get(kVal) ? (get(kVfp) - get(kVal)) / 2 : 0; }
    // swatch clocks of picture a line
    unsigned activeClocks() const { return get(kHfp) > get(kHal) ? get(kHfp) - get(kHal) : 0; }
    bool pictureShown() const {
        return videoRunning() && (get(kBufferConfig1) & kVideoEnable) && (get(kSwatchMode) & kBlankToggles) &&
               !(get(kReset) & (kResetRefresh | kResetVram));
    }
    unsigned long long frames() const { return frames_; }
    // a displayed line's bytes, wrapping in the fitted vram
    uint8_t displayByte(unsigned line, unsigned x) const {
        const uint32_t start = (get(kDisplayBase) & (kVramWindow - 1) & ~0x1Fu) + line * (get(kRowWords) & 0x7FF8);
        const uint8_t* p = vramByte(buffered((start + x) & (kVramWindow - 1), shownHigh_));
        return p ? *p : 0xFF;
    }

    std::string describe() const {
        char line[320];
        std::snprintf(line, sizeof line,
                      "platinum: rom $%X, dram $%03X, refresh $%X, fb1 $%04X, fb2 $%04X, reset %u, base $%08X, row %u, "
                      "clkcfg %u, swatch mode $%03X, hal %u hfp %u hpix %u, vhl %u val %u vfp %u, clock %.3f MHz, "
                      "depth %u, frames %llu, int mask %u status %u",
                      unsigned(get(kRomTiming)), unsigned(get(kDramTiming)), unsigned(get(kRefreshTiming)),
                      unsigned(get(kBufferConfig1)), unsigned(get(kBufferConfig2)), unsigned(get(kReset)),
                      unsigned(get(kDisplayBase)), unsigned(get(kRowWords)), unsigned(get(kClockConfig)),
                      unsigned(get(kSwatchMode)), unsigned(get(kHal)), unsigned(get(kHfp)), unsigned(get(kHpix)),
                      unsigned(get(kVhalfLines)), unsigned(get(kVal)), unsigned(get(kVfp)), videoClock_ / 1e6,
                      bitsPerPixel(), frames_, unsigned(get(kInterruptMask)), unsigned(status_));
        std::string s = line;
        s += "\n    banks:";
        for (unsigned i = 0; i < kBanks; ++i) {
            std::snprintf(line, sizeof line, " $%08X", unsigned(get(kBase0 + i * 0x10)));
            s += line;
        }
        if (cache_.fitted()) {
            std::snprintf(line, sizeof line, "\n    cache: config $%02X, %llu hits, %llu lines filled",
                          unsigned(cache_.readConfig()), cache_.hits(), cache_.misses());
            s += line;
        }
        return s;
    }

private:
    static constexpr uint32_t kColumnRun = 2048;  // address bits 21-31

    struct Bank {
        Geometry chips;
        size_t at = 0;
        uint8_t mode = 0, nativeMode = 0;
    };

    void set(uint32_t reg, uint32_t v) {
        register_[reg >> 4] = v;
        if (reg >= kBase0 && reg <= kBase7) bank_[(reg - kBase0) >> 4].mode = uint8_t(v >> 31);
    }

    // --- the dram address multiplexer (table 4-3): dAddr 12 to 0, powerpc bit numbers ---
    static constexpr uint8_t kRowBits[2][13] = {{5, 9, 10, 20, 11, 12, 13, 14, 15, 16, 17, 18, 19},
                                                {6, 7, 8, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19}};
    static constexpr uint8_t kColumnBits[2][13] = {{4, 5, 7, 6, 8, 21, 22, 23, 24, 25, 26, 27, 28},
                                                   {4, 5, 7, 9, 20, 21, 22, 23, 24, 25, 26, 27, 28}};
    // whether the lines the chips use are just the low address bits
    static bool linear(const Geometry& g, unsigned mode) {
        uint32_t used = 7;
        for (unsigned l = 0; l < g.rows; ++l) used |= 0x80000000u >> kRowBits[mode][12 - l];
        for (unsigned l = 0; l < g.columns; ++l) used |= 0x80000000u >> kColumnBits[mode][12 - l];
        return used == g.bytes() - 1;
    }
    // each chip line takes the address bit of the mode in force
    size_t multiplexed(const Bank& b, uint32_t a) const {
        size_t o = a & 7;
        auto line = [&](const uint8_t (&bits)[2][13], unsigned l) {
            if (a & (0x80000000u >> bits[b.mode][12 - l])) o |= 0x80000000u >> bits[b.nativeMode][12 - l];
        };
        for (unsigned l = 0; l < b.chips.rows; ++l) line(kRowBits, l);
        for (unsigned l = 0; l < b.chips.columns; ++l) line(kColumnBits, l);
        return o;
    }
    // the last bank whose base is not past the address (4.4.2)
    const Bank* bankOf(uint32_t a) const {
        if (a >= kDramSpace) return nullptr;
        for (unsigned i = kBanks; i-- > 0;)
            if ((register_[(kBase0 >> 4) + i] & 0x7FFFFFFF) <= a) return &bank_[i];
        return nullptr;
    }

    // dram and vram timing bits lie alike from the end, vram's two lower ones apart
    static Clocks memoryClocks(uint32_t v, unsigned shift, bool write, bool hit) {
        v >>= shift;
        Clocks c;
        if (write) {
            const unsigned cas = v >> 3 & 1;
            c.beat = 2 + cas;
            c.first = hit ? 2 + cas : 3 + cas + (v >> 4 & 1);
        } else {
            const unsigned cas1 = v >> 6 & 1, cas = cas1 + (cas1 & (v >> 5 & 1));
            c.beat = 3 + cas;
            c.first = hit ? 4 + cas : 6 + cas + (v >> 7 & 1);
        }
        c.precharge = 2 + (v >> 2 & 1);
        return c;
    }

    // --- registers ---
    uint32_t readRegister(uint32_t reg) {
        switch (reg) {
            case kBase0: return get(kBase0) & 0x80000000u;  // bank 0 starts at zero
            case kSense: {
                // the driven lines carry the test register's levels
                const uint32_t written = get(kSense) & kSenseLines;
                const uint32_t driven = ~written & kSenseLines, data = get(kVideoTest) >> 16 & kSenseLines;
                uint8_t released = uint8_t(written | (driven & data));
                const uint8_t pins = monitor_->levels(released);
                return (~pins & kSenseLines) | (~written & kSenseLines) << 3;
            }
            case kInterruptStatus: return status_;
            case kCommand: return accelerator_.status();
            case kCacheConfig: return cache_.readConfig();
            case kCurrentLine: return currentLine();
            case kClearCursor: case kClearAnimation: case kClearVbl: clearInterrupt(reg); return 0;
            default: return get(reg);
        }
    }
    void writeRegister(uint32_t reg, uint32_t v) {
        switch (reg) {
            case kCpuId: case kRevision: case kInterruptStatus: case kCurrentLine: return;
            case kCacheConfig:
                cache_.writeConfig(v);
                return;
            case kBufferConfig1: set(reg, 0xF00 | (v & (kFullBanks | 0x17))); return;
            case kDisplayBase: set(reg, kVramBase | (v & 0x3FFFE0)); return;
            case kSense: set(reg, v & kSenseLines); return;
            case kDoubleBuffer:
                set(reg, v & (kDoubleBuffered | kDisplayHigh | kAccessHigh));
                followDisplayBuffer();
                return;
            case kReset:
                set(reg, v & 7);
                startFrames();
                return;
            case kInterruptMask:
                set(reg, v & 7);
                updateVideoInterrupt();
                return;
            case kClearCursor: case kClearAnimation: case kClearVbl: clearInterrupt(reg); return;
            case kCursorLine: case kAnimationLine:
                set(reg, v & kLineBits);
                startLine(reg);
                return;
            case kSwatchMode: case kHpix: case kVhalfLines: case kVfp:
                if (get(reg) == v) return;
                set(reg, reg == kSwatchMode ? (v & 0xFD) | 0xF00 : v);
                startFrames();
                return;
            case kForeground: case kBackground: case kSource: case kDestination: case kRowBytes: case kSize:
            case kControl1: case kControl2:
                set(reg, v);
                accelerator_.registers = {get(kForeground), get(kBackground), get(kSource),   get(kDestination),
                                          get(kRowBytes),   get(kSize),       get(kControl1), get(kControl2)};
                return;
            // go multiple is not in this platinum (4.7.4)
            case kCommand:
                if (v & QuickDrawAccelerator::kGo) accelerator_.go();
                return;
            case kSystemConfig:
                if (!(v & kBigEndianBus)) unbuilt("Iridium's little endian bus");
                set(reg, v & 7);
                return;
            case kSleep:
                set(reg, v & 1);
                if (sleepChanged_) sleepChanged_();
                return;
            default:
                set(reg, v);
                if (reg >= kBase0 && reg <= kBase7) {
                    // the base has 2 MB steps, bits 1-10; bank 0's reads zero
                    set(reg, v & (reg == kBase0 ? 0x80000000u : 0xFFE00000u));
                    ++changes_;
                }
        }
    }
    QuickDrawAccelerator accelerator_;
    std::function<void()> sleepChanged_;
    void unbuilt(const std::string& what) {
        if (notBuilt_) notBuilt_(what);
    }

    // --- swatch ---
    void clearInterrupt(uint32_t reg) {
        status_ &= ~(reg == kClearVbl ? kVblBit : reg == kClearAnimation ? kAnimationBit : kCursorBit);
        updateVideoInterrupt();
    }
    void updateVideoInterrupt() {
        const bool on = (status_ & get(kInterruptMask)) != 0;
        if (on == interruptOn_) return;
        interruptOn_ = on;
        if (videoInterrupt_) videoInterrupt_(on);
    }
    // a frame is vHLINE half lines of hPIX + 2 clocks a line
    void startFrames() {
        ++generation_;
        framePeriod_ = 0;
        if (!scheduler_ || videoClock_ <= 0 || (get(kReset) & kResetSwatch) || (get(kSwatchMode) & kSwatchDisabled) ||
            !get(kHpix) || !get(kVhalfLines))
            return;
        halfLine_ = double(get(kHpix) + 2) / 2 / videoClock_ * double(rate_);
        framePeriod_ = std::max<Tick>(1, Tick(halfLine_ * get(kVhalfLines)));
        frameStart_ = scheduler_->now();
        scheduleBlanking(frameStart_ + Tick(halfLine_ * std::min(get(kVfp), get(kVhalfLines))));
        startLine(kCursorLine);
        startLine(kAnimationLine);
    }
    // the cursor line counts from the vertical zero, the animation line from the
    // first line of blanking (ERS 4.7.3)
    static constexpr uint32_t kLineBits = 0x7FF;
    void startLine(uint32_t reg) {
        const unsigned which = reg == kAnimationLine;
        ++lineGeneration_[which];
        if (!framePeriod_ || 2 * get(reg) >= get(kVhalfLines)) return;
        const uint32_t half = (2 * get(reg) + (which ? get(kVfp) : 0)) % get(kVhalfLines);
        Tick at = frameStart_ + Tick(halfLine_ * half);
        const Tick now = scheduler_->now();
        if (at < now) at += (now - at + framePeriod_ - 1) / framePeriod_ * framePeriod_;
        scheduleLine(which, at);
    }
    void scheduleLine(unsigned which, Tick at) {
        const uint64_t mine = lineGeneration_[which];
        scheduler_->schedule(at, [this, mine, which, at] {
            if (mine != lineGeneration_[which] || !framePeriod_) return;
            status_ |= which ? kAnimationBit : kCursorBit;
            updateVideoInterrupt();
            scheduleLine(which, at + framePeriod_);
        }, "Swatch line");
    }
    void scheduleBlanking(Tick at) {
        const uint64_t mine = generation_;
        scheduler_->schedule(at, [this, mine, at] {
            if (mine != generation_) return;
            shownHigh_ = get(kDoubleBuffer) & kDisplayHigh;
            ++frames_;
            status_ |= kVblBit;
            updateVideoInterrupt();
            scheduleBlanking(at + framePeriod_);
        }, "Swatch vertical blanking");
    }
    uint32_t currentLine() const {
        if (!framePeriod_) return 0;
        const Tick in = (scheduler_->now() - frameStart_) % framePeriod_;
        return uint32_t(double(in) / halfLine_) / 2;
    }

    // --- double buffering (4.5.6): a bank of vram for each buffer ---
    uint32_t bufferBytes() const {
        return (get(kBufferConfig1) & kTwoMegabit ? 1u << 21 : 1u << 20) >> (get(kBufferConfig1) & kFullBanks ? 0 : 1);
    }
    uint32_t buffered(uint32_t a, bool high) const {
        if (!(get(kDoubleBuffer) & kDoubleBuffered)) return a;
        return (a & (bufferBytes() - 1)) | (high ? bufferBytes() : 0);
    }
    bool accessBuffer() const { return get(kDoubleBuffer) & kAccessHigh; }
    // the displayed buffer changes only in vertical blanking
    void followDisplayBuffer() {
        if (framePeriod_) {
            const uint32_t half = uint32_t(double((scheduler_->now() - frameStart_) % framePeriod_) / halfLine_);
            if (half >= get(kVal) && half < get(kVfp)) return;
        }
        shownHigh_ = get(kDoubleBuffer) & kDisplayHigh;
    }

    // --- the frame buffer (4.5.1) ---
    uint8_t* vramByte(uint32_t a) { return const_cast<uint8_t*>(static_cast<const Platinum*>(this)->vramByte(a)); }
    const uint8_t* vramByte(uint32_t a) const {
        constexpr size_t kHalf = 1u << 20;
        const bool full = get(kBufferConfig1) & kFullBanks;
        size_t o;
        if (vram_.size() == kHalf) {
            // the only half bank is on data lines 32-63
            if (!full) return a < kHalf ? &vram_[a] : nullptr;
            if (!(a & 4) || a >= 2 * kHalf) return nullptr;
            o = (a >> 3) << 2 | (a & 3);
        } else {
            o = full ? a : (a & kHalf) << 1 | (a & (kHalf - 4)) << 1 | 4 | (a & 3);
        }
        return o < vram_.size() ? &vram_[o] : nullptr;
    }

    struct RegisterWindow : Device {
        Platinum& p;
        std::string name_ = "Platinum";
        explicit RegisterWindow(Platinum& q) : p(q) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool write = c.kind == AccessKind::Write;
            // the accelerator's registers lie in both chips, iridium's at $5xx (2.3)
            if (a >= kRegisterBytes && a <= kRegisterBytes + (kSystemConfig & 0xFF)) a -= 0x100;
            // the 601's first look, untranslated, is a cached line (the 7200 rom at $FFF0_3104)
            if (c.size == 8 && !write && a + 8 <= kRegisterBytes) {
                const uint64_t v = p.readRegister(uint32_t(a) & ~0xFu);
                c.completeRead(BusData(v << 32 | v));
                return;
            }
            // a narrower read: the register drives its word, the 601 takes its lanes
            const unsigned lane = unsigned(a & 3);
            if (!write && c.size < 4 && lane + c.size <= 4 && (a & 0xF) < 4 && a < kRegisterBytes) {
                const uint32_t v = p.readRegister(uint32_t(a) & ~0xFu) >> (8 * (4 - lane - c.size));
                c.completeRead(BusData(v & ((1u << (8 * c.size)) - 1)));
                return;
            }
            if (c.size != 4 || lane) {
                char what[80];
                std::snprintf(what, sizeof what, "a %u-byte %s Platinum's $%08X", c.size,
                              write ? "write to" : "read of", unsigned(kRegisterBase + a));
                p.unbuilt(what);
                if (write) c.completeWrite();
                else c.completeRead(0);
                return;
            }
            // the rest of a register's 16 bytes, and the unnamed ones, are undescribed
            const uint32_t reg = uint32_t(a) & ~0xFu;
            if (reg >= kRegisterBytes || (a & 0xF)) {
                char what[64];
                std::snprintf(what, sizeof what, "Platinum's address $%08X", unsigned(kRegisterBase + a));
                p.unbuilt(what);
            }
            if (write) {
                if (reg < kRegisterBytes) p.writeRegister(reg, uint32_t(c.data));
                c.completeWrite();
                return;
            }
            c.completeRead(reg < kRegisterBytes ? p.readRegister(reg) : 0);
            c.steady = reg != kCurrentLine && !(reg >= kClearCursor && reg <= kClearVbl);
        }
    };

    struct DramWindow : Device {
        Platinum& p;
        std::string name_ = "RAM";
        explicit DramWindow(Platinum& q) : p(q) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }
        bool holdsMemory(Address a, unsigned size) const override {
            return p.memoryBytes(uint32_t(a), size) != nullptr;
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            uint8_t* m = p.memoryBytes(uint32_t(a), c.size);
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

    struct VramWindow : Device {
        Platinum& p;
        std::string name_ = "VRAM";
        explicit VramWindow(Platinum& q) : p(q) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }
        bool holdsMemory(Address a, unsigned size) const override {
            auto held = [&](Address x) { return p.vramByte(p.buffered(uint32_t(x), p.accessBuffer())) != nullptr; };
            return a < kVramWindow && !(p.get(kReset) & kResetVram) && held(a) && held(a + size - 1);
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool write = c.kind == AccessKind::Write;
            if (p.get(kReset) & kResetVram) {
                // in reset the controller never gives TA* (4.7.2)
                p.unbuilt("a VRAM access while its controller is in reset, which hangs the bus,");
                if (write) c.completeWrite();
                else c.completeRead(0);
                return;
            }
            // the little endian aperture turns each pixel's bytes over (4.5.7)
            const uint32_t flip = a & kLittleAperture ? p.bitsPerPixel() / 8 - 1 : 0;
            // a write to the virtual buffer reaches both buffers (4.5.6)
            const bool both = write && (a & kVirtualBuffer) && (p.get(kDoubleBuffer) & kDoubleBuffered);
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                const uint32_t at = ((uint32_t(a) + i) ^ flip) & (kVramWindow - 1);
                uint8_t* b = p.vramByte(p.buffered(at, p.accessBuffer()));
                const unsigned shift = 8 * (c.size - 1 - i);
                if (write) {
                    if (b) *b = uint8_t(c.data >> shift);
                    uint8_t* other = both ? p.vramByte(p.buffered(at, !p.accessBuffer())) : nullptr;
                    if (other) *other = uint8_t(c.data >> shift);
                } else {
                    v |= BusData(b ? *b : 0xFF) << shift;
                }
            }
            if (write) c.completeWrite();
            else c.completeRead(v);
        }
    };

    uint32_t straps_;
    NotBuilt notBuilt_;
    PlatinumCache cache_;
    bool shownHigh_ = false;  // the buffer on the screen
    RegisterWindow registerWindow_;
    DramWindow dramWindow_;
    VramWindow vramWindow_;
    uint32_t register_[kRegisterBytes >> 4] = {};
    Bank bank_[kBanks];
    std::unique_ptr<Ram> ram_ = std::make_unique<Ram>("RAM", 0);
    uint32_t changes_ = 0;
    std::vector<uint8_t> vram_ = std::vector<uint8_t>(1u << 20);
    const Monitor* monitor_ = &kMonitor13InchRgb;
    Scheduler* scheduler_ = nullptr;
    Tick rate_ = 1;
    std::function<void(bool)> videoInterrupt_;
    uint64_t lineGeneration_[2] = {};  // cursor, animation
    double videoClock_ = 0, halfLine_ = 1;
    Tick framePeriod_ = 0, frameStart_ = 0;
    uint64_t generation_ = 0;
    unsigned long long frames_ = 0;
    uint32_t status_ = 0;
    bool interruptOn_ = false;
};

}  // namespace happymac
