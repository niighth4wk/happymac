// hpv_card.hpp - apple's vram expansion card for the power macintosh 7100 and 8100
// references: Power Macintosh Computers Developer Note ch. 3, 4; the card's declaration ROM
//             (HPV Display Card v1.0a2, 1993); DAFB II specification 343S0128-A ch. 6

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/scheduler.hpp"
#include "happymac/core/signal.hpp"
#include "happymac/devices/expansion/nubus_card.hpp"
#include "happymac/devices/video/icd2053b.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

// a dafb on a 64-bit bus: each block's registers at twice their dafb offset, six bits
// at a time through an overflow latch; then radacal and a serial dot clock
class HpvCard : public NuBusCard {
public:
    static constexpr uint16_t kBoardId = 0x60;
    static constexpr uint32_t kVramWindow = 0x400000, kRegisterBase = 0xC00000, kRegisterBytes = 0x400;

    // --- dafb's registers (DAFB II ch. 6.6; the rom) ---
    enum Register : unsigned {
        kBaseHigh = 0x000, kBaseLow = 0x008, kRowWords = 0x010, kClockConfig = 0x018, kConfig = 0x020,
        kPageMode = 0x030, kSense = 0x038, kReset = 0x040, kOverflowWrite = 0x0F0, kOverflowRead = 0x0F8,
        kSwatchMode = 0x100, kInterruptMask = 0x108, kInterruptStatus = 0x110, kClearCursor = 0x118,
        kClearAnimation = 0x120, kClearVbl = 0x128, kCursorLine = 0x130, kAnimationLine = 0x138,
        kHal = 0x180, kHfp = 0x188, kHpix = 0x190, kVhalfLines = 0x198, kVal = 0x1B8, kVfp = 0x1C0,
        kColourPorts = 0x200, kDotClock = 0x300,
    };
    static constexpr uint32_t kDeepChips = 1u << 0;  // chips 256K deep, not 128K
    static constexpr uint32_t kInterlace = 1u << 2, kConvolution = 1u << 3, kVideoEnable = 1u << 4;
    static constexpr uint32_t kResetVram = 1u << 0, kResetRefresh = 1u << 1, kResetSwatch = 1u << 2;
    static constexpr uint32_t kSwatchDisabled = 1u << 0;
    static constexpr uint32_t kVblBit = 1u << 0, kAnimationBit = 1u << 1, kCursorBit = 1u << 2;
    // --- radacal: address, cursor colours, control, palette; mode at control $20 ---
    enum Port : unsigned { kAddress = 0, kCursorColour = 1, kControl = 2, kPalette = 3 };
    static constexpr uint8_t kMode = 0x20;

    using NotBuilt = std::function<void(const std::string&)>;

    // the 7100's card has 1 MB in 128K-deep chips, the 8100's 2 MB in 256K-deep ones;
    // the simms double either (DN ch. 3, 4)
    HpvCard(std::string name, unsigned slot, std::vector<uint8_t> declarationRom, bool deepChips, bool simms)
        : NuBusCard(name, slot, std::move(declarationRom)), deep_(deepChips), vramWindow_(*this) {
        vram_.assign((deepChips ? 2u << 20 : 1u << 20) * (simms ? 2u : 1u), 0);
        clearRegisters();
    }

    size_t vramBytes() const { return vram_.size(); }
    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }
    void onNotBuilt(NotBuilt f) { notBuilt_ = std::move(f); }
    void attachClock(Machine& machine) {
        scheduler_ = &machine.scheduler();
        rate_ = machine.clock().masterRate();
    }
    // PdsIrq*, low while asserted
    void attachInterrupt(Signal& line) {
        interrupt_ = &line;
        driver_ = line.addDriver();
        updateInterrupt();
    }
    Device& vram() { return vramWindow_; }

    void clearRegisters() {
        register_.fill(0);
        register_[kSense >> 3] = 7;
        register_[kReset >> 3] = kResetVram | kResetRefresh | kResetSwatch;
        overflowWrite_ = overflowRead_ = status_ = 0;
        address_ = component_ = 0;
        control_.fill(0);
        clock_.reset();
        startFrames();
        updateInterrupt();
    }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const uint32_t a = uint32_t(offset) & 0xFFFFFF;
        const bool write = c.kind == AccessKind::Write;
        if (a >= kRegisterBase && a - kRegisterBase < kRegisterBytes) {
            registerAccess(c, a - kRegisterBase, write);
            return;
        }
        if (withinRomBand(a)) {
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                BusCycle b;
                b.kind = AccessKind::Read;
                b.size = 1;
                NuBusCard::access(b, a + i);
                v = v << 8 | (b.data & 0xFF);
            }
            if (write) c.completeWrite();
            else c.completeRead(v);
            return;
        }
        // nothing on the card answers
        c.termination = Termination::Berr;
    }

    // processor bus clocks to the first beat and between beats, from the config
    // register's wait states (DAFB II ch. 6.6.1: 8 cas, 9 ras, 11 write)
    unsigned firstClocks(uint32_t offset, bool write) const {
        if ((offset & 0xFFFFFF) >= kVramWindow) return 4;
        const uint32_t v = reg(kConfig);
        return write ? 3 + (v >> 9 & 1) + (v >> 11 & 1) : 6 + (v >> 8 & 1) + (v >> 9 & 1);
    }
    unsigned beatClocks(uint32_t, bool write) const {
        const uint32_t v = reg(kConfig);
        return write ? 2 + (v >> 11 & 1) : 3 + (v >> 8 & 1);
    }

    // --- the picture ---
    unsigned bitsPerPixel() const { return 8u << (control_[kMode] >> 2 & 3); }
    // pixels a VidClk, by the mode's top bits
    unsigned pixelsPerClock() const {
        switch (control_[kMode] >> 6) {
            case 0: return 2;
            case 1: return 4;
            case 3: return 1;
            default: return 0;
        }
    }
    unsigned width() const { return reg(kHfp) > reg(kHal) ? (reg(kHfp) - reg(kHal)) * pixelsPerClock() : 0; }
    unsigned height() const { return reg(kVfp) > reg(kVal) ? (reg(kVfp) - reg(kVal)) / 2 : 0; }
    double pixelClock() const { return clock_.frequencyHz(); }
    double frameRate() const { return framePeriod_ ? double(rate_) / double(framePeriod_) : 0; }
    unsigned long long frames() const { return frames_; }

    // 32-bit words; false with no picture to show
    bool screen(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h) const {
        w = width();
        h = height();
        if (!framePeriod_ || !w || !h || w > 2048 || h > 2048) return false;
        rgb.assign(size_t(w) * h, 0);
        if ((reg(kReset) & (kResetVram | kResetRefresh)) || !(reg(kConfig) & kVideoEnable)) return true;
        const unsigned bytes = bitsPerPixel() / 8;
        const uint32_t start = reg(kBaseHigh) << 11 | (reg(kBaseLow) & 0x1F) << 6;
        for (unsigned y = 0; y < h; ++y) {
            uint32_t at = start + y * (reg(kRowWords) << 3);
            for (unsigned x = 0; x < w; ++x, at += bytes) {
                uint8_t r, g, b;
                if (bytes == 1) {
                    r = g = b = shown(at);
                } else if (bytes == 2) {
                    const unsigned v = unsigned(shown(at)) << 8 | shown(at + 1);
                    r = v >> 10 & 0x1F;
                    g = v >> 5 & 0x1F;
                    b = v & 0x1F;
                } else {
                    r = shown(at + 1);
                    g = shown(at + 2);
                    b = shown(at + 3);
                }
                rgb[size_t(y) * w + x] = monitor_->shown((palette_[r] & 0xFF0000) | (palette_[g] & 0xFF00) |
                                                         (palette_[b] & 0xFF));
            }
        }
        return true;
    }

    std::string describe() const {
        char line[400];
        std::snprintf(line, sizeof line,
                      "%s: %zu KB, %s; %u x %u, %u bits, clock %.3f MHz (word $%06X), %.2f Hz, %llu frames; base "
                      "$%03X/$%02X row $%03X config $%03X clkcfg $%03X reset %u mode $%03X mask %u status %u line %u; "
                      "radacal $%02X $%02X",
                      name().c_str(), vram_.size() >> 10, monitor_->name, width(), height(), bitsPerPixel(),
                      pixelClock() / 1e6, unsigned(clock_.program()), frameRate(), frames_, unsigned(reg(kBaseHigh)),
                      unsigned(reg(kBaseLow)), unsigned(reg(kRowWords)), unsigned(reg(kConfig)),
                      unsigned(reg(kClockConfig)), unsigned(reg(kReset)), unsigned(reg(kSwatchMode)),
                      unsigned(reg(kInterruptMask)), unsigned(status_), unsigned(reg(kCursorLine)), control_[kMode],
                      control_[kMode + 1]);
        return line;
    }

private:
    uint32_t reg(unsigned r) const { return register_[r >> 3]; }

    // --- registers: the low lane of the long at each eighth byte ---
    void registerAccess(BusCycle& c, uint32_t a, bool write) {
        if (a >= kColourPorts && a < kDotClock) {
            // a byte port every 16, on the bus's last lane
            const bool hit = (a & 7) + c.size > 7;
            const Port port = Port(a >> 4 & 3);
            if (write) {
                if (hit) writePort(port, uint8_t(c.data >> (8 * ((a & 7) + c.size - 8))));
                c.completeWrite();
            } else {
                c.completeRead(hit ? BusData(readPort(port)) << (8 * ((a & 7) + c.size - 8)) : 0);
            }
            return;
        }
        const unsigned lane = a & 7;
        const bool low = lane <= 3 && lane + c.size > 3;
        if (write) {
            if (low) writeRegister(a & ~7u, uint32_t(c.data >> (8 * (lane + c.size - 4))));
            c.completeWrite();
            return;
        }
        const uint32_t v = lane <= 3 ? readRegister(a & ~7u) : 0;
        BusData out = 0;
        for (unsigned i = 0; i < c.size; ++i) {
            const unsigned at = lane + i;
            out = out << 8 | (at <= 3 ? v >> (8 * (3 - at)) & 0xFF : 0);
        }
        c.completeRead(out);
    }

    uint32_t readRegister(unsigned r) {
        if (r == kOverflowRead || r == (kOverflowRead | 0x100)) return overflowRead_;
        uint32_t v = 0;
        if (r == kInterruptStatus) v = status_;
        else if (r == kSense) v = ~uint32_t(monitor_->levels(uint8_t(reg(kSense) & 7))) & 7;
        else if (r == kClearCursor || r == kClearAnimation || r == kClearVbl) clearInterrupt(r);
        else if (r < kColourPorts) v = reg(r);
        overflowRead_ = v >> 6;
        return v & 0x3F;
    }

    void writeRegister(unsigned r, uint32_t data) {
        if (r >= kDotClock) {
            if (r == kDotClock && clock_.shift(data & 1)) startFrames();
            return;
        }
        // one latch for both blocks: the rom sets the base through the second's
        if (r == kOverflowWrite || r == (kOverflowWrite | 0x100)) {
            overflowWrite_ = data & 0x3F;
            return;
        }
        uint32_t v = overflowWrite_ << 6 | (data & 0x3F);
        switch (r) {
            case kInterruptStatus: return;
            case kClearCursor: case kClearAnimation: case kClearVbl: clearInterrupt(r); return;
            case kSense: case kReset: case kInterruptMask: v &= 7; break;
            default: break;
        }
        const uint32_t before = reg(r);
        register_[r >> 3] = v;
        if (r == kInterruptMask) updateInterrupt();
        else if (r == kCursorLine || r == kAnimationLine) startLine(r);
        else if (before != v && (r == kReset || r == kSwatchMode || r == kHpix || r == kVhalfLines || r == kVfp))
            startFrames();
    }
    void unbuilt(const std::string& what) {
        if (notBuilt_) notBuilt_(what);
    }

    // --- radacal ---
    uint8_t readPort(Port port) {
        switch (port) {
            case kAddress: return address_;
            case kControl: return control_[address_];
            case kCursorColour: return 0;
            default: {
                const uint8_t v = uint8_t(palette_[address_] >> (16 - 8 * component_));
                nextComponent();
                return v;
            }
        }
    }
    void writePort(Port port, uint8_t v) {
        switch (port) {
            case kAddress:
                address_ = v;
                component_ = 0;
                return;
            case kControl: {
                const bool moves = address_ == kMode && (control_[kMode] ^ v) >> 6;
                control_[address_] = v;
                if (moves) startFrames();
                return;
            }
            case kCursorColour: unbuilt("RaDACal's cursor on the HPV card"); return;
            case kPalette: {
                const unsigned shift = 16 - 8 * component_;
                palette_[address_] = (palette_[address_] & ~(0xFFu << shift)) | uint32_t(v) << shift;
                nextComponent();
                return;
            }
        }
    }
    void nextComponent() {
        if (++component_ < 3) return;
        component_ = 0;
        ++address_;
    }

    // --- swatch: a frame is vHLINE half lines of hPIX + 2 clocks ---
    void startFrames() {
        ++generation_;
        framePeriod_ = 0;
        const double clock = pixelsPerClock() ? pixelClock() / pixelsPerClock() : 0;
        if (!scheduler_ || clock <= 0 || (reg(kReset) & kResetSwatch) || (reg(kSwatchMode) & kSwatchDisabled) ||
            !reg(kHpix) || !reg(kVhalfLines))
            return;
        if (reg(kConfig) & (kInterlace | kConvolution)) return unbuilt("the HPV card's interlaced modes");
        halfLine_ = double(reg(kHpix) + 2) / 2 / clock * double(rate_);
        framePeriod_ = std::max<Tick>(1, Tick(halfLine_ * reg(kVhalfLines)));
        frameStart_ = scheduler_->now();
        scheduleBlanking(frameStart_ + Tick(halfLine_ * std::min(reg(kVfp), reg(kVhalfLines))));
        startLine(kCursorLine);
        startLine(kAnimationLine);
    }
    void scheduleBlanking(Tick at) {
        const uint64_t mine = generation_;
        scheduler_->schedule(at, [this, mine, at] {
            if (mine != generation_) return;
            ++frames_;
            raise(kVblBit);
            scheduleBlanking(at + framePeriod_);
        }, "HPV vertical blanking");
    }
    // whole lines: from the vertical zero, or for animation from the first of blanking
    void startLine(unsigned r) {
        const unsigned which = r == kAnimationLine;
        ++lineGeneration_[which];
        if (!framePeriod_ || 2 * reg(r) >= reg(kVhalfLines)) return;
        const uint32_t half = (2 * reg(r) + (which ? reg(kVfp) : 0)) % reg(kVhalfLines);
        Tick at = frameStart_ + Tick(halfLine_ * half);
        const Tick now = scheduler_->now();
        if (at < now) at += (now - at + framePeriod_ - 1) / framePeriod_ * framePeriod_;
        scheduleLine(which, at);
    }
    void scheduleLine(unsigned which, Tick at) {
        const uint64_t mine = lineGeneration_[which];
        scheduler_->schedule(at, [this, mine, which, at] {
            if (mine != lineGeneration_[which] || !framePeriod_) return;
            raise(which ? kAnimationBit : kCursorBit);
            scheduleLine(which, at + framePeriod_);
        }, "HPV line");
    }
    void raise(uint32_t bit) {
        status_ |= bit;
        updateInterrupt();
    }
    void clearInterrupt(unsigned r) {
        status_ &= ~(r == kClearVbl ? kVblBit : r == kClearAnimation ? kAnimationBit : kCursorBit);
        updateInterrupt();
    }
    void updateInterrupt() {
        if (interrupt_) interrupt_->drive(driver_, !(status_ & reg(kInterruptMask)));
    }

    // --- vram: 64 bits wide, banks of 128K- or 256K-deep chips ---
    // the byte a chip gives; the eighth column line comes from A11 or not (Platinum ERS table 4-7)
    size_t vramOffset(uint32_t a) const {
        const bool wide = reg(kConfig) & kDeepChips;
        const uint32_t column = a >> 3 & (wide ? 0x1FF : 0xFF), row = a >> (wide ? 12 : 11) & 0x1FF;
        const uint32_t bank = a >> (wide ? 21 : 20);
        const size_t bankBytes = deep_ ? 2u << 20 : 1u << 20;
        const uint32_t inside = deep_ ? row << 12 | column << 3 : row << 11 | (column & 0xFF) << 3;
        return size_t(bank) * bankBytes + inside + (a & 7);
    }
    const uint8_t* vramByte(uint32_t a) const {
        const size_t o = vramOffset(a & (kVramWindow - 1));
        return o < vram_.size() ? &vram_[o] : nullptr;
    }
    uint8_t shown(uint32_t a) const {
        const uint8_t* p = vramByte(a);
        return p ? *p : 0xFF;
    }

    struct VramWindow : Device {
        HpvCard& card;
        std::string name_ = "HPV VRAM";
        explicit VramWindow(HpvCard& h) : card(h) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }
        bool holdsMemory(Address a, unsigned size) const override {
            return !(card.reg(kReset) & kResetVram) && card.vramByte(uint32_t(a)) &&
                   card.vramByte(uint32_t(a + size - 1));
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool write = c.kind == AccessKind::Write;
            // in reset the controller never acknowledges (DAFB II, the reset register)
            if (card.reg(kReset) & kResetVram)
                card.unbuilt("a VRAM access while the HPV card's controller is in reset, which hangs the bus,");
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                uint8_t* b = const_cast<uint8_t*>(card.vramByte(uint32_t(a) + i));
                const unsigned shift = 8 * (c.size - 1 - i);
                if (write) {
                    if (b) *b = uint8_t(c.data >> shift);
                } else {
                    v |= BusData(b ? *b : 0xFF) << shift;
                }
            }
            if (write) c.completeWrite();
            else c.completeRead(v);
        }
    };

    bool deep_;
    std::vector<uint8_t> vram_;
    VramWindow vramWindow_;
    NotBuilt notBuilt_;
    const Monitor* monitor_ = &kMonitor13InchRgb;
    std::array<uint32_t, kColourPorts / 8> register_{};
    uint32_t overflowWrite_ = 0, overflowRead_ = 0;
    uint32_t status_ = 0;
    Signal* interrupt_ = nullptr;
    int driver_ = 0;
    Icd2053b clock_;
    std::array<uint32_t, 256> palette_{};
    std::array<uint8_t, 256> control_{};
    uint8_t address_ = 0, component_ = 0;
    Scheduler* scheduler_ = nullptr;
    Tick rate_ = 0;
    double halfLine_ = 0;
    Tick framePeriod_ = 0, frameStart_ = 0;
    uint64_t generation_ = 0, lineGeneration_[2] = {};
    unsigned long long frames_ = 0;
};

}  // namespace happymac
