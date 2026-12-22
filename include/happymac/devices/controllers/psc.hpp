// psc.hpp - the psc, the quadra 840av's peripheral controller
// references: Quadra 840AV and Centris 660AV Developer Note; Apple PSCEqu.a, HardwarePrivateEqu.a, Mace.a, NewAgeDrvr.a

#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/log.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// psc sound out to singer
// $200 control, $204 singer, $20C phase, $214 out base, $218 size
// rate bits 9-10: 0 is 24 kHz; others unnamed
// double buffer: base taken at offset 0, 2 x size samples
// singer attenuation kept, not applied
class PscSound {
public:
    static constexpr unsigned kComCtl = 0x200, kSingerCtl = 0x204, kSingerStat = 0x208,
                              kPhase = 0x20C, kInBase = 0x210, kOutBase = 0x214, kSize = 0x218,
                              kDspOverrun = 0x21C, kEnd = 0x220;
    static constexpr unsigned kOutEnable = 8;         ///< "pSndOutEn equ 8"
    static constexpr unsigned kRateShift = 9;         ///< "pSndRate equ 9", two bits
    static constexpr unsigned kMute = 22;             ///< "pMute equ 22"
    static constexpr unsigned kOffsetShift = 6;       ///< "pOffsetLSB equ 6"
    static constexpr unsigned kOffsetBits = 12;       ///< to "pOffsetMSB equ 17"
    static constexpr unsigned kPrescaleSteps = 64;    ///< bits 0-5
    static constexpr unsigned kBytesPerSample = 4;    ///< left and right, 16 bits each
    // 24.576 MHz / 1024
    static constexpr double kRate24k = 24'576'000.0 / 1024.0;

    using MemoryRead = std::function<uint32_t(uint32_t address, unsigned bytes)>;
    using Sink = std::function<void(int16_t left, int16_t right)>;

    void attach(Scheduler& scheduler, const MasterClock& clock, MemoryRead read) {
        scheduler_ = &scheduler;
        clock_ = &clock;
        read_ = std::move(read);
    }
    void onSample(Sink sink) { sink_ = std::move(sink); }

    void reset() {
        comCtl_ = 0;
        singerCtl_ = 0;
        outBase_ = inBase_ = 0;
        size_ = 0;
        offset_ = 0;
        playing_ = false;
        dspControl_ = kDspPowerOn;
        frameRequest_ = false;
        framesUnacknowledged_ = 0;
        frameSamples_ = 0;
        restartClock();
        if (dspLines_) dspLines_();
    }

    // --- the dsp's lines ---
    // dspOverRun bits: reset, reset enable, frame overrun
    enum DspControlBit : unsigned { kDspReset = 0, kDspResetEnable = 1, kDspFrameOverrun = 2, kDspSet = 7 };
    // power-on: dsp held in reset (derived)
    static constexpr uint8_t kDspPowerOn = (1u << kDspReset) | (1u << kDspResetEnable);
    // frame interrupt enable
    static constexpr unsigned kFrameInterruptEnable = 6;
    // frame overruns: category 2 and 3 (DN ch. 3)
    static constexpr unsigned kCategoryTwoFrames = 2, kCategoryThreeFrames = 5;

    // called when restn, the frame request or overrun change
    void onDspLines(std::function<void()> f) { dspLines_ = std::move(f); }
    // RESTN low while reset and enable both set
    bool dspResetHigh() const {
        return !((dspControl_ >> kDspReset) & 1u && (dspControl_ >> kDspResetEnable) & 1u);
    }
    // the frame interrupt to the dsp (IR1N)
    bool frameRequest() const { return frameRequest_; }
    bool frameOverrun() const { return (dspControl_ >> kDspFrameOverrun) & 1u; }
    // via2's sound frame flag
    bool hostFrameFlag() const { return frameRequest_ && ((comCtl_ >> kFrameInterruptEnable) & 1u); }
    // IACK1: the dsp took the frame interrupt
    void acknowledgeFrame() {
        if (!frameRequest_) return;
        frameRequest_ = false;
        framesUnacknowledged_ = 0;
        if (dspLines_) dspLines_();
    }

    // the rate, or 0 when unnamed
    double sampleRate() const { return ((comCtl_ >> kRateShift) & 3u) == 0 ? kRate24k : 0.0; }

    bool claims(unsigned at) const { return at >= kComCtl && at < kEnd; }

    void access(BusCycle& c, unsigned at) {
        const unsigned reg = at & ~3u;
        const unsigned lane = at & 3u;
        const unsigned size = c.size > 4 ? 4u : c.size;
        const unsigned shift = 8u * (4u - lane - size);
        const uint32_t mask = size == 4 ? 0xFFFFFFFFu : ((1u << (8u * size)) - 1u);
        // word registers in the long's first two bytes
        uint32_t current = 0;
        switch (reg) {
        case kComCtl: current = uint32_t(comCtl_) << 16; break;
        case kSingerCtl: current = singerCtl_; break;
        case kSingerStat: current = 0; break;      // nothing on the digital input
        case kPhase: current = phase(); break;
        case kInBase: current = inBase_; break;
        case kOutBase: current = outBase_; break;
        case kSize: current = uint32_t(size_) << 16; break;
        case kDspOverrun: current = uint32_t(dspControl_ & 0x7Fu) << 24; break;  // "[byte]"
        default: break;
        }
        if (c.kind != AccessKind::Write) {
            c.completeRead(BusData((current >> shift) & mask));
            return;
        }
        const uint32_t v = (current & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
        switch (reg) {
        case kComCtl: {
            const uint16_t was = comCtl_;
            comCtl_ = uint16_t(v >> 16);
            if (((was ^ comCtl_) >> kRateShift) & 3u) restartClock();
            if ((comCtl_ >> kOutEnable) & 1u) {
                if (!((was >> kOutEnable) & 1u)) startOutput();
            } else {
                playing_ = false;
            }
            if (((comCtl_ & ~was) >> kFrameInterruptEnable) & 1u) frameSamples_ = 0;
            if (((was ^ comCtl_) >> kFrameInterruptEnable) & 1u && dspLines_) dspLines_();
            break;
        }
        case kDspOverrun:
            if (lane == 0) {
                const uint8_t b = uint8_t(v >> 24);
                const uint8_t bits = b & 0x7Fu;
                const uint8_t was = dspControl_;
                dspControl_ = (b >> kDspSet) & 1u ? uint8_t(dspControl_ | bits) : uint8_t(dspControl_ & ~bits);
                if (was != dspControl_ && dspLines_) dspLines_();
            }
            break;
        case kSingerCtl: singerCtl_ = v; break;
        case kInBase: inBase_ = v; break;
        case kOutBase: outBase_ = v; break;
        case kSize: size_ = uint16_t(v >> 16); break;
        default: break;
        }
        // a sample due may now end a frame, or no longer; the frame's end moves
        if (event_) {
            dropFrameMark();
            if (eventQuiet_ != !endsFrame()) {
                scheduler_->cancel(event_);
                scheduleNext();
            } else if (eventQuiet_) {
                markFrameEnd();
            }
        }
        c.completeWrite();
    }

private:
    // the phase: sample offset and prescaler
    uint32_t phase() const {
        unsigned prescale = 0;
        if (scheduler_ && period_ > 0) {
            const Tick since = scheduler_->now() - lastSampleAt_;
            prescale = unsigned(double(since) / period_ * kPrescaleSteps);
            if (prescale >= kPrescaleSteps) prescale = kPrescaleSteps - 1;
        }
        const uint32_t offset = playing_ ? (offset_ & ((1u << kOffsetBits) - 1u)) : 0u;
        return offset << kOffsetShift | prescale;
    }

    void startOutput() {
        playing_ = true;
        offset_ = 0;
        current_ = outBase_;
    }

    void restartClock() {
        if (!scheduler_) return;
        if (event_) scheduler_->cancel(event_);
        event_ = 0;
        dropFrameMark();
        const double rate = sampleRate();
        period_ = 0;
        if (rate <= 0) {
            if (!reportedRate_) {
                reportedRate_ = true;
                Log::info("psc", "sound rate code with no known clock: no samples");
            }
            return;
        }
        period_ = double(clock_->masterRate()) / rate;
        lastSampleAt_ = scheduler_->now();
        nextAt_ = double(lastSampleAt_) + period_;
        scheduleNext();
    }
    // the next sample raises the frame request
    bool endsFrame() const {
        return ((comCtl_ >> kFrameInterruptEnable) & 1u) && size_ != 0 && frameSamples_ + 1u >= size_;
    }
    void scheduleNext() {
        const Tick at = Tick(nextAt_);
        const Tick now = scheduler_->now();
        const Tick delay = at > now ? at - now : 0;
        // only a frame's last sample is seen: the others read ram and feed the
        // speaker, and the frame's end is marked ahead by a seen event, so an
        // idle pass's repeats go over them
        eventQuiet_ = !endsFrame();
        if (eventQuiet_) {
            markFrameEnd();
            event_ = scheduler_->scheduleSilentAfter(delay, [this] { sample(); }, "PSC sound");
        } else {
            event_ = scheduler_->scheduleAfter(delay, [this] { sample(); }, "PSC sound");
        }
    }
    // a seen event at the sample that will end this frame, when frames are counted
    void markFrameEnd() {
        if (frameMark_ || !((comCtl_ >> kFrameInterruptEnable) & 1u) || size_ == 0) return;
        // the same sums sample() makes, so the very tick
        double at = nextAt_;
        for (uint32_t n = frameSamples_ + 1u; n < size_; ++n) at += period_;
        const Tick when = Tick(at);
        const Tick now = scheduler_->now();
        frameMark_ = scheduler_->scheduleAfter(when > now ? when - now : 0,
                                               [this] { frameMark_ = 0; }, "PSC frame");
    }
    void dropFrameMark() {
        if (frameMark_) scheduler_->cancel(frameMark_);
        frameMark_ = 0;
    }
    void sample() {
        event_ = 0;
        // a frame's last sample: the next frame gets its own mark
        if (!eventQuiet_) dropFrameMark();
        lastSampleAt_ = scheduler_->now();
        int16_t left = 0, right = 0;
        if (playing_ && read_) {
            const uint32_t at = current_ + offset_ * kBytesPerSample;
            const uint32_t both = read_(at, 4);
            if (!((singerCtl_ >> kMute) & 1u)) {
                left = int16_t(both >> 16);
                right = int16_t(both & 0xFFFFu);
            }
            const uint32_t samples = 2u * size_;
            if (++offset_ >= samples || samples == 0) {
                offset_ = 0;
                current_ = outBase_;
            }
        }
        if (sink_) sink_(left, right);
        countFrame();
        nextAt_ += period_;
        scheduleNext();
    }

    // a frame is sndSize samples; raises IR1N until IACK1
    void countFrame() {
        if (!((comCtl_ >> kFrameInterruptEnable) & 1u) || size_ == 0) return;
        if (++frameSamples_ < size_) return;
        frameSamples_ = 0;
        if (frameRequest_) {
            ++framesUnacknowledged_;
            if (framesUnacknowledged_ == kCategoryTwoFrames) dspControl_ |= uint8_t(1u << kDspFrameOverrun);
            if (framesUnacknowledged_ == kCategoryThreeFrames) dspControl_ |= uint8_t(1u << kDspReset);
        }
        frameRequest_ = true;
        if (dspLines_) dspLines_();
    }

    Scheduler* scheduler_ = nullptr;
    const MasterClock* clock_ = nullptr;
    MemoryRead read_;
    Sink sink_;
    uint16_t comCtl_ = 0;
    uint32_t singerCtl_ = 0;
    uint32_t inBase_ = 0, outBase_ = 0, current_ = 0;
    uint16_t size_ = 0;
    uint32_t offset_ = 0;
    bool playing_ = false;
    uint8_t dspControl_ = kDspPowerOn;
    bool frameRequest_ = false;
    unsigned framesUnacknowledged_ = 0;
    uint32_t frameSamples_ = 0;
    std::function<void()> dspLines_;
    bool reportedRate_ = false;
    double period_ = 0;
    double nextAt_ = 0;
    Tick lastSampleAt_ = 0;
    Scheduler::Handle event_ = 0;
    bool eventQuiet_ = false;
    Scheduler::Handle frameMark_ = 0;
};

// a psc dma channel: control word and two register sets
// SENSE sets or clears the bits named
// FROZEN at once, FLUSH clears at once: nothing buffered
// terminal count switches to the other set
template <unsigned ControlOffset, unsigned SetsOffset>
class PscDmaChannel {
public:
    static constexpr unsigned kControl = ControlOffset;
    static constexpr unsigned kSets = SetsOffset, kSetStride = 0x10;
    static constexpr unsigned kAddress = 0, kCount = 4, kCommand = 8;
    enum ControlBit : unsigned {
        kCirq = 8, kFlush = 9, kPause = 10, kSwReset = 11, kCie = 12, kBerr = 13, kFrozen = 14,
    };
    enum StatusBit : unsigned { kIf = 8, kDir = 9, kTermCnt = 10, kEnabled = 11, kIe = 12 };
    static constexpr unsigned kSense = 15;
    static constexpr uint16_t kWritableControl = 0x1E00;   ///< DMAFLUSH to CIE (CIRQ is read)
    static constexpr uint16_t kWritableStatus = 0x1F00;    ///< IF to IE

    using Write = std::function<void(uint32_t address, uint8_t value)>;
    using Read = std::function<uint8_t(uint32_t address)>;
    void attach(Write write, Read read) { write_ = std::move(write); read_ = std::move(read); }
    // called after a control or command write
    void onProgrammed(std::function<void()> f) { programmed_ = std::move(f); }

    void reset() {
        control_ = 0;
        sets_ = {};
    }

    // would it take a byte in that direction
    bool ready(bool toMemoryDirection) {
        const Set* s = active();
        return s != nullptr && ((s->command & bit(kDir)) != 0) == toMemoryDirection;
    }
    // bytes left in the active set
    uint32_t remaining() {
        const Set* s = active();
        return s ? s->count : 0;
    }

    bool claims(unsigned at) const {
        return (at & ~3u) == kControl || (at >= kSets && at < kSets + 2 * kSetStride);
    }

    // a byte from the chip into memory
    bool toMemory(uint8_t value) {
        Set* s = active();
        if (s == nullptr || !(s->command & bit(kDir))) return false;
        if (write_) write_(s->address, value);
        advance(*s);
        return true;
    }
    // a byte from memory to the chip
    bool fromMemory(uint8_t& value) {
        Set* s = active();
        if (s == nullptr || (s->command & bit(kDir))) return false;
        value = read_ ? read_(s->address) : 0;
        advance(*s);
        return true;
    }
    // CIRQ: a set with IF and IE
    bool channelInterrupt() const {
        for (const Set& s : sets_)
            if ((s.command & bit(kIf)) && (s.command & bit(kIe))) return true;
        return false;
    }
    // the dma isr bit: CIRQ with CIE
    bool requesting() const { return (control_ & bit(kCie)) && channelInterrupt(); }

    // mace receive: count is buffers of `segmentBytes`
    // each frame raises IF; the last switches sets
    bool frameToMemory(const std::vector<uint8_t>& image, uint32_t segmentBytes) {
        Set* s = active();
        if (s == nullptr || image.size() > segmentBytes) return false;
        if (write_)
            for (size_t i = 0; i < image.size(); ++i) write_(s->address + uint32_t(i), image[i]);
        s->address += segmentBytes;
        s->command = uint16_t(s->command | bit(kIf));
        if (--s->count == 0) {
            s->command = uint16_t((s->command | bit(kTermCnt)) & ~bit(kEnabled));
            switchSets();
        }
        return true;
    }

    void access(BusCycle& c, unsigned at) {
        const unsigned reg = at & ~3u;
        const unsigned lane = at & 3u;
        const unsigned size = c.size > 4 ? 4u : c.size;
        const unsigned shift = 8u * (4u - lane - size);
        const uint32_t mask = size == 4 ? 0xFFFFFFFFu : ((1u << (8u * size)) - 1u);
        uint32_t* longReg = nullptr;
        uint32_t current = 0;
        if (reg == kControl) {
            current = uint32_t(controlRead()) << 16;
        } else {
            Set& s = sets_[(reg - kSets) / kSetStride];
            switch ((reg - kSets) % kSetStride) {
            case kAddress: longReg = &s.address; current = s.address; break;
            case kCount: longReg = &s.count; current = s.count; break;
            case kCommand: current = uint32_t(s.command) << 16; break;
            default: break;
            }
        }
        if (c.kind != AccessKind::Write) {
            c.completeRead(BusData((current >> shift) & mask));
            return;
        }
        const uint32_t v = (current & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
        bool programmed = false;
        if (reg == kControl) {
            controlWrite(uint16_t(v >> 16));
            programmed = true;
        } else if (longReg) {
            *longReg = v;
        } else if ((reg - kSets) % kSetStride == kCommand) {
            uint16_t& command = sets_[(reg - kSets) / kSetStride].command;
            command = senseWrite(command, uint16_t(v >> 16), kWritableStatus);
            programmed = true;
        }
        c.completeWrite();
        if (programmed && programmed_) programmed_();
    }

private:
    struct Set {
        uint32_t address = 0, count = 0;
        uint16_t command = 0;
    };
    static constexpr uint16_t bit(unsigned b) { return uint16_t(1u << b); }
    static uint16_t senseWrite(uint16_t was, uint16_t v, uint16_t writable) {
        const uint16_t named = uint16_t(v & writable);
        return (v & bit(kSense)) ? uint16_t(was | named) : uint16_t(was & ~named);
    }
    uint16_t controlRead() const {
        uint16_t v = uint16_t(control_ & ~bit(kCirq));
        if (channelInterrupt()) v = uint16_t(v | bit(kCirq));
        // paused is frozen at once
        if (v & bit(kPause)) v = uint16_t(v | bit(kFrozen));
        return v;
    }
    void controlWrite(uint16_t v) {
        control_ = uint16_t((control_ & ~kWritableControl) |
                            (senseWrite(control_, v, kWritableControl) & kWritableControl));
        if (control_ & bit(kSwReset)) {
            sets_ = {};
            control_ = uint16_t(control_ & ~(bit(kSwReset) | 1u));
        }
        // flush is over at once
        control_ = uint16_t(control_ & ~bit(kFlush));
    }
    Set* active() {
        if (control_ & bit(kPause)) return nullptr;
        Set& s = sets_[control_ & 1u];
        if (!(s.command & bit(kEnabled)) || s.count == 0) return nullptr;
        return &s;
    }
    void advance(Set& s) {
        ++s.address;
        if (--s.count != 0) return;
        s.command = uint16_t((s.command | bit(kTermCnt) | bit(kIf)) & ~bit(kEnabled));
        switchSets();
    }
    // terminal count switches sets
    void switchSets() { control_ = uint16_t(control_ ^ 1u); }

    uint16_t control_ = 0;
    std::array<Set, 2> sets_{};
    Write write_;
    Read read_;
    std::function<void()> programmed_;
};

// channel 3, the floppy
using PscFdcChannel = PscDmaChannel<0xC30, 0x1060>;
// channel 0, scsi
using PscScsiChannel = PscDmaChannel<0xC00, 0x1000>;
// channel 1, mace receive
using PscMaceReceiveChannel = PscDmaChannel<0xC10, 0x1020>;
// channel 2, mace transmit
using PscMaceTransmitChannel = PscDmaChannel<0xC20, 0x1040>;

// the psc: dma, i/o decode, interrupts, sound buffers
// built: levels 3-6, via2, sound, dma 0-3, dma isr
// others keep what is written, logged once
// dma isr: channel n at bit 31 - n
// LnIR/LnIER at $130-$164; enables written as a via ier
class Psc {
public:
    static constexpr unsigned kBlockBytes = 0x2000;
    static constexpr unsigned kLevelRegisters = 0x130;   ///< L3IR
    static constexpr unsigned kLevelStride = 0x10;
    static constexpr unsigned kIerOffset = 4;            ///< LnIER = LnIR + 4
    static constexpr unsigned kFirstLevel = 3, kLastLevel = 6;
    static constexpr unsigned kSenseBit = 7;             ///< "L3B7 ... 'sense' bit"

    // source bits
    enum Level3 : unsigned { kMace = 0 };
    enum Level4 : unsigned { kSoundStatus = 0, kL4SccA = 1, kL4SccB = 2, kDma = 3 };
    enum Level5 : unsigned { kDspToHost = 0, kFrameOverrun = 1 };
    enum Level6 : unsigned { k60Hz = 0, kL6SccA = 1, kL6SccB = 2 };

    // the via2 in the psc: ifr $1A00, ier $1C00, slots $1E00
    static constexpr unsigned kVia2Ifr = 0x1A00, kVia2Ier = 0x1C00, kVia2Slots = 0x1E00;
    enum Via2Flag : unsigned {
        kScsi0 = 0, kAnySlot = 1, kMuni = 2, kScsi3 = 3, kFdc = 5, kSoundFrame = 6, kAny = 7,
    };

    // what drives a source
    using Source = std::function<bool()>;

    explicit Psc(std::function<void()> changed) : changed_(std::move(changed)) {}

    void attachLevelSource(unsigned level, unsigned bit, Source s) {
        levelSource_[level - kFirstLevel][bit] = std::move(s);
    }
    // latched on the input's edge; cleared by a write
    void makeLatched(unsigned level, unsigned bit) {
        latchable_[level - kFirstLevel] = uint8_t(latchable_[level - kFirstLevel] | (1u << bit));
    }
    // the latched input's edge
    void latchRequest(unsigned level, unsigned bit) {
        if (!((latchable_[level - kFirstLevel] >> bit) & 1u)) return;
        levelLatch_[level - kFirstLevel] = uint8_t(levelLatch_[level - kFirstLevel] | (1u << bit));
        changed_();
    }
    void attachVia2Source(unsigned bit, Source s) { via2Source_[bit] = std::move(s); }
    // slot register bits 3-6, active low
    void attachSlotLine(unsigned bit, Source s) { slotSource_[bit] = std::move(s); }

    void reset() {
        sound_.reset();
        fdc_.reset();
        scsi_.reset();
        maceReceive_.reset();
        maceTransmit_.reset();
        levelEnable_.fill(0);
        levelLatch_.fill(0);
        via2Enable_ = 0;
        latched_.fill(0);
        reported_.fill(false);
    }

    // highest of 2-6 with an enabled request
    unsigned requestedLevel() const {
        for (unsigned level = kLastLevel; level >= kFirstLevel; --level)
            if (levelRequest(level) & levelEnable_[level - kFirstLevel]) return level;
        if (via2Flags() & via2Enable_ & 0x7Fu) return 2;
        return 0;
    }

    uint8_t levelRequest(unsigned level) const {
        uint8_t v = levelLatch_[level - kFirstLevel];
        const auto& s = levelSource_[level - kFirstLevel];
        for (unsigned bit = 0; bit < kSenseBit; ++bit)
            if (s[bit] && s[bit]()) v = uint8_t(v | (1u << bit));
        return v;
    }
    uint8_t via2Flags() const {
        uint8_t v = 0;
        for (unsigned bit = 0; bit < kAny; ++bit)
            if (via2Source_[bit] && via2Source_[bit]()) v = uint8_t(v | (1u << bit));
        if (slotsRequesting()) v = uint8_t(v | (1u << kAnySlot));
        return v;
    }
    bool slotsRequesting() const { return (slotRegister() & 0x78u) != 0x78u; }
    uint8_t slotRegister() const {
        uint8_t v = 0xFF;
        for (unsigned bit = 3; bit <= 6; ++bit)
            if (slotSource_[bit] && slotSource_[bit]()) v = uint8_t(v & ~(1u << bit));
        return v;
    }

    // the psc's own registers, $50F3 1000
    class Registers : public Device {
    public:
        explicit Registers(Psc& p) : psc_(p) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            if (c.kind == AccessKind::InterruptAck) return;
            psc_.accessRegisters(c, unsigned(offset) & (kBlockBytes - 1u));
        }

    private:
        Psc& psc_;
        std::string name_ = "PSC";
    };
    // the via2 in the psc, $50F0 2000
    class Via2 : public Device {
    public:
        explicit Via2(Psc& p) : psc_(p) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            if (c.kind == AccessKind::InterruptAck) return;
            psc_.accessVia2(c, unsigned(offset) & (kBlockBytes - 1u));
        }

    private:
        Psc& psc_;
        std::string name_ = "VIA2 (PSC)";
    };
    Registers& registers() { return registers_; }
    Via2& via2() { return via2_; }
    PscSound& sound() { return sound_; }
    PscFdcChannel& fdcChannel() { return fdc_; }
    PscScsiChannel& scsiChannel() { return scsi_; }
    PscMaceReceiveChannel& maceReceiveChannel() { return maceReceive_; }
    PscMaceTransmitChannel& maceTransmitChannel() { return maceTransmit_; }
    static constexpr unsigned kDmaStatus = 0x804;   ///< PSC_ISR
    // dma isr: channel n at bit 31 - n
    uint32_t dmaStatus() const {
        uint32_t v = 0;
        if (scsi_.requesting()) v |= 1u << 31;
        if (maceReceive_.requesting()) v |= 1u << 30;
        if (maceTransmit_.requesting()) v |= 1u << 29;
        if (fdc_.requesting()) v |= 1u << 28;
        return v;
    }

    uint8_t levelEnable(unsigned level) const { return levelEnable_[level - kFirstLevel]; }
    uint8_t via2Enable() const { return via2Enable_; }

private:
    static uint8_t byteOf(const BusCycle& c) { return uint8_t(c.data >> (8u * (c.size - 1u))); }
    static void readByte(BusCycle& c, uint8_t v) { c.completeRead(BusData(v) << (8u * (c.size - 1u))); }

    // via ier write: bit 7 sets or clears
    static uint8_t enableWrite(uint8_t was, uint8_t v) {
        return (v & 0x80u) ? uint8_t(was | (v & 0x7Fu)) : uint8_t(was & ~(v & 0x7Fu));
    }

    void accessRegisters(BusCycle& c, unsigned at) {
        if (sound_.claims(at)) { sound_.access(c, at); return; }
        if (fdc_.claims(at)) { fdc_.access(c, at); return; }
        if (scsi_.claims(at)) { scsi_.access(c, at); return; }
        if (maceReceive_.claims(at)) { maceReceive_.access(c, at); return; }
        if (maceTransmit_.claims(at)) { maceTransmit_.access(c, at); return; }
        if ((at & ~3u) == kDmaStatus) {
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            const unsigned lane = at & 3u;
            const unsigned size = c.size > 4 ? 4u : c.size;
            const unsigned shift = 8u * (4u - lane - size);
            const uint32_t mask = size == 4 ? 0xFFFFFFFFu : ((1u << (8u * size)) - 1u);
            c.completeRead(BusData((dmaStatus() >> shift) & mask));
            return;
        }
        if (at >= kLevelRegisters && at < kLevelRegisters + kLevelStride * (kLastLevel - kFirstLevel + 1u)) {
            const unsigned level = kFirstLevel + (at - kLevelRegisters) / kLevelStride;
            const unsigned reg = (at - kLevelRegisters) % kLevelStride;
            uint8_t& enable = levelEnable_[level - kFirstLevel];
            if (reg == kIerOffset) {
                if (c.kind == AccessKind::Write) {
                    enable = enableWrite(enable, byteOf(c));
                    c.completeWrite();
                    changed_();
                    return;
                }
                // ier reads with bit 7 set
                readByte(c, uint8_t(enable | 0x80u));
                return;
            }
            if (reg == 0) {
                if (c.kind == AccessKind::Write) {
                    // a write changes only latched requests
                    uint8_t& latch = levelLatch_[level - kFirstLevel];
                    latch = uint8_t(enableWrite(latch, byteOf(c)) & latchable_[level - kFirstLevel]);
                    c.completeWrite();
                    changed_();
                    return;
                }
                uint8_t v = levelRequest(level);
                if (v & enable) v = uint8_t(v | 0x80u);
                readByte(c, v);
                return;
            }
        }
        latchedAccess(c, at, "PSC");
    }

    void accessVia2(BusCycle& c, unsigned at) {
        const unsigned reg = at & 0x1E00u;
        if (reg == kVia2Ier) {
            if (c.kind == AccessKind::Write) {
                via2Enable_ = enableWrite(via2Enable_, byteOf(c));
                c.completeWrite();
                changed_();
                return;
            }
            readByte(c, uint8_t(via2Enable_ | 0x80u));
            return;
        }
        if (reg == kVia2Ifr) {
            // flags follow their sources
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            uint8_t v = via2Flags();
            if (v & via2Enable_ & 0x7Fu) v = uint8_t(v | 0x80u);
            readByte(c, v);
            return;
        }
        if (reg == kVia2Slots) {
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            readByte(c, slotRegister());
            return;
        }
        latchedAccess(c, 0x2000u | at, "VIA2 (PSC)");
    }

    // not built yet: kept, first access logged
    void latchedAccess(BusCycle& c, unsigned at, const char* who) {
        const unsigned slot = (at / 4u) % latched_.size();
        if (!reported_[slot]) {
            reported_[slot] = true;
            char text[96];
            std::snprintf(text, sizeof text, "%s register +$%04X %s, not built", who,
                          at & 0x1FFFu, c.kind == AccessKind::Write ? "written" : "read");
            Log::info("psc", text);
        }
        const unsigned lane = at & 3u;
        const unsigned size = c.size > 4 ? 4u : c.size;
        const unsigned shift = 8u * (4u - lane - size);
        const uint32_t mask = size == 4 ? 0xFFFFFFFFu : ((1u << (8u * size)) - 1u);
        uint32_t& r = latched_[slot];
        if (c.kind == AccessKind::Write) {
            r = (r & ~(mask << shift)) | ((uint32_t(c.data) & mask) << shift);
            c.completeWrite();
            return;
        }
        c.completeRead(BusData((r >> shift) & mask));
    }

    std::function<void()> changed_;
    std::array<std::array<Source, 8>, kLastLevel - kFirstLevel + 1> levelSource_{};
    std::array<Source, 8> via2Source_{};
    std::array<Source, 8> slotSource_{};
    std::array<uint8_t, kLastLevel - kFirstLevel + 1> levelEnable_{};
    std::array<uint8_t, kLastLevel - kFirstLevel + 1> levelLatch_{};   ///< latched requests
    std::array<uint8_t, kLastLevel - kFirstLevel + 1> latchable_{};    ///< which bits latch
    uint8_t via2Enable_ = 0;
    std::array<uint32_t, 2 * kBlockBytes / 4> latched_{};
    std::array<bool, 2 * kBlockBytes / 4> reported_{};
    PscSound sound_;
    PscFdcChannel fdc_;
    PscScsiChannel scsi_;
    PscMaceReceiveChannel maceReceive_;
    PscMaceTransmitChannel maceTransmit_;
    Registers registers_{*this};
    Via2 via2_{*this};
};

}  // namespace happymac
