// awacs.hpp - awacs, the power macintosh 6100's sound codec: its port and its speaker output
// references: Micronas Intermetall ASCO 2300 data sheet (6251-333-3DS); Power Macintosh 8100 schematic 051-0333 sheet 19;
//             AWACS chip specification 343S0150; PDM ERS 2.0 (the AMIC specification);
//             the 6100 rom's codec routine at $4030_551C; System 7.5.3's Sound control panel

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// the processor's side of the codec: an expanded-mode command is written to the
// port and sent with the aux control field; the aux status field reads back
class Awacs : public Device {
public:
    static constexpr uint32_t kBase = 0x50F14000;
    // --- the port, offsets from kBase ---
    static constexpr uint32_t kControl = 0x0;    // expand, command, address 9-4
    static constexpr uint32_t kWordHigh = 0x1;   // address 3-0, data 11-8
    static constexpr uint32_t kWordLow = 0x2;    // data 7-0
    static constexpr uint32_t kStatusHigh = 0x4; // 3 bytes: the aux status cells, first cell on top
    static constexpr uint32_t kStatusLow = 0x6;  // aux status cells 17-24
    // expand sends an expanded-mode frame; command makes it a write (amic spec p. 41)
    static constexpr uint8_t kSend = 0x80, kCommand = 0x40, kAddressHighBits = 0x3F;
    // the address's low four bits pick the codec register, the rest its value
    static constexpr unsigned kRegisterShift = 12;
    // the control registers there are (awacs spec figure 9)
    static constexpr uint16_t kExistingRegisters = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4);
    static constexpr unsigned kRegisters = 16;
    static constexpr uint16_t kValueMask = 0x0FFF;
    // the input pins P_IN_0-3 are bi1-bi4, aux status cells 21-24 (asco 2300 data sheet)
    static constexpr unsigned kInputPins = 4;

    // --- the codec registers, as Apple's sound driver sets them ---
    // register 0: the input mux and gain; 1: loopthrough and the mutes;
    // 2 and 4: the headphone (output a) and speaker (output c) attenuation
    static constexpr unsigned kInputRegister = 0, kControlRegister = 1, kHeadphoneRegister = 2,
                              kSpeakerRegister = 4;
    static constexpr uint16_t kGainBits = 0xF;  // right in bits 0-3, left in 4-7
    static constexpr unsigned kGainLeftShift = 4;
    static constexpr uint16_t kMuxCd = 1u << 9, kMuxMicrophone = 1u << 10, kMuxAvConnector = 1u << 11;
    // input b's line/mic gain select, below the mux bits (awacs spec figure 9)
    static constexpr uint16_t kMicrophoneGain = 1u << 8;
    static constexpr double kMicrophoneGainDecibels = 25.0;
    static constexpr uint16_t kLoopThrough = 1u << 6, kSpeakerMute = 1u << 7, kHeadphoneMute = 1u << 9;
    static constexpr uint16_t kVolumeBits = 0xF;  // right in bits 0-3, left in 6-9
    static constexpr unsigned kVolumeLeftShift = 6;
    // 1.5 dB a step, 0 to 22.5 dB (ASCO 2300 2.2, 2.3; DN table 3-15)
    static constexpr double kStepDecibels = 1.5;

    // an analogue input pair over [from, to), full scale 1.0
    struct Analog { double left = 0, right = 0; };
    using AnalogInput = std::function<Analog(Tick from, Tick to)>;
    struct Frame { int16_t left = 0, right = 0; };

    using NotBuilt = std::function<void(const std::string& what)>;
    explicit Awacs(NotBuilt notBuilt) : notBuilt_(std::move(notBuilt)) {}

    // a board wires the cd drive's line out to input c
    void attachCdInput(AnalogInput cd) { cdInput_ = std::move(cd); }
    bool hasCdInput() const { return bool(cdInput_); }
    // and the sound input jack to input b; empty while nothing is plugged in
    void attachMicrophoneInput(AnalogInput mic) { microphoneInput_ = std::move(mic); }
    bool hasMicrophoneInput() const { return bool(microphoneInput_); }
    // a tone control between output b and the speaker
    void attachToneControl(std::function<Analog(Analog)> stage) { toneControl_ = std::move(stage); }
    // a register taking a word, for a board that follows the loopthrough
    void onRegisterSent(std::function<void()> f) { registerSent_ = std::move(f); }
    bool loopsThrough() const { return registers_[kControlRegister] & kLoopThrough; }

    // the speaker's frame: dac data plus loopthrough, attenuated
    Frame speakerFrame(uint32_t dac, Tick from, Tick to) const {
        double left = int16_t(uint16_t(dac >> 16)) / 32768.0, right = int16_t(uint16_t(dac)) / 32768.0;
        if (loopsThrough()) {
            // the mux output before gain (awacs spec sheet 16)
            const Analog through = muxOutput(from, to);
            left += through.left;
            right += through.right;
        }
        if (toneControl_) {
            // screamer's output b has no attenuator: the tone control sets the level (Wings ERS)
            const Analog out = toneControl_({left, right});
            return {sample(out.left), sample(out.right)};
        }
        const uint16_t control = registers_[kControlRegister];
        if (control & kSpeakerMute) return {};
        const uint16_t volume = registers_[kSpeakerRegister];
        left *= decibels(-kStepDecibels * ((volume >> kVolumeLeftShift) & kVolumeBits));
        right *= decibels(-kStepDecibels * (volume & kVolumeBits));
        return {sample(left), sample(right)};
    }

    // the adc's frame: the selected input through register 0's gain
    Frame adcFrame(Tick from, Tick to) {
        const uint16_t input = registers_[kInputRegister];
        const Analog a = muxOutput(from, to);
        // 0 to 22.5 dB of gain in 1.5 dB steps (asco 2300 2.2)
        const double left = a.left * decibels(kStepDecibels * ((input >> kGainLeftShift) & kGainBits));
        const double right = a.right * decibels(kStepDecibels * (input & kGainBits));
        // past the range either way: the frame's clipping cells (awacs spec sheet 25)
        clipped_ = (std::abs(left) > 1.0 ? kClippedLeftCell : 0) | (std::abs(right) > 1.0 ? kClippedRightCell : 0);
        convertedAt_ = to;
        return {sample(left), sample(right)};
    }

    const std::string& name() const override { return name_; }

    void clearRegisters() {
        // reset sets the command bit, clears the rest (PDM ERS, AMIC)
        control_ = kCommand;
        word_ = 0;
        for (auto& r : registers_) r = 0;
        sends_ = 0;
        sentAt_ = 0;
        if (loadEvent_) scheduler_->cancel(loadEvent_);
        loadEvent_ = 0;
        refused_ = false;
        clipped_ = 0;
        resetAt_ = scheduler_ ? scheduler_->now() : 0;
    }

    // a word's serial frame; 0 at an unbuilt rate
    void attachFrameClock(Scheduler& scheduler, std::function<Tick()> frameTicks) {
        scheduler_ = &scheduler;
        frameTicks_ = std::move(frameTicks);
    }
    bool sending() const { return scheduler_ && scheduler_->now() < sentAt_; }

    // a board wires the input pins; bit n is P_IN_n's level
    void setInputPins(uint8_t levels) { inputs_ = uint8_t(levels & ((1u << kInputPins) - 1)); }

    uint8_t control() const { return control_; }
    uint16_t word() const { return word_; }
    uint16_t codecRegister(unsigned n) const { return registers_[n]; }
    unsigned long long sends() const { return sends_; }

    // an expanded-mode word from a board whose i/o controller frames it
    void sendWord(unsigned address, unsigned value) {
        take(address, value, true);
        sentAt_ = scheduler_ ? scheduler_->now() : 0;
    }
    // the 24 auxiliary cells: extend (always 0), valid, clipping, error, the revision,
    // the maker (crystal's), the pins (awacs spec sheet 25; PDM ERS, AMIC p. 42)
    static constexpr uint32_t kValidCell = 1u << 22, kClippedLeftCell = 1u << 21, kClippedRightCell = 1u << 20;
    static constexpr uint32_t kInvalidMessageCells = 1u << 16;
    static constexpr uint32_t kRevisionCells = 0b0010u << 12, kMakerCells = 0b0001u << 8;
    // the screamer that followed it (Apple's AppleScreamerAudio, awacs_hw.h: kAWACsScreamerRevision)
    static constexpr uint32_t kScreamerCells = 0b0011u << 12;
    void setScreamer(bool on) { revision_ = on ? kScreamerCells : kRevisionCells; }
    // calibration takes no more than this many frames (awacs spec sheet 17)
    static constexpr unsigned kCalibrationFrames = 1024;
    uint32_t statusWord() const {
        uint32_t cells = revision_ | kMakerCells | statusLow();
        const Tick frame = scheduler_ && frameTicks_ ? frameTicks_() : 0;
        if (frame == 0) return cells;
        const Tick now = scheduler_->now();
        if (now >= resetAt_ + frame * kCalibrationFrames) cells |= kValidCell;
        if (clipped_ && now < convertedAt_ + 2 * frame) cells |= clipped_;
        // a refused message is answered in the frame after it
        if (refused_ && now >= sentAt_ && now < sentAt_ + frame) cells |= kInvalidMessageCells;
        return cells;
    }

    // cells 17-20 are reserved '0000'; bi1 is sent first, so it is bit 3
    uint8_t statusLow() const {
        uint8_t v = 0;
        for (unsigned n = 0; n < kInputPins; ++n)
            if (inputs_ & (1u << n)) v |= uint8_t(1u << (kInputPins - 1 - n));
        return v;
    }

    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const bool write = c.kind == AccessKind::Write;
        const uint32_t offset = uint32_t(a);
        if (c.size == 1 && write && (offset == kControl || offset == kWordHigh || offset == kWordLow)) {
            const uint8_t v = uint8_t(c.data);
            if (offset == kWordHigh) word_ = uint16_t((word_ & 0x00FF) | (v << 8));
            else if (offset == kWordLow) word_ = uint16_t((word_ & 0xFF00) | v);
            else {
                if (v & kSend) {
                    // out in the aux field of the next whole frame, then done
                    const Tick frame = frameTicks_ ? frameTicks_() : 0;
                    if (!scheduler_ || frame == 0) {
                        if (notBuilt_) notBuilt_("AWACS sending a word at a sample rate not built");
                    } else {
                        const Tick now = scheduler_->now();
                        sentAt_ = (now / frame + 2) * frame;
                        if (!loadEvent_)
                            loadEvent_ = scheduler_->scheduleAfter((now / frame + 1) * frame - now, [this] {
                                loadEvent_ = 0;
                                loadFrame();
                            }, "AWACS control word");
                    }
                }
                control_ = v;
            }
            c.completeWrite();
            return;
        }
        // the rom polls bit 7 after a send; the other bits read as written
        if (c.size == 1 && !write && offset == kControl) {
            c.completeRead(uint8_t((control_ & ~kSend) | (sending() ? kSend : 0)));
            return;
        }
        // read only: a write does nothing (PDM ERS, AMIC p. 42)
        if (c.size == 1 && offset >= kStatusHigh && offset <= kStatusLow) {
            if (write) c.completeWrite();
            else c.completeRead((statusWord() >> (8u * (kStatusLow - offset))) & 0xFFu);
            return;
        }
        // reads of the data bytes are unsourced
        char what[80];
        std::snprintf(what, sizeof what, "AWACS ($%08X, a %s of %u byte%s)", unsigned(kBase + offset),
                      write ? "write" : "read", c.size, c.size == 1 ? "" : "s");
        if (notBuilt_) notBuilt_(what);
        if (write) c.completeWrite();
        else c.completeRead(0);  // the machine stops after this instruction
    }

private:
    // the three bytes as they stand when the frame starts: mklinux writes the send bit
    // first (PDM ERS, AMIC p. 42, "time-multiplexed onto the serial data-out line")
    void loadFrame() {
        if (!(control_ & kSend)) return;
        const unsigned high = unsigned(control_ & kAddressHighBits) << 4;
        take(high | word_ >> kRegisterShift, word_ & kValueMask, control_ & kCommand);
    }
    // another address, or a data request, is ignored (awacs spec sheet 23)
    void take(unsigned address, unsigned value, bool command) {
        refused_ = !(command && address < kRegisters && (kExistingRegisters & (1u << address)));
        if (!refused_) registers_[address] = uint16_t(value & kValueMask);
        ++sends_;
        if (registerSent_) registerSent_();
    }
    static double decibels(double db) { return std::pow(10.0, db / 20.0); }
    static int16_t sample(double v) { return int16_t(std::clamp(v * 32768.0, -32768.0, 32767.0)); }

    // the mux's output: each selected input pair, after its input stage
    Analog muxOutput(Tick from, Tick to) const {
        const uint16_t input = registers_[kInputRegister];
        Analog a;
        if ((input & kMuxCd) && cdInput_) {
            const Analog cd = cdInput_(from, to);
            a.left += cd.left;
            a.right += cd.right;
        }
        if ((input & kMuxMicrophone) && microphoneInput_) {
            // input b's stage: unity, or +25 dB with the mic gain select (awacs spec sheet 15)
            const double gain = (input & kMicrophoneGain) ? decibels(kMicrophoneGainDecibels) : 1.0;
            const Analog mic = microphoneInput_(from, to);
            a.left += mic.left * gain;
            a.right += mic.right * gain;
        }
        return a;
    }

    NotBuilt notBuilt_;
    AnalogInput cdInput_, microphoneInput_;
    std::function<Analog(Analog)> toneControl_;
    std::function<void()> registerSent_;
    std::string name_ = "AWACS";
    uint8_t control_ = 0, inputs_ = 0;
    uint16_t word_ = 0;
    uint16_t registers_[kRegisters] = {};
    uint32_t revision_ = kRevisionCells;
    unsigned long long sends_ = 0;
    Scheduler* scheduler_ = nullptr;
    Scheduler::Handle loadEvent_ = 0;
    std::function<Tick()> frameTicks_;
    Tick sentAt_ = 0, resetAt_ = 0, convertedAt_ = 0;
    uint32_t clipped_ = 0;
    bool refused_ = false;
};

}  // namespace happymac
