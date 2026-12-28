// vasp.hpp - the vasp, the iivx's pseudo-via2
// references: Macintosh IIvx/IIvi/Performa 600 Developer Note; Macintosh IIvx ROM

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// the vasp's pseudo-via2, the v8's where the rom agrees
class Vasp : public Device {
public:
    bool isIo() const override { return true; }  // Device::isIo
    explicit Vasp(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    using AccessHook =
        std::function<void(Address offset, AccessKind kind, uint8_t value)>;
    void onAccess(AccessHook hook) { hook_ = std::move(hook); }

    Signal& interruptRequest() { return irq_; }

    enum Register : Address {
        kRegDataB = 0x00,
        kRegRamConfig = 0x01,
        kRegSlotLevels = 0x02,
        kRegFlags = 0x03,
        kRegMonitor = 0x10,
        kRegSlotEnable = 0x12,
        kRegEnable = 0x13,
    };

    // sense lines: $10 bits 5-3
    static constexpr uint8_t kSenseMask = 0x38;
    static constexpr unsigned kSenseShift = 3;
    void setMonitor(const Monitor& monitor) { monitor_ = &monitor; }
    const Monitor& monitor() const { return *monitor_; }
    uint8_t senseCode() const { return monitor_->standard & 7u; }

    static constexpr uint8_t kSenseVga = 3;  // the code the rom gives its vga sResource

    // video timing (DN figures 1-2 to 1-4)
    struct Timing {
        double dotClock;
        unsigned lineDots, frameLines, visibleLines, visibleDots;
    };
    const Timing& timing() const {
        static constexpr Timing k512{15'667'200.0, 640, 407, 384, 512};
        static constexpr Timing k640{31'334'400.0, 896, 525, 480, 640};
        static constexpr Timing kVga{25'175'000.0, 800, 525, 480, 640};
        if (senseCode() == kSenseVga) return kVga;
        if (monitor_->width == 640 && monitor_->height == 480) return k640;
        return k512;
    }

    void startVideo(Scheduler& scheduler, Tick masterRate,
                    std::function<void()> frameStart) {
        scheduler_ = &scheduler;
        masterRate_ = masterRate;
        frameStart_ = std::move(frameStart);
        beginActive();
    }
    unsigned long long frames() const { return frames_; }

    // a slot's /NMRQ: $C-$E at bits 3-5
    void attachSlotLine(unsigned bit, Signal& line) {
        slotLines_[bit] = &line;
        line.observe([this](bool) { update(); });
    }
    void attachSoundLine(Signal& line) {
        soundLine_ = &line;
        line.observe([this](bool) { update(); });
    }
    static constexpr Address kRegisterDecode = 0x13;
    static constexpr uint8_t kEnableBits = 0x1F;

    void access(BusCycle& c, Address address) override {
        const Address reg = address & kRegisterDecode;
        const uint8_t v = static_cast<uint8_t>(c.data);
        const bool write = c.kind == AccessKind::Write;
        if (hook_) hook_(reg, c.kind, write ? v : peek(reg));
        if (!write) { c.completeRead(peek(reg)); return; }
        switch (reg) {
        case kRegEnable:
            if (v & 0x80u) enable_ = static_cast<uint8_t>(enable_ | (v & kEnableBits));
            else enable_ = static_cast<uint8_t>(enable_ & ~(v & kEnableBits));
            break;
        case kRegFlags:
            flags_ = static_cast<uint8_t>(flags_ & ~(v & kEnableBits));
            break;
        case kRegSlotEnable:
            if (v & 0x80u) slotEnable_ = static_cast<uint8_t>(slotEnable_ | (v & 0x7Fu));
            else slotEnable_ = static_cast<uint8_t>(slotEnable_ & ~(v & 0x7Fu));
            break;
        default:
            regs_[reg] = v;
            break;
        }
        update();
        c.completeWrite();
    }

    void raise(uint8_t flag) {
        flags_ = static_cast<uint8_t>(flags_ | flag);
        update();
    }

    uint8_t registerValue(Address reg) const { return regs_[reg & kRegisterDecode]; }

    void reset(bool asserted) override {
        if (!asserted) return;
        enable_ = 0;
        slotEnable_ = 0;
        update();
    }

private:
    uint8_t peek(Address reg) const {
        switch (reg) {
        case kRegEnable: return static_cast<uint8_t>(0x80u | enable_);
        case kRegFlags: {
            const uint8_t f = currentFlags();
            return static_cast<uint8_t>(((f & enable_) ? 0x80u : 0u) | f);
        }
        case kRegSlotLevels: return slotLevels();
        case kRegSlotEnable: return static_cast<uint8_t>(0x80u | slotEnable_);
        case kRegMonitor:
            return static_cast<uint8_t>((regs_[reg] & ~kSenseMask) |
                                        (senseCode() << kSenseShift));
        default: return regs_[reg];
        }
    }
    // $02: line levels; bit 6 video, bits 3-5 slots
    uint8_t slotLevels() const {
        uint8_t v = 0xFF;
        for (unsigned bit = 0; bit < 8; ++bit)
            if (slotLines_[bit] != nullptr && !slotLines_[bit]->level())
                v &= uint8_t(~(1u << bit));
        if (blanking_) v &= uint8_t(~(1u << kVideoBit));
        return v;
    }
    uint8_t currentFlags() const {
        uint8_t f = flags_ & static_cast<uint8_t>(~kSlotFlag);
        if ((~slotLevels() & slotEnable_ & 0x7Fu) != 0) f |= kSlotFlag;
        if (soundLine_ != nullptr && !soundLine_->level()) f |= kSoundFlag;
        return f;
    }
    void update() {
        irq_.drive(irqDriver_, (currentFlags() & enable_ & kEnableBits) != 0);
    }
    void beginActive() {
        blanking_ = false;
        update();
        ++frames_;
        if (frameStart_) frameStart_();
        scheduler_->scheduleAfter(ticksForLines(timing().visibleLines),
                                  [this] { beginBlanking(); }, "VASP active video");
    }
    void beginBlanking() {
        blanking_ = true;
        update();
        scheduler_->scheduleAfter(
            ticksForLines(timing().frameLines - timing().visibleLines),
            [this] { beginActive(); }, "VASP vertical blanking");
    }
    Tick ticksForLines(unsigned lines) const {
        return Tick(double(masterRate_) * double(lines) * double(timing().lineDots) /
                    timing().dotClock);
    }
    static constexpr unsigned kVideoBit = 6;
    static constexpr uint8_t kSlotFlag = 1u << 1;
    static constexpr uint8_t kSoundFlag = 1u << 4;

    std::string name_;
    std::array<uint8_t, kRegisterDecode + 1> regs_{};
    uint8_t enable_ = 0;
    uint8_t flags_ = 0;
    uint8_t slotEnable_ = 0;
    bool blanking_ = false;
    const Monitor* monitor_ = &kMonitorNone;
    Signal* slotLines_[8] = {};
    Signal* soundLine_ = nullptr;
    Scheduler* scheduler_ = nullptr;
    Tick masterRate_ = 0;
    std::function<void()> frameStart_;
    unsigned long long frames_ = 0;
    AccessHook hook_;
    Signal irq_{"VASP IRQ", Combine::Exclusive};
    int irqDriver_ = irq_.addDriver();
};

}  // namespace happymac
