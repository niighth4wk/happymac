// external_video_controller.hpp - the powerbook 160/180 external video, slot $E
// references: PowerBook 160/180 Developer Note; LC III Developer Note; PowerBook 160 ROM primary init and ViSC driver

#pragma once

#include <array>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// external video as a slot $E card; registers from the rom
// $FEEF E004 sense: a 1 drives a line low; levels in bits 6-4
// $FEEF E008 depth, 0-4 for 1-16 bits
// $FEEF E040-E060 timing; width +$4C x 16, height at +$60
// $FEE0 E000/E001 clut index and data
// $FEE0 0012/0013 slot and interrupt enables (via rules)
class ExternalVideoController {
public:
    // DN: 512 KB at $FE10 0000
    static constexpr size_t kVideoRamBytes = 512u * 1024u;
    static constexpr Address kVideoRamBase = 0xFE100000;
    // registers answer at $FEE0 0000 and at the slot base
    static constexpr Address kSlotBase = 0xFE000000;
    static constexpr Address kRegisterBase = 0xFEE00000;
    static constexpr size_t kRegisterBytes = 0x10000;
    static constexpr Address kControlOffset = 0xFE000;
    static constexpr size_t kControlBytes = 0x2000;
    static constexpr Address kSense = 0x004;

    using RegisterHook = std::function<void(bool control, Address offset, AccessKind, uint32_t value)>;

    // offsets in the two windows
    static constexpr Address kEnable = 0x021;  // register window, bit 0
    static constexpr Address kDacIndex = 0xE000;  // register window
    static constexpr Address kDacData = 0xE001;
    static constexpr Address kDepth = 0x008;  // control window
    static constexpr Address kMain = 0x010;  // control window
    // kMain bits that turn the output on
    static constexpr uint8_t kOutputOn = 0x3C;
    static constexpr Address kHFrontPorch = 0x040, kHSync = 0x044, kHBackPorch = 0x048;
    static constexpr Address kHActive = 0x04C;  // units of 16 pixels
    static constexpr Address kVFrontPorch = 0x054, kVSync = 0x058, kVBackPorch = 0x05C;
    static constexpr Address kVActive = 0x060;  // little-endian words
    static constexpr unsigned kHorizontalUnit = 16;
    static constexpr unsigned kColours = 256;
    static constexpr unsigned kMaxWidth = 1152, kMaxHeight = 900;

    explicit ExternalVideoController(Machine& machine)
        : machine_(machine), registers_(*this, false), control_(*this, true),
          frame_(size_t(kMaxWidth) * kMaxHeight, 0) {}

    // the picture, rendered on request
    const uint32_t* frame() const { render(); return frame_.data(); }
    unsigned frameWidth() const { render(); return frameWidth_; }
    unsigned frameHeight() const { render(); return frameHeight_; }
    unsigned long long frameCount() const { return frames_; }
    // supply and the glu's power-down bit
    void setPowered(bool on) { powered_ = on; }

    // slot $E /IRQ, low while asking and enabled
    void attachInterrupt(Signal& line) {
        irq_ = &line;
        irqDriver_ = line.addDriver();
        updateInterrupt();
    }
    // asking, enabled or not
    bool interruptPending() const { return request_; }
    void start() {
        if (started_) return;
        started_ = true;
        scan();
    }
    // reset clears the registers; vram and clut keep
    void reset() {
        file_.fill(0);
        control_file_.fill(0);
        dacIndex_ = 0;
        dacPhase_ = 0;
        request_ = false;
        slotEnable_ = 0;
        interruptEnable_ = 0;
        updateInterrupt();
    }

    // second vram bank, the duo dock's
    void fitSecondBank(bool fitted) { secondBankFitted_ = fitted; }
    bool secondBankFitted() const { return secondBankFitted_; }
    // one bank or two
    size_t videoRamWindow() const { return secondBankFitted_ ? 2 * kVideoRamBytes : kVideoRamBytes; }
    // the duo dock answers for both banks, fitted or not: its roms' sizing has no bus error handler
    void answerForBothBanks() { bothBanksAnswer_ = true; }
    size_t decodedVideoRam() const { return bothBanksAnswer_ ? 2 * kVideoRamBytes : videoRamWindow(); }

    // other slot lines in $FEE0 0002 (duo dock)
    void setSlotLines(uint8_t lines, uint8_t low) {
        extraLines_ = lines;
        extraLow_ = uint8_t(low & lines);
        updateInterrupt();
    }

    // the board's own bits (duo dock switch)
    std::function<uint8_t(Address, uint8_t)> readFilter;
    std::function<void(Address, uint8_t)> writeObserver;

    // the frame buffer through +$10 bit 1
    Device& videoRam() { return vramPort_; }
    const uint8_t* videoRamData() const { return vram_.data(); }
    Device& registers() { return registers_; }
    Device& control() { return control_; }
    void onRegisterAccess(RegisterHook h) { hook_ = std::move(h); }

    // the monitor's sense lines
    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }
    bool monitorConnected() const { return monitor_ != &kMonitorNone; }
    // DN: "slot $E"
    static constexpr unsigned kSlot = 0xE;

    // identity long at $FEEF EFFC, the 190's card
    static constexpr Address kIdentity = 0xFFC;
    static constexpr uint32_t kCardIdentity190 = 0x70747865;  // 'ptxe'
    void setIdentity(uint32_t id) { identity_ = id; }

    uint8_t registerAt(Address offset) const { return offset < kRegisterBytes ? file_[offset] : 0; }
    uint8_t controlAt(Address offset) const { return offset < kControlBytes ? control_file_[offset] : 0; }

private:
    struct Window : Device {
        Window(ExternalVideoController& c, bool isControl) : owner(c), control(isControl) {}
        ExternalVideoController& owner;
        const bool control;
        std::string name_ = control ? "Video controller (control)" : "Video controller";
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (owner.hook_) owner.hook_(control, a, c.kind, uint32_t(c.data));
            if (c.kind == AccessKind::Read) {
                uint32_t v = owner.read(control, a);
                if (!control && owner.readFilter) v = owner.readFilter(a, uint8_t(v));
                c.completeRead(v);
                return;
            }
            owner.write(control, a, uint8_t(c.data));
            if (!control && owner.writeObserver) owner.writeObserver(a, uint8_t(c.data));
            c.termination = Termination::Dtack;
        }
    };

    // interrupt block in the register window
    static constexpr Address kLine = 0x002;  // bit 6: /IRQ, low while asking
    static constexpr Address kFlags = 0x003;  // bit 1: the slot flag
    static constexpr Address kSlotEnable = 0x012;  // bit 6: slot $E; via rules
    static constexpr Address kInterruptEnable = 0x013;  // bit 1: the slot flag; via rules
    static constexpr Address kAcknowledge = 0x014;  // control window: a write answers the request
    static constexpr uint8_t kSlotBit = 0x40, kFlagBit = 0x02;

    // slot lines asking, as $02's bits
    uint8_t linesAsking() const { return uint8_t((request_ ? kSlotBit : 0u) | extraLow_); }
    bool slotFlag() const { return (linesAsking() & slotEnable_ & 0x7Fu) != 0; }
    bool interruptAsserted() const { return slotFlag() && (interruptEnable_ & kFlagBit) != 0; }
    void updateInterrupt() {
        if (irq_) irq_->drive(irqDriver_, !interruptAsserted());
    }
    static void viaRule(uint8_t& bits, uint8_t v) {
        if (v & 0x80u) bits = uint8_t(bits | (v & 0x7Fu));
        else bits = uint8_t(bits & ~(v & 0x7Fu));
    }

    uint32_t read(bool control, Address a) {
        if (!control) {
            if (a == kDacIndex) return dacIndex_;
            if (a == kDacData) return dacStep(false, 0);
            if (a == kLine) {
                const uint8_t lines = uint8_t(kSlotBit | extraLines_);
                return uint8_t((file_[a] & ~lines) | (lines & ~linesAsking()));
            }
            if (a == kFlags)
                return uint8_t((slotFlag() ? kFlagBit : 0u) | (interruptAsserted() ? 0x80u : 0u));
            if (a == kSlotEnable) return uint8_t(0x80u | slotEnable_);
            if (a == kInterruptEnable) return uint8_t(0x80u | interruptEnable_);
            return a < kRegisterBytes ? file_[a] : 0u;
        }
        if (a == kSense) {
            // bit n drives line n low; levels in bits 6-4
            const uint8_t released = uint8_t(~control_file_[kSense] & 7u);
            return uint32_t(monitor_->levels(released)) << 4;
        }
        if (identity_ != 0 && a >= kIdentity && a < kIdentity + 4)
            return uint8_t(identity_ >> (8 * (3 - (a - kIdentity))));
        return a < kControlBytes ? control_file_[a] : 0u;
    }
    void write(bool control, Address a, uint8_t v) {
        if (!control) {
            if (a == kDacIndex) {
                dacIndex_ = v;
                dacPhase_ = 0;
            } else if (a == kDacData) {
                dacStep(true, v);
            } else if (a == kSlotEnable) {
                viaRule(slotEnable_, v);
                updateInterrupt();
            } else if (a == kInterruptEnable) {
                viaRule(interruptEnable_, v);
                updateInterrupt();
            } else if (a < kRegisterBytes) {
                file_[a] = v;
            }
        } else if (a < kControlBytes) {
            control_file_[a] = v;
            if (a == kAcknowledge) {
                request_ = false;
                updateInterrupt();
            }
        }
    }

    // dac data port: red, green, blue, then step
    uint8_t dacStep(bool write, uint8_t v) {
        uint8_t& cell = clut_[size_t(dacIndex_) * 3 + dacPhase_];
        if (write) cell = v;
        const uint8_t out = cell;
        if (++dacPhase_ == 3) {
            dacPhase_ = 0;
            ++dacIndex_;
        }
        return out;
    }

    unsigned le16(Address a) const { return unsigned(control_file_[a]) | unsigned(control_file_[a + 1]) << 8; }
    unsigned width() const { return unsigned(control_file_[kHActive]) * kHorizontalUnit; }
    unsigned height() const { return le16(kVActive); }
    // bits per pixel, or 0
    unsigned bitsPerPixel() const {
        const unsigned code = control_file_[kDepth];
        return code <= 3 ? 1u << code : (code == 4 ? 16u : 0u);
    }
    bool enabled() const {
        return (file_[kEnable] & 1u) != 0 && (control_file_[kMain] & kOutputOn) == kOutputOn;
    }

    // frame period from DN table 1-6's clocks
    double framePeriodSeconds() const {
        struct Timing { unsigned h, v; double clock; };
        static constexpr Timing kTable[] = {
            {640, 407, 15.6672e6}, {864, 525, 30.2400e6}, {800, 525, 25.1750e6},
            {832, 918, 57.2832e6}, {1152, 667, 57.2832e6}, {1024, 625, 36.0000e6},
        };
        const unsigned h = width() + kHorizontalUnit * (control_file_[kHFrontPorch] +
                                                         control_file_[kHSync] + control_file_[kHBackPorch]);
        const unsigned v = le16(kVFrontPorch) + le16(kVSync) + le16(kVBackPorch) + height();
        for (const Timing& t : kTable)
            if (t.h == h && t.v == v) return double(h) * v / t.clock;
        return 1.0 / 60.0;
    }

    void scan() {
        ++frames_;
        request_ = true;
        updateInterrupt();
        machine_.scheduler().scheduleAfter(
            Tick(double(machine_.clock().masterRate()) * framePeriodSeconds()), [this] { scan(); },
            "External video frame");
    }

    // render the last frame from the registers and vram
    void render() const {
        if (renderedFrames_ == frames_ && rendered_) return;
        rendered_ = true;
        renderedFrames_ = frames_;
        const unsigned w = width(), h = height(), bits = bitsPerPixel();
        const bool shown = powered_ && enabled() && bits != 0 && w != 0 && h != 0 &&
                           w <= kMaxWidth && h <= kMaxHeight;
        if (!shown) {
            frameWidth_ = frameHeight_ = 0;
        } else {
            frameWidth_ = w;
            frameHeight_ = h;
            const uint8_t* ram = vram_.data();
            const size_t stride = size_t(w) * bits / 8;
            auto dac = [&](unsigned i, unsigned c) { return uint32_t(clut_[size_t(i) * 3 + c]); };
            for (unsigned y = 0; y < h; ++y) {
                const size_t row = size_t(y) * stride;
                for (unsigned x = 0; x < w; ++x) {
                    uint32_t rgb = 0;
                    if (row + stride <= videoRamWindow()) {
                        if (bits == 16) {
                            const size_t at = row + size_t(x) * 2;
                            const unsigned word = unsigned(ram[at]) << 8 | ram[at + 1];
                            rgb = dac((word >> 10) & 31u, 0) << 16 | dac((word >> 5) & 31u, 1) << 8 |
                                  dac(word & 31u, 2);
                        } else {
                            const size_t bit = size_t(x) * bits;
                            const unsigned shift = 8 - bits - unsigned(bit % 8);
                            const unsigned pixel = (ram[row + bit / 8] >> shift) & ((1u << bits) - 1u);
                            // pad the pixel with ones to an index
                            const unsigned index = (pixel << (8 - bits)) | ((1u << (8 - bits)) - 1u);
                            rgb = dac(index, 0) << 16 | dac(index, 1) << 8 | dac(index, 2);
                        }
                    }
                    frame_[size_t(y) * w + x] = 0xFF000000u | monitor_->shown(rgb);
                }
            }
        }
    }

    Machine& machine_;
    Ram vram_{"Video RAM (slot E)", 2 * kVideoRamBytes};

    // +$10 bit 1 selects a second bank, the "Gary" test
    struct VramPort : Device {
        explicit VramPort(ExternalVideoController& c) : owner(c) {}
        ExternalVideoController& owner;
        std::string name_ = "Video RAM (slot E)";
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const size_t window = owner.selectedBytes();
            if (window == 0 || a + c.size > window) {
                if (a + c.size > owner.decodedVideoRam()) return;
                if (c.kind == AccessKind::Write) c.completeWrite();
                else c.completeRead(0);
                return;
            }
            owner.vram_.access(c, a);
        }
    };
    // how much of the frame buffer answers
    size_t selectedBytes() const {
        if ((control_file_[kMain] & kSecondBank) == 0) return kVideoRamBytes;
        return secondBankFitted_ ? 2 * kVideoRamBytes : 0;
    }
    static constexpr uint8_t kSecondBank = 0x02;
    VramPort vramPort_{*this};
    Window registers_;
    Window control_;
    std::array<uint8_t, kRegisterBytes> file_{};
    std::array<uint8_t, kControlBytes> control_file_{};
    const Monitor* monitor_ = &kMonitorNone;
    RegisterHook hook_;
    std::array<uint8_t, kColours * 3> clut_{};
    uint8_t dacIndex_ = 0;
    unsigned dacPhase_ = 0;
    mutable std::vector<uint32_t> frame_;
    mutable unsigned frameWidth_ = 0, frameHeight_ = 0;
    bool request_ = false;
    uint8_t slotEnable_ = 0, interruptEnable_ = 0;
    uint8_t extraLines_ = 0, extraLow_ = 0;
    bool secondBankFitted_ = false;
    bool bothBanksAnswer_ = false;
    uint32_t identity_ = 0;
    Signal* irq_ = nullptr;
    int irqDriver_ = 0;
    mutable bool rendered_ = false;
    mutable unsigned long long renderedFrames_ = 0;
    unsigned long long frames_ = 0;
    bool powered_ = false;
    bool started_ = false;
};

}  // namespace happymac
