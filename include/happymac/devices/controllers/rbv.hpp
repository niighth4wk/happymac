// rbv.hpp - the rbv, the iici's ram-based video controller
// references: GMFH 2nd ed. ch. 3, tables 4-9, 4-15, 4-20; IIci Developer Note ch. 5; Macintosh IIci ROM (368CADFE)

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/scheduler.hpp"

#include "happymac/core/device.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// the rbv: interrupts, a pseudo-via2, built-in video
// offsets derived from the rom; decode A4, A1-A0
// $00 data b (writable $8F); $10 monitor id bits 5-3
// $02 interrupt levels; $03 flags; $12 slot enables; $13 ier
// the video line is a level, low in blanking
// unknown offsets store through their writable bits
class Rbv : public Device {
public:
    bool isIo() const override { return true; }  // Device::isIo
    // gmfh table 4-15, data b
    enum DataB : unsigned {
        kCEnable = 0,    ///< "/CEnable 1 = disable cache card (Macintosh IIci)"
        kBusLock = 1,    ///< "v2BusLk 0 = NuBus transactions are locked out"
        kPowerOff = 2,   ///< "v2PowerOff 0 = shut off power"
        kCFlush = 3,     ///< "0 = flush the cache card (Macintosh IIci)"
        kTm1a = 4,       ///< "v2TM1A Transfer mode bit 1 acknowledge from NuBus"
        kTm0a = 5,       ///< "v2TM0A Transfer mode bit 0 acknowledge from NuBus"
        kSndExt = 6,     ///< "v2SNDEXT 0 = plug is inserted in external sound jack"
        kParTest = 7,    ///< "/Par.Test 0 = parity test mode (Macintosh IIci only)"
    };

    enum Register : Address {
        kRegDataB = 0x00,
        kRegExp = 0x01,
        kRegSlotFlags = 0x02,
        kRegFlags = 0x03,
        kRegMonitor = 0x10,
        kRegChipTest = 0x11,
        kRegSlotEnable = 0x12,
        kRegEnable = 0x13,
    };
    // the decoded lines
    static constexpr Address kRegisterSelect = 0x13;

    // writable bits, from the rom's test
    static constexpr uint8_t kDataBWritable = 0x8F;
    static constexpr uint8_t kMonitorWritable = 0xC3;
    static constexpr uint8_t kSlotEnableBits = 0x7F;
    static constexpr uint8_t kEnableBits = 0x1F;

    explicit Rbv(std::string name) : name_(std::move(name)) {}

    const std::string& name() const override { return name_; }

    // instrument: accesses to underived registers
    using AccessHook =
        std::function<void(Address offset, AccessKind kind, uint8_t value)>;
    void onUnknownAccess(AccessHook hook) { hook_ = std::move(hook); }

    void attachSoundJack(Signal& line) { soundJack_ = &line; }
    // /POWEROFF, data b bit 2; an output from reset
    void attachPowerOff(Signal& line) {
        powerOff_ = &line;
        powerOffDriver_ = line.addDriver();
        drivePowerOff();
    }
    // monitor sense lines (IIci DN table 5-1)
    void setMonitorId(uint8_t id) { monitorId_ = id & 7u; }
    uint8_t monitorRegister() const { return monitor_; }

    // scsi and sound at via2's flag positions, latched
    void attachScsiInterrupt(Signal& line) {           // IRQ, active high
        line.observe([this](bool level) { if (level) latch(kFlagScsiIrq); });
    }
    void attachSoundInterrupt(Signal& line) {           // /ASCIRQ, active low
        line.observe([this](bool level) { if (!level) latch(kFlagAsc); });
    }

    // a slot's /NMRQ, bits 0-5, active low
    void attachSlotLine(unsigned bit, Signal& line) {
        slotLines_[bit] = &line;
        line.observe([this](bool) { update(); });
    }

    // video timing for the monitor sensed
    struct Timing {
        double dotClock;        ///< Hz
        unsigned lineDots, frameLines, visibleLines;
    };
    static const Timing* timingFor(uint8_t id, bool twelveInchRgb = false) {
        // portrait: 57.2832 MHz, 832 x 918
        static constexpr Timing kPortrait{57'283'200.0, 832, 918, 870};
        // 12/13-inch: 30.24 MHz, 864 x 525
        static constexpr Timing kModular{30'240'000.0, 864, 525, 480};
        // 12-inch rgb: 15.6672 MHz, 40.85 us lines, 16.63 ms frames (IIsi DN table 4-2)
        static constexpr Timing kTwelveInchRgb{15'667'200.0, 640, 407, 384};
        switch (id) {
        case 1: return &kPortrait;
        case 2: return twelveInchRgb ? &kTwelveInchRgb : nullptr;
        case 5: case 6: return &kModular;
        default: return nullptr;     // "Video halted"
        }
    }
    const Timing* timing() const { return timingFor(monitorId_, twelveInchRgb_); }
    // the iisi's rbv drives the 12-inch rgb; the iici's reserves its code
    void setTwelveInchRgb(bool drives) { twelveInchRgb_ = drives; }

    // start the video timing; frameStart ends blanking
    void startVideo(Scheduler& scheduler, Tick masterRate,
                    std::function<void()> frameStart) {
        scheduler_ = &scheduler;
        masterRate_ = masterRate;
        frameStart_ = std::move(frameStart);
        if (timing()) beginActive();
    }
    Signal& blanking() { return blanking_; }
    unsigned long long frames() const { return frames_; }

    // irq, active high; level 2 on the board
    Signal& interruptRequest() { return irq_; }

    void access(BusCycle& c, Address address) override {
        const Address reg = address & kRegisterSelect;
        const bool write = c.kind == AccessKind::Write;
        const uint8_t v = static_cast<uint8_t>(c.data);
        switch (reg) {
        case kRegDataB:
            if (write) { dataB_ = v; drivePowerOff(); c.completeWrite(); }
            else c.completeRead((dataB_ & kDataBWritable) | inputsB());
            return;
        case kRegMonitor:
            if (write) { monitor_ = v & kMonitorWritable; c.completeWrite(); }
            else c.completeRead(monitor_ | uint8_t(monitorId_ << 3));
            return;
        case kRegEnable:
            if (write) {
                enableWrite(enable_, v, kEnableBits);
                c.completeWrite();
            } else {
                c.completeRead(0x80u | enable_);
            }
            update();
            return;
        case kRegSlotEnable:
            if (write) {
                enableWrite(slotEnable_, v, kSlotEnableBits);
                c.completeWrite();
            } else {
                c.completeRead(0x80u | slotEnable_);
            }
            update();
            return;
        case kRegSlotFlags:
            if (write) { if (hook_) hook_(reg, c.kind, v); c.completeWrite(); }
            else c.completeRead(slotLevels());
            return;
        case kRegFlags:
            if (write) {
                // ifr: a 1 clears that flag
                flags_ = static_cast<uint8_t>(flags_ & ~(v & kEnableBits));
                update();
                c.completeWrite();
            } else {
                const uint8_t f = currentFlags();
                c.completeRead(((f & enable_) ? 0x80u : 0u) | f);
            }
            return;
        case kRegChipTest:
            if (write) { chipTest_ = v; c.completeWrite(); }
            else c.completeRead(chipTest_);
            if (hook_) hook_(reg, c.kind, v);
            return;
        default:
            if (hook_) hook_(reg, c.kind, v);
            if (write) c.completeWrite();
            else c.termination = Termination::Dtack;   // undriven: not derived
            return;
        }
    }

    void reset(bool asserted) override {
        if (!asserted) return;
        dataB_ = 0xFF;
        drivePowerOff();
        enable_ = 0;
        slotEnable_ = 0;
        update();
    }

private:
    // ier write: bit 7 sets or clears (W65C22)
    static void enableWrite(uint8_t& reg, uint8_t v, uint8_t valid) {
        if (v & 0x80u) reg = static_cast<uint8_t>(reg | (v & valid));
        else reg = static_cast<uint8_t>(reg & ~(v & valid));
    }

    uint8_t inputsB() const {
        uint8_t v = 0;
        // transfer mode: no nubus error
        if (soundJack_ == nullptr || soundJack_->level()) v |= 1u << kSndExt;
        return v;
    }

    // interrupt line levels, 0 asserted; bit 7 reads 1
    uint8_t slotLevels() const {
        uint8_t v = 0x80;
        for (unsigned i = 0; i < 6; ++i)
            if (slotLines_[i] == nullptr || slotLines_[i]->level()) v |= 1u << i;
        if (!blanking_.level()) v |= 1u << kVideoBit;
        return v;
    }
    // flag 1: the or of enabled slots
    uint8_t currentFlags() const {
        uint8_t f = flags_ & static_cast<uint8_t>(~kSlotFlag);
        if ((~slotLevels() & slotEnable_ & kSlotEnableBits) != 0) f |= kSlotFlag;
        return f;
    }
    void update() {
        irq_.drive(irqDriver_, (currentFlags() & enable_ & kEnableBits) != 0);
    }

    void beginActive() {
        const Timing* t = timing();
        if (!t) return;
        blanking_.drive(blankingDriver_, false);
        update();
        ++frames_;
        if (frameStart_) frameStart_();
        scheduler_->scheduleAfter(ticksForLines(t->visibleLines),
                                  [this] { beginBlanking(); }, "RBV active video");
    }
    void beginBlanking() {
        const Timing* t = timing();
        if (!t) return;
        blanking_.drive(blankingDriver_, true);
        update();
        scheduler_->scheduleAfter(ticksForLines(t->frameLines - t->visibleLines),
                                  [this] { beginActive(); }, "RBV vertical blanking");
    }
    Tick ticksForLines(unsigned lines) const {
        const Timing* t = timing();
        return Tick(double(masterRate_) * double(lines) * double(t->lineDots) /
                    t->dotClock);
    }

    void latch(uint8_t flag) {
        flags_ = static_cast<uint8_t>(flags_ | flag);
        update();
    }
    static constexpr uint8_t kFlagScsiIrq = 1u << 3;
    static constexpr uint8_t kFlagAsc = 1u << 4;
    static constexpr unsigned kVideoBit = 6;
    static constexpr uint8_t kSlotFlag = 1u << 1;

    std::string name_;
    uint8_t dataB_ = 0xFF;
    Signal* powerOff_ = nullptr;
    int powerOffDriver_ = -1;
    // a level: active low
    void drivePowerOff() {
        if (powerOff_) powerOff_->drive(powerOffDriver_, (dataB_ >> kPowerOff) & 1u);
    }
    uint8_t monitor_ = 0;
    uint8_t monitorId_ = 7;          // "No external monitor (video halted)"
    bool twelveInchRgb_ = false;
    uint8_t chipTest_ = 0;
    uint8_t enable_ = 0;
    uint8_t slotEnable_ = 0;
    uint8_t flags_ = 0;
    Signal* soundJack_ = nullptr;
    Signal* slotLines_[6] = {};
    Signal blanking_{"RBV vertical blanking", Combine::Exclusive};
    int blankingDriver_ = blanking_.addDriver();
    Scheduler* scheduler_ = nullptr;
    Tick masterRate_ = 0;
    std::function<void()> frameStart_;
    unsigned long long frames_ = 0;
    Signal irq_{"RBV IRQ", Combine::Exclusive};
    int irqDriver_ = irq_.addDriver();
    AccessHook hook_;
};

}  // namespace happymac
