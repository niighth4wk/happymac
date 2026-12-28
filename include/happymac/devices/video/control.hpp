// control.hpp - control and chaos, the 7500 and 8500's video: a pci bridge and its frame buffer
// references: Power Macintosh 8500/7500 ERS 062-1457 ("TNT ERS") ch. 2 (the bridge, table 13); Power Macintosh
//             7500 and 8500 Developer Note ch. 2; the registers as the ROM's Control firmware and driver set them

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/expansion/bandit.hpp"
#include "happymac/devices/video/monitor.hpp"

namespace happymac {

// the video bridge, at $F000_0000. control answers configuration cycles in the bridge's place:
// its registers and the frame buffer are wherever its base registers put them
class Control : public Bandit {
public:
    static constexpr uint32_t kControlIdentity = 0x0003106B;
    static constexpr uint32_t kControlClass = 0xFF000001;  // no source prints it
    // the processor addresses it answers, bandit's mask in the first base register's place (the firmware sets it so)
    static constexpr unsigned kMaskRegister = 0x10;
    static constexpr unsigned kRegisterBar = 0x14, kFrameBufferBar = 0x18;
    static constexpr uint32_t kRegisterBytes = 0x1000, kFrameBufferBytes = 64u << 20;

    // --- the frame buffer's window, from its base ---
    // this half keeps each byte's address; the lower half turns them for a little endian processor
    static constexpr uint32_t kBigEndian = 0x00800000, kApertureBytes = 0x00800000;
    static constexpr uint32_t kFirstBankStraight = 0x00400000, kSecondBankStraight = 0x00600000;
    static constexpr uint32_t kBankBytes = 2u << 20;

    // --- registers, a long every 16 bytes ---
    enum Register : uint32_t {
        kCounter = 0x000,
        // swatch: the vertical in half lines, the horizontal in its clocks
        kVfp = 0x020, kVal = 0x030, kVhalfLines = 0x070,
        kShiftStart = 0x080, kHfp = 0x0A0, kHal = 0x0B0, kHperiod = 0x0D0, kLastTiming = 0x110,
        kSwatchControl = 0x120, kStart = 0x130, kPitch = 0x140, kSense = 0x150, kVramMode = 0x160,
        kLoadClocks = 0x170, kRefresh = 0x180, kInterruptEnable = 0x190, kInterruptStatus = 0x1A0,
        kLastRegister = kInterruptStatus,
    };
    static constexpr uint32_t kSwatchOff = 1u << 10, kInterlaced = 1u << 8;
    static constexpr uint32_t kSecondBank = 1u << 3, kWide = 1u << 6;
    static constexpr uint32_t kBlankingBit = 1u << 2, kAcknowledge = 1u << 3;
    static constexpr unsigned kSenseReleased = 3, kSensePins = 6;

    using NotBuilt = std::function<void(const std::string&)>;

    // vram: 2 MB, one bank, or 4 MB, two
    Control(size_t vramBytes, NotBuilt notBuilt)
        : Bandit("Control", 0, Kind{kControlIdentity, kControlClass, kMaskRegister}),
          notBuilt_(std::move(notBuilt)), window_(*this) {
        vram_.assign(vramBytes, 0);
        onNotBuilt(notBuilt_);
        clearRegisters();
    }

    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }
    size_t vramBytes() const { return vram_.size(); }

    void attach(Scheduler& scheduler, Tick masterRate) {
        scheduler_ = &scheduler;
        rate_ = masterRate;
    }
    void onVideoInterrupt(std::function<void(bool)> f) { videoInterrupt_ = std::move(f); }
    // where the frame buffer's straight-through half went, 0 while it has no address
    void onFrameBufferMove(std::function<void(uint32_t)> f) { frameBufferMoved_ = std::move(f); }
    Device& frameBuffer() { return window_; }
    // swatch's clock, the dac's division of the dot clock
    void setVideoClock(double hz) {
        if (hz == videoClock_) return;
        videoClock_ = hz;
        startFrames();
    }

    void clearRegisters() override {
        Bandit::clearRegisters();
        registers_.set(kRegisterBar, 0, ~(kRegisterBytes - 1));
        registers_.set(kFrameBufferBar, 0, ~(kFrameBufferBytes - 1));
        std::fill(std::begin(register_), std::end(register_), 0);
        set(kSwatchControl, kSwatchOff);
        blanked_ = false;
        updateVideoInterrupt();
        startFrames();
        configured();
    }

    // configuration cycles, then control's own two windows
    bool pciAccess(PciCycle& c) override {
        if (c.space == PciCycle::Space::Configuration) return Bandit::pciAccess(c);
        if (c.space != PciCycle::Space::Memory) return false;
        const uint32_t own = registers_.get(kRegisterBar), buffer = registers_.get(kFrameBufferBar);
        if (own && c.address - own < kRegisterBytes) {
            registerCycle(c, c.address - own);
            return true;
        }
        if (buffer && c.address - buffer < kFrameBufferBytes) {
            // the machine decodes the half that is built itself
            unbuilt("Control's little endian aperture, or one past the frame buffer,");
            c.data = 0;
            return true;
        }
        return false;
    }

    // --- the picture ---
    bool running() const { return framePeriod_ != 0; }
    // every sync output off, as sleep leaves them: the monitor goes dark
    bool syncsOff() const { return (get(kVramMode) & kSyncsOff) == kSyncsOff; }
    double videoClock() const { return videoClock_; }
    bool interlaced() const { return get(kSwatchControl) & kInterlaced; }
    unsigned activeClocks() const { return get(kHfp) > get(kHal) ? get(kHfp) - get(kHal) : 0; }
    unsigned activeLines() const {
        const uint32_t half = get(kVfp) > get(kVal) ? get(kVfp) - get(kVal) : 0;
        return interlaced() ? half : half / 2;
    }
    unsigned long long frames() const { return frames_; }
    // the vram loads that pass before the first pixel: the cursor's come in them
    unsigned loadsBeforePicture() const {
        const int clocks = 1 << get(kLoadClocks);
        const int early = int(get(kHal)) + std::min(1, 3 - clocks) - int(get(kShiftStart));
        return early > 0 ? unsigned(early / clocks) : 0;
    }
    // byte x of a line's loads, as the dac takes them
    uint8_t shiftedByte(unsigned line, unsigned x, unsigned loadBytes, bool firstBank) const {
        const uint32_t row = get(kPitch) / (interlaced() ? 2 : 1);
        const uint32_t a = get(kStart) + line * row + x;
        if (get(kVramMode) & kWide) {
            if (loadBytes != 16) return kUndriven;
            const uint8_t* p = wideByte(a & (2 * kBankBytes - 1));
            return p ? *p : kUndriven;
        }
        // one bank drives its own half of the dac's bus
        if (loadBytes != 8 || firstBank == bool(get(kVramMode) & kSecondBank)) return kUndriven;
        const uint8_t* p = bankByte(firstBank ? 0 : 1, a & (kBankBytes - 1));
        return p ? *p : kUndriven;
    }

    // the second stream's own way to vram, through the same window
    uint8_t secondStreamByte(uint32_t at) const {
        const uint8_t* p = const_cast<Control*>(this)->apertureByte(at & (kApertureBytes - 1));
        return p ? *p : kUndriven;
    }

    std::string describe() const {
        char line[320];
        std::snprintf(line, sizeof line,
                      "control: registers $%08X, frame buffer $%08X, mask $%08X, swatch $%03X, hal %u hfp %u period %u "
                      "shift %u, val %u vfp %u of %u, clock %.3f MHz, start $%X, pitch %u, vram $%03X, load %u, "
                      "frames %llu, int enable $%X",
                      unsigned(registers_.get(kRegisterBar)), unsigned(registers_.get(kFrameBufferBar)),
                      unsigned(addressMask()), unsigned(get(kSwatchControl)), unsigned(get(kHal)), unsigned(get(kHfp)),
                      unsigned(get(kHperiod)), unsigned(get(kShiftStart)), unsigned(get(kVal)), unsigned(get(kVfp)),
                      unsigned(get(kVhalfLines)), videoClock_ / 1e6, unsigned(get(kStart)), unsigned(get(kPitch)),
                      unsigned(get(kVramMode)), unsigned(get(kLoadClocks)), frames_, unsigned(get(kInterruptEnable)));
        return line;
    }

protected:
    void configured() override {
        const uint32_t b = registers_.get(kFrameBufferBar);
        if (b == frameBufferAt_) return;
        frameBufferAt_ = b;
        if (frameBufferMoved_) frameBufferMoved_(b ? b + kBigEndian : 0);
    }

private:
    static constexpr uint8_t kUndriven = 0xFF;
    static constexpr uint32_t kSyncsOff = 0xF00;
    static constexpr uint32_t kTimingBits = 0xFFF;

    uint32_t get(uint32_t reg) const { return register_[reg >> 4]; }
    void set(uint32_t reg, uint32_t v) { register_[reg >> 4] = v; }
    void unbuilt(const std::string& what) {
        if (notBuilt_) notBuilt_(what);
    }

    // --- vram: banks of 64 bits; wide, a3 picks the bank ---
    const uint8_t* bankByte(unsigned bank, uint32_t a) const {
        const size_t at = size_t(bank) * kBankBytes + a;
        return at < vram_.size() ? &vram_[at] : nullptr;
    }
    const uint8_t* wideByte(uint32_t a) const { return bankByte(a >> 3 & 1, a >> 4 << 3 | (a & 7)); }
    // a byte of the aperture; null where no chip is
    uint8_t* apertureByte(uint32_t a) {
        const uint8_t* p = nullptr;
        if (a >= kSecondBankStraight) p = bankByte(1, a - kSecondBankStraight);
        else if (a >= kFirstBankStraight) p = bankByte(0, a - kFirstBankStraight);
        else if (get(kVramMode) & kWide) p = wideByte(a);
        else if (a < kBankBytes) p = bankByte(0, a);
        else unbuilt("Control's frame buffer past 2 MB while it is one bank wide");
        return const_cast<uint8_t*>(p);
    }

    // --- registers: little endian longs ---
    static uint32_t bitsOf(uint32_t reg) {
        switch (reg) {
            case kSwatchControl: return 0x7FF;
            case kStart: return 0x3FFFFF;
            case kPitch: return 0x7FFF;
            case kSense: return 0x3F;
            case kVramMode: return 0xFFF;
            case kLoadClocks: return 0x3;
            case kRefresh: return 0x3FF;
            case kInterruptEnable: return 0xF;
            default: return kTimingBits;
        }
    }
    void registerCycle(PciCycle& c, uint32_t offset) {
        const uint32_t reg = offset & ~0xFu;
        if (reg > kLastRegister || (offset & 0xC)) {
            char what[64];
            std::snprintf(what, sizeof what, "Control's register $%03X", unsigned(offset));
            unbuilt(what);
            return;
        }
        const unsigned shift = 8 * (offset & 3);
        const uint32_t lanes = (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << shift;
        if (c.write) {
            writeRegister(reg, (get(reg) & ~lanes) | (c.data << shift & lanes));
            return;
        }
        c.data = (readRegister(reg) & lanes) >> shift;
        c.steady = reg != kCounter;
    }
    uint32_t readRegister(uint32_t reg) const {
        switch (reg) {
            case kCounter: return halfLinesIn();
            case kSense: {
                // a line left alone shows the monitor's level, one driven its own
                const uint8_t released = uint8_t(get(kSense) >> kSenseReleased & 7), out = uint8_t(get(kSense) & 7);
                const uint8_t monitor = monitor_->levels(uint8_t(released | out));
                return get(kSense) | uint32_t(monitor) << kSensePins;
            }
            case kInterruptStatus: return blanked_ ? kBlankingBit : 0;
            default: return get(reg);
        }
    }
    void writeRegister(uint32_t reg, uint32_t v) {
        v &= bitsOf(reg);
        if (reg == kCounter || reg == kInterruptStatus) return;
        const bool moved = v != get(reg);
        set(reg, v);
        if (reg == kInterruptEnable) {
            if (v & 3) unbuilt("Control's interrupts besides vertical blanking");
            if (!(v & kAcknowledge)) blanked_ = false;
            updateVideoInterrupt();
        } else if (reg == kVramMode && moved) {
            // an idle loop's reads of the window hold only while its map does
            if (frameBufferMoved_) frameBufferMoved_(frameBufferAt_ ? frameBufferAt_ + kBigEndian : 0);
        } else if (moved && ((reg == kSwatchControl) || reg == kVfp || reg == kVhalfLines || reg == kHperiod)) {
            startFrames();
        }
    }

    // --- swatch: a frame is kVhalfLines half lines of kHperiod + 1 clocks a line ---
    void updateVideoInterrupt() {
        const bool on = blanked_ && (get(kInterruptEnable) & kBlankingBit);
        if (on == interruptOn_) return;
        interruptOn_ = on;
        if (videoInterrupt_) videoInterrupt_(on);
    }
    void startFrames() {
        const bool possible = scheduler_ && videoClock_ > 0 && !(get(kSwatchControl) & kSwatchOff) && get(kHperiod) &&
                              get(kVhalfLines);
        const double half = possible ? double(get(kHperiod) + 1) / 2 / videoClock_ * double(rate_) : 0;
        const Tick period = possible ? std::max<Tick>(1, Tick(half * get(kVhalfLines))) : 0;
        const uint32_t blanking = std::min(get(kVfp), get(kVhalfLines));
        if (period == framePeriod_ && blanking == blankingAt_) return;
        ++generation_;
        halfLine_ = half;
        framePeriod_ = period;
        blankingAt_ = blanking;
        if (!period) return;
        frameStart_ = scheduler_->now();
        scheduleBlanking(frameStart_ + std::max<Tick>(1, Tick(half * blanking)));
    }
    void scheduleBlanking(Tick at) {
        const uint64_t mine = generation_;
        scheduler_->schedule(at, [this, mine, at] {
            if (mine != generation_) return;
            ++frames_;
            blanked_ = true;
            updateVideoInterrupt();
            scheduleBlanking(at + framePeriod_);
        }, "Control's vertical blanking");
    }
    uint32_t halfLinesIn() const {
        if (!framePeriod_) return 0;
        return uint32_t(double((scheduler_->now() - frameStart_) % framePeriod_) / halfLine_);
    }

    // the processor's straight way to vram, 64 bits at a time
    struct FrameBufferWindow : Device {
        Control& v;
        std::string name_ = "VRAM";
        explicit FrameBufferWindow(Control& q) : v(q) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }
        bool holdsMemory(Address a, unsigned size) const override {
            const uint32_t at = uint32_t(a);
            if (at < kFirstBankStraight && at >= kBankBytes && !(v.get(kVramMode) & kWide)) return false;
            return v.apertureByte(at) && v.apertureByte(at + size - 1);
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool write = c.kind == AccessKind::Write;
            BusData r = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                const uint32_t at = uint32_t(a) + i;
                uint8_t* p = v.apertureByte(at);
                uint8_t& held = v.held_[at & 7];
                const unsigned shift = 8 * (c.size - 1 - i);
                if (write) {
                    held = uint8_t(c.data >> shift);
                    if (p) *p = held;
                } else {
                    // no chip: the bus keeps what it last carried
                    if (p) held = *p;
                    r |= BusData(held) << shift;
                }
            }
            if (write) c.completeWrite();
            else c.completeRead(r);
        }
    };

    NotBuilt notBuilt_;
    FrameBufferWindow window_;
    uint32_t register_[(kLastRegister >> 4) + 1] = {};
    std::vector<uint8_t> vram_;
    uint8_t held_[8] = {};
    uint32_t frameBufferAt_ = 0;
    const Monitor* monitor_ = &kMonitor13InchRgb;
    Scheduler* scheduler_ = nullptr;
    Tick rate_ = 1, framePeriod_ = 0, frameStart_ = 0;
    double videoClock_ = 0, halfLine_ = 0;
    uint32_t blankingAt_ = 0;
    uint64_t generation_ = 0;
    unsigned long long frames_ = 0;
    bool blanked_ = false, interruptOn_ = false;
    std::function<void(bool)> videoInterrupt_;
    std::function<void(uint32_t)> frameBufferMoved_;
};

}  // namespace happymac
