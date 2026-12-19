// v8.hpp - the v8, the lc's pseudo-via2 and memory controller
// references: Macintosh LC Developer Note; Color Classic Developer Note; Macintosh LC and LC II ROMs; GMFH ch. 4

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// the v8's pseudo-via2; offsets derived from the rom
// $13 enable and $03 flags as the rbv's; $01 ram config
// the rest stored; every access reported
class V8 : public Device {
public:
    // ram config at power-up; /RESET leaves it
    explicit V8(std::string name) : name_(std::move(name)) {
        regs_[kRamConfig] = kRamConfigAtReset;
    }
    const std::string& name() const override { return name_; }

    using AccessHook =
        std::function<void(Address offset, AccessKind kind, uint8_t value)>;
    void onAccess(AccessHook hook) { hook_ = std::move(hook); }

    Signal& interruptRequest() { return irq_; }

    enum Register : Address {
        kRegSlotLevels = 0x02,
        kRegFlags = 0x03,
        kRegSlotEnable = 0x12,
        kRegMonitor = 0x10,
        kRegEnable = 0x13,
    };
    // sense lines: $10 bits 5-3
    static constexpr uint8_t kSenseMask = 0x38;
    static constexpr unsigned kSenseShift = 3;
    static constexpr uint8_t kSense12InchRgb = 2;
    static constexpr uint8_t kSenseNone = 7;
    void setMonitorSense(uint8_t sense) { sense_ = sense & 7u; }

    // video timing (DN figures 1-2, 1-3)
    struct Timing {
        double dotClock;
        unsigned lineDots, frameLines, visibleLines, visibleDots;
    };
    const Timing& timing() const {
        static constexpr Timing k512{15'667'200.0, 640, 407, 384, 512};
        static constexpr Timing k640{31'334'400.0, 896, 525, 480, 640};
        if (timingOverride_ != nullptr) return *timingOverride_;
        return sense_ == 6 ? k640 : k512;
    }
    // a programmed timing (sonora); next frame
    void setTiming(const Timing* timing) { timingOverride_ = timing; }
    bool monitorConnected() const { return sense_ != kSenseNone; }

    // start the video timing
    void startVideo(Scheduler& scheduler, Tick masterRate,
                    std::function<void()> frameStart) {
        scheduler_ = &scheduler;
        masterRate_ = masterRate;
        frameStart_ = std::move(frameStart);
        beginActive();
    }
    unsigned long long frames() const { return frames_; }

    // /SLOTIRQ at bit 5
    void attachSlotLine(Signal& line) {
        slotLine_ = &line;
        line.observe([this](bool) { update(); });
    }
    // the sound request at flag bit 4, a level
    void attachSoundLine(Signal& line) {
        soundLine_ = &line;
        line.observe([this](bool) { update(); });
    }
    static constexpr Address kRegisterDecode = 0x13;   // A4 and A1-A0, as the RBV
    static constexpr uint8_t kEnableBits = 0x1F;

    // spice: pushbuttons at $06 bits 0-3, enable bit 5
    // a 1 clears a bit; a held button sets it again
    // A2 and A3 decoded; $09 bit 2 is the screen
    void enableSpiceRegisters() {
        registerDecode_ = kSpiceRegisterDecode;
        pushbuttonsFitted_ = true;
        enableBits_ = static_cast<uint8_t>(kEnableBits | kPushbuttonFlag);
    }
    // A4-A0 decoded, no pushbuttons (sonora)
    void decodeA4ToA0() { registerDecode_ = kSpiceRegisterDecode; }
    static constexpr Address kSpiceRegisterDecode = 0x1F;   // A4-A0
    // sonora: video interrupt latched, cleared by writing $02
    void latchVideoInterrupt() { videoLatched_ = true; }
    static constexpr Address kRegPushbuttons = 0x06;
    static constexpr uint8_t kPushbuttonFlag = 1u << 5;
    static constexpr unsigned kPushbuttons = 4;
    // a front-panel button; pulled up, grounded when down
    void setPushbutton(unsigned button, bool down) {
        if (button >= kPushbuttons) return;
        const uint8_t bit = static_cast<uint8_t>(1u << button);
        if (down) { latched_ = static_cast<uint8_t>(latched_ | bit); held_ = static_cast<uint8_t>(held_ | bit); }
        else held_ = static_cast<uint8_t>(held_ & ~bit);
        update();
    }

    void access(BusCycle& c, Address address) override {
        const Address reg = address & registerDecode_;
        const uint8_t v = static_cast<uint8_t>(c.data);
        const bool write = c.kind == AccessKind::Write;
        if (hook_) hook_(reg, c.kind, write ? v : peek(reg));
        if (!write) { c.completeRead(peek(reg)); return; }
        switch (reg) {
        case kRegEnable:
            // ier write: bit 7 sets or clears
            if (v & 0x80u) enable_ = static_cast<uint8_t>(enable_ | (v & enableBits_));
            else enable_ = static_cast<uint8_t>(enable_ & ~(v & enableBits_));
            break;
        case kRegFlags:
            flags_ = static_cast<uint8_t>(flags_ & ~(v & kEnableBits));
            break;
        case kRegPushbuttons:
            if (!pushbuttonsFitted_) { regs_[reg] = v; break; }
            latched_ = static_cast<uint8_t>(latched_ & ~v);
            break;
        case kRegSlotLevels:
            if (videoLatched_ && (v & (1u << kVideoBit))) videoRequest_ = false;
            regs_[reg] = v;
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

    // latch a flag (bits 0-4)
    void raise(uint8_t flag) {
        flags_ = static_cast<uint8_t>(flags_ | flag);
        update();
    }

    uint8_t registerValue(Address reg) const { return regs_[reg & kRegisterSelect]; }

    // ram config $01 bits 7-5: simm 0-8 MB, soldered 1 or 2
    static constexpr uint8_t kRamConfig = 0x01;
    static constexpr uint8_t kSimmSizeMask = 0xC0;
    static constexpr unsigned kSimmSizeShift = 6;
    static constexpr uint8_t kSolderedTwoMegabytes = 0x20;
    // power-up: 8 MB simms, 2 MB soldered, $E0
    static constexpr uint8_t kRamConfigAtReset = 0xE0;
    size_t simmWindowBytes() const {
        static constexpr size_t kMegabytes[4] = {0, 2, 4, 8};
        return kMegabytes[(regs_[kRamConfig] & kSimmSizeMask) >> kSimmSizeShift] *
               1024u * 1024u;
    }
    size_t solderedWindowBytes() const {
        return (regs_[kRamConfig] & kSolderedTwoMegabytes) ? 2u * 1024u * 1024u
                                                           : smallSolderedBank_;
    }
    // bit 5 clear: 1 MB, or 4 MB on the lc ii
    void setSmallSolderedBank(size_t bytes) { smallSolderedBank_ = bytes; }
    unsigned configuredMegabytes() const {
        return unsigned((simmWindowBytes() + solderedWindowBytes()) / (1024u * 1024u));
    }

    // data b bit 3 is vFC3: the 24/32-bit map
    static constexpr uint8_t kRegDataB = 0x00;
    static constexpr uint8_t kVfc3 = 1u << 3;
    bool wideAddressing() const { return (regs_[kRegDataB] & kVfc3) != 0; }

    void reset(bool asserted) override {
        if (!asserted) return;
        // 24-bit map at reset
        regs_[kRegDataB] = static_cast<uint8_t>(regs_[kRegDataB] & ~kVfc3);
        // ram config survives /RESET
        enable_ = 0;
        slotEnable_ = 0;
        videoRequest_ = false;
        update();
    }

private:
    size_t smallSolderedBank_ = 1024u * 1024u;
    uint8_t peek(Address reg) const {
        switch (reg) {
        case kRegEnable: return static_cast<uint8_t>(0x80u | enable_);
        case kRegFlags: {
            const uint8_t f = currentFlags();
            return static_cast<uint8_t>(((f & enable_) ? 0x80u : 0u) | f);
        }
        case kRegSlotLevels: return slotLevels();
        case kRegPushbuttons:
            if (!pushbuttonsFitted_) return regs_[reg];
            return pushbuttons();
        case kRegSlotEnable: return static_cast<uint8_t>(0x80u | slotEnable_);
        case kRegMonitor:
            return static_cast<uint8_t>((regs_[reg] & ~kSenseMask) |
                                        (sense_ << kSenseShift));
        default: return regs_[reg];
        }
    }
    // $02: line levels, 0 asserted; bit 6 video, bit 5 slot
    uint8_t slotLevels() const {
        uint8_t v = 0xFF;
        if (slotLine_ != nullptr && !slotLine_->level()) v &= uint8_t(~(1u << kSlotBit));
        if (videoLatched_ ? videoRequest_ : blanking_) v &= uint8_t(~(1u << kVideoBit));
        return v;
    }
    // flag 1: or of the enabled lines
    uint8_t currentFlags() const {
        uint8_t f = flags_ & static_cast<uint8_t>(~kSlotFlag);
        if ((~slotLevels() & slotEnable_ & 0x7Fu) != 0) f |= kSlotFlag;
        if (soundLine_ != nullptr && !soundLine_->level()) f |= kSoundFlag;
        // spice's pushbutton flag follows the register
        if (pushbuttonsFitted_ && pushbuttons() != 0) f |= kPushbuttonFlag;
        return f;
    }
    uint8_t pushbuttons() const { return static_cast<uint8_t>(latched_ | held_); }
    void update() {
        irq_.drive(irqDriver_, (currentFlags() & enable_ & enableBits_) != 0);
    }
    void beginActive() {
        blanking_ = false;
        update();
        ++frames_;
        if (frameStart_) frameStart_();
        scheduler_->scheduleAfter(ticksForLines(timing().visibleLines),
                                  [this] { beginBlanking(); }, "V8 active video");
    }
    void beginBlanking() {
        blanking_ = true;
        if (videoLatched_) videoRequest_ = true;
        update();
        scheduler_->scheduleAfter(
            ticksForLines(timing().frameLines - timing().visibleLines),
            [this] { beginActive(); }, "V8 vertical blanking");
    }
    Tick ticksForLines(unsigned lines) const {
        return Tick(double(masterRate_) * double(lines) * double(timing().lineDots) /
                    timing().dotClock);
    }
    static constexpr unsigned kVideoBit = 6;
    static constexpr unsigned kSlotBit = 5;
    static constexpr uint8_t kSlotFlag = 1u << 1;
    static constexpr uint8_t kSoundFlag = 1u << 4;

    static constexpr Address kRegisterSelect = 0x1FFF;
    std::string name_;
    std::array<uint8_t, kRegisterSelect + 1> regs_{};
    uint8_t enable_ = 0;
    uint8_t flags_ = 0;
    Address registerDecode_ = kRegisterDecode;
    bool pushbuttonsFitted_ = false;
    const Timing* timingOverride_ = nullptr;
    uint8_t enableBits_ = kEnableBits;
    uint8_t latched_ = 0;
    uint8_t held_ = 0;
    uint8_t sense_ = kSenseNone;
    uint8_t slotEnable_ = 0;
    bool blanking_ = false;
    bool videoLatched_ = false;
    bool videoRequest_ = false;
    Signal* slotLine_ = nullptr;
    Signal* soundLine_ = nullptr;
    Scheduler* scheduler_ = nullptr;
    Tick masterRate_ = 0;
    std::function<void()> frameStart_;
    unsigned long long frames_ = 0;
    AccessHook hook_;
    Signal irq_{"V8 IRQ", Combine::Exclusive};
    int irqDriver_ = irq_.addDriver();
};

// the v8's ram decode: simms from 0, soldered after
// smaller setting than fitted: nothing reads back
class V8Memory : public Device {
public:
    V8Memory(const V8& v8, Device& soldered, size_t solderedBytes, Device* simms,
             size_t simmBytes)
        : v8_(v8), soldered_(soldered), solderedBytes_(solderedBytes),
          simms_(simms), simmBytes_(simmBytes) {}
    const std::string& name() const override { return name_; }
    bool isMemory() const override { return true; }  // Device::isMemory

    void access(BusCycle& c, Address address) override {
        const Address simmWindow = Address(v8_.simmWindowBytes());
        const Address solderedWindow = Address(v8_.solderedWindowBytes());
        // soldered bank repeats from the simm window up
        if (address >= simmWindow) {
            if (solderedWindow < solderedBytes_) {
                c.termination = Termination::Dtack;   // nothing reads back
                return;
            }
            soldered_.access(c, (address - simmWindow) % Address(solderedBytes_));
            return;
        }
        if (address < simmWindow && simms_ != nullptr && simmBytes_ != 0) {
            simms_->access(c, address % Address(simmBytes_));
            return;
        }
        // nothing fitted: nothing driven
        c.termination = Termination::Dtack;
    }

private:
    std::string name_ = "RAM (V8)";
    const V8& v8_;
    Device& soldered_;
    size_t solderedBytes_;
    Device* simms_;
    size_t simmBytes_;
};

}  // namespace happymac
