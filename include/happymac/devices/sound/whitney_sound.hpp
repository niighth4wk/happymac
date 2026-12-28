// whitney_sound.hpp - whitney's sound interface and the singer codec
// references: PowerBook 520 and 540 Developer Note "Singer IC"; Apple HardwarePrivateEqu.a, SndPrimitives.a

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/log.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/core/signal.hpp"
#include "happymac/core/types.hpp"

namespace happymac {

// the asc's register file with whitney's FIFO behind it
// $F40 control, $F44 FIFO base, $F48-$F4C singer
// $1000/$1800 left and right data
// the FIFO's ram layout is not known; samples kept here
class WhitneySound : public Device {
public:
    bool isIo() const override { return true; }
    static constexpr size_t kWindowBytes = 0x2000;

    static constexpr size_t kVersion = 0x800;
    // ascMode: 1 is FIFO mode
    static constexpr size_t kMode = 0x801;
    static constexpr uint8_t kModeFifo = 1;
    static constexpr size_t kFifoControl = 0x803;     ///< ascFifoControl
    static constexpr uint8_t kFifoClear = 0x80;       ///< "toggle the clear FIFO bit"
    static constexpr size_t kFifoStatus = 0x804;
    static constexpr size_t kVolume = 0x806;          ///< ascVolControl, the volume in bits 5-7
    static constexpr size_t kIntControlA = 0xF09;     ///< bmIntControlA, 1 = masked
    static constexpr size_t kIntControlB = 0xF29;     ///< bmIntControlB
    static constexpr size_t kControl = 0xF40;         ///< wSndControl
    static constexpr size_t kDataA = 0x1000;          ///< wSndAData
    static constexpr size_t kDataB = 0x1800;          ///< wSndBData

    // wSndControl: rate, FIFO size, clock, power
    static constexpr uint8_t kRateMask = 0x03;
    static constexpr uint8_t kSizeMask = 0x0C;
    static constexpr uint8_t kSingerClock = 0x10;
    static constexpr uint8_t kSingerPower = 0x20;
    // the sound latch: set by asc use, cleared by a 1
    static constexpr uint8_t kSoundFlag = 0x40;
    // 22.05 kHz (DN, "Sound Sample Rates")
    static constexpr uint8_t kRate22k = 0x01;
    static constexpr double kSoundClock = 22'579'200.0;
    static constexpr double kRate22050 = kSoundClock / 1024.0;
    // 1K elements
    static constexpr uint8_t kSize1k = 0x00;
    static constexpr size_t kElements1k = 1024;
    // size code 11, taken as 1K (user, 2026-11-17)
    static constexpr uint8_t kSize11 = 0x0C;

    // the 190's whitney: bit 4 does not gate the clock
    enum class Board { PowerBook500, PowerBook190 };
    void setBoard(Board b) { board_ = b; }

    explicit WhitneySound(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    // the expansion bay's sound on the 1400: singer's digital outputs drive its analog switch
    // (mac os 8.1's cd driver: $8 at rest, $1 while a disc plays)
    static constexpr size_t kSingerCtl2 = 0xF4A;      ///< wSndSingerCtl2, digital outputs in bits 0-3
    static constexpr uint8_t kBaySoundMask = 0x09;
    static constexpr uint8_t kBaySoundOn = 0x01;
    // the bay's level over [from, to), full scale 1.0 (the switch raises it to the codec's)
    struct Analog { float left = 0, right = 0; };
    using AnalogInput = std::function<Analog(Tick from, Tick to)>;
    void attachBaySound(AnalogInput bay) { baySound_ = std::move(bay); }
    bool baySoundOn() const {
        return baySound_ && singerPowered() && (regs_[kSingerCtl2 + 1] & kBaySoundMask) == kBaySoundOn;
    }

    using Sink = std::function<void(int16_t left, int16_t right)>;
    void onSample(Sink sink) { sink_ = std::move(sink); }

    void attach(Scheduler& scheduler, const MasterClock& clock) {
        scheduler_ = &scheduler;
        clock_ = &clock;
        restartClock();
    }
    // to via2 cb1, active low
    void attachInterrupt(Signal& line) {
        irq_ = &line;
        irqDriver_ = line.addDriver();
        irqAsserted_ = false;
        line.drive(irqDriver_, true);
        updateIrq();
    }

    using Device::reset;  // the base reset(bool) stays visible
    void reset() {
        regs_.fill(0);
        soundFlag_ = false;
        a_.clear();
        b_.clear();
        restartClock();
        updateIrq();
    }

    // the rate now, or 0 if unknown
    double sampleRate() const {
        if (!singerClocked()) return 0;
        return (regs_[kControl] & kRateMask) == kRate22k ? kRate22050 : 0.0;
    }
    size_t queued() const { return b_.size() > a_.size() ? b_.size() : a_.size(); }
    unsigned long long samples() const { return samples_; }

    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        a &= kWindowBytes - 1u;
        // any access but to wSndControl
        const bool newUse = !(a <= kControl && kControl < a + c.size);
        if (c.kind == AccessKind::Write) {
            write(a, c.size, uint32_t(c.data));
            c.completeWrite();
        } else {
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) v = (v << 8) | readByte((a + i) & (kWindowBytes - 1u));
            c.completeRead(v);
        }
        if (newUse && !soundFlag_) {
            const bool clockedWas = singerClocked();
            soundFlag_ = true;
            if (singerClocked() != clockedWas) restartClock();
            updateIrq();
        }
    }
    bool soundFlag() const { return soundFlag_; }

private:
    // powered by bit 5 or by the sound latch
    bool singerPowered() const { return (regs_[kControl] & kSingerPower) != 0 || soundFlag_; }
    bool singerClocked() const {
        if (!singerPowered()) return false;
        return board_ == Board::PowerBook190 || (regs_[kControl] & kSingerClock) != 0;
    }
    size_t capacity() const {
        const uint8_t code = regs_[kControl] & kSizeMask;
        if (code == kSize1k) return kElements1k;
        if (code == kSize11 && board_ == Board::PowerBook190) return kElements1k;
        return 0u;
    }

    uint8_t readByte(size_t a) const {
        if (a == kFifoStatus) return fifoStatus();
        // input FIFOs not modelled
        if (a >= kDataA) return 0;
        if (a == kControl) return uint8_t(regs_[a] | (soundFlag_ ? kSoundFlag : 0u));
        return regs_[a];
    }

    void write(size_t a, unsigned size, uint32_t data) {
        // a word into a FIFO; a long is two
        if (a >= kDataA) {
            auto& queue = a >= kDataB ? b_ : a_;
            for (unsigned i = 0; i + 1 < size; i += 2) {
                const auto element = int16_t(uint16_t(data >> (8u * (size - 2u - i))));
                if (queue.size() < capacity()) queue.push_back(element);
            }
            updateIrq();
            return;
        }
        const uint8_t controlWas = regs_[kControl];
        const bool clockedWas = singerClocked();
        for (unsigned i = 0; i < size && a + i < kDataA; ++i)
            regs_[a + i] = uint8_t(data >> (8u * (size - 1u - i)));
        // a 1 clears the latch
        if (a <= kControl && kControl < a + size) {
            if (regs_[kControl] & kSoundFlag) soundFlag_ = false;
            regs_[kControl] &= uint8_t(~kSoundFlag);
        }
        if (a <= kFifoControl && kFifoControl < a + size && (regs_[kFifoControl] & kFifoClear)) {
            a_.clear();
            b_.clear();
        }
        if (regs_[kControl] != controlWas || singerClocked() != clockedWas) restartClock();
        updateIrq();
    }

    // as the $Bx part's FIFO status
    uint8_t fifoStatus() const {
        const size_t full = capacity();
        uint8_t s = 0;
        if (a_.size() <= full / 2u) s |= 0x01u;
        if (a_.empty() || a_.size() >= full) s |= 0x02u;
        if (b_.size() <= full / 2u) s |= 0x04u;
        if (b_.empty() || b_.size() >= full) s |= 0x08u;
        return s;
    }

    // ask when half empty, unmasked, in FIFO mode only
    void updateIrq() {
        if (!irq_) return;
        const bool running = sampleRate() > 0 && regs_[kMode] == kModeFifo;
        const size_t half = capacity() / 2u;
        const bool wants = running && ((!(regs_[kIntControlA] & 1u) && a_.size() <= half) ||
                                       (!(regs_[kIntControlB] & 1u) && b_.size() <= half));
        if (wants != irqAsserted_) {
            irqAsserted_ = wants;
            irq_->drive(irqDriver_, !wants);
        }
    }

    void restartClock() {
        if (!scheduler_ || !clock_) return;
        if (event_) scheduler_->cancel(event_);
        event_ = 0;
        const double rate = sampleRate();
        if (rate <= 0) {
            if (singerClocked() &&
                !reportedRate_) {
                reportedRate_ = true;
                Log::info("whitney", "sound rate code with no known clock: no samples");
            }
            return;
        }
        period_ = double(clock_->masterRate()) / rate;
        nextAt_ = double(scheduler_->now()) + period_;
        scheduleNext();
    }
    void scheduleNext() {
        const Tick at = Tick(nextAt_);
        const Tick now = scheduler_->now();
        event_ = scheduler_->scheduleAfter(at > now ? at - now : 0, [this] { sample(); }, "Whitney sound");
    }

    // one element out of each FIFO
    void sample() {
        event_ = 0;
        ++samples_;
        if (!a_.empty()) { left_ = a_.front(); a_.pop_front(); }
        if (!b_.empty()) { right_ = b_.front(); b_.pop_front(); }
        updateIrq();
        if (sink_) {
            // the asc's volume law
            const int volume = int(regs_[kVolume] >> 5) + 1;
            int left = left_ * volume / 8, right = right_ * volume / 8;
            // analog, so past the asc's volume
            if (baySoundOn()) {
                const Tick now = scheduler_->now();
                const Analog bay = baySound_(now - Tick(period_), now);
                left = std::clamp(left + int(bay.left * 32767.0f), -32768, 32767);
                right = std::clamp(right + int(bay.right * 32767.0f), -32768, 32767);
            }
            sink_(int16_t(left), int16_t(right));
        }
        nextAt_ += period_;
        scheduleNext();
    }

    std::string name_;
    Board board_ = Board::PowerBook500;
    std::array<uint8_t, kDataA> regs_{};
    std::deque<int16_t> a_, b_;
    int16_t left_ = 0, right_ = 0;
    Sink sink_;
    AnalogInput baySound_;
    Scheduler* scheduler_ = nullptr;
    const MasterClock* clock_ = nullptr;
    Scheduler::Handle event_ = 0;
    double period_ = 0, nextAt_ = 0;
    bool reportedRate_ = false;
    Signal* irq_ = nullptr;
    unsigned irqDriver_ = 0;
    bool irqAsserted_ = false;
    bool soundFlag_ = false;  ///< wSingerSNDFlag, the "sound latch"
    unsigned long long samples_ = 0;
};

}  // namespace happymac
