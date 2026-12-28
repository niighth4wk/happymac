// power_mac_board.hpp - what the power macintoshes' boards share: the processor's pacing, cuda, the codec
// references: PowerPC 601 User's Manual ("601UM"); Power Macintosh Computers Developer Note (1994, "DN") ch. 2; Power Macintosh 8100 schematic 051-0333; Power Macintosh 7200 schematic 820-0583

#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "happymac/core/developer.hpp"
#include "happymac/core/log.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/cpu/ppc/ppc601.hpp"
#include "happymac/cpu/ppc/ppc604.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/sound/awacs.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/powermac/powerbook_power.hpp"
#include "happymac/machines/powermac/unseen_events.hpp"

namespace happymac {

// a 601's or 604's board: the processor on its bus, cuda on via1, awacs. a machine
// adds its memory controller, its i/o controller and the chips behind them
template <class Cpu>
class PowerMacBoardOn {
public:
    // the 601 counts its rtc pin; the later cores divide their own clock (604UM 2.1.1)
    static constexpr bool kRtcPin = std::is_same_v<Cpu, Ppc601>;

    PowerMacBoardOn(const char* name, RomImage rom, std::vector<uint8_t> cudaRom, Hertz cpuClock)
        : rom_(std::move(rom)),
          machine_(name, AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          cuda_(std::move(cudaRom)),
          cpuClock_(cpuClock) {}
    virtual ~PowerMacBoardOn() = default;
    PowerMacBoardOn(const PowerMacBoardOn&) = delete;
    PowerMacBoardOn& operator=(const PowerMacBoardOn&) = delete;

    // the codec's input pins with both jacks empty (051-0333 sheet 19)
    static constexpr uint8_t kAwacsInputPins = 0b1000;
    // a plug in the sound input jack opens its two switch contacts:
    // InputSense (P_IN_2) pulled up, MicSense* (P_IN_3) pulled down (051-0333 sheet 19)
    static constexpr uint8_t kAwacsInputPinsPlugged = 0b0100;
    // the pci powerbooks: P_IN_0 high with no headphones in; low, their rom mutes the speakers (276EC1F1, $FFF0_3A94)
    static constexpr uint8_t kAwacsNoHeadphones = 0b0001;

    // --- clocks (DN tables 2-2, 2-3) ---
    static constexpr Hertz kIoClock = 31'334'400;
    // the i/o oscillator halved twice: c16m, then c8m (051-0333 sheet 11)
    static constexpr Hertz kSccClock = kIoClock / 2;
    static constexpr Hertz kRtcClock = kIoClock / 4;
    // the scc's rtxc, as the rom's serial driver divides it
    static constexpr Hertz kSccRtxcClock = rate::kScc;
    // 20MhzClk: mace's xtal and curio's SCSICLK (sheets 11, 13)
    static constexpr Hertz kEthernetClock = 20'000'000;
    // the vias' clock: the i/o clock over 40 (derived, 783.36 kHz as every mac)
    static constexpr Hertz kViaClock = kIoClock / 40;
    static constexpr Hertz kCudaClock = Egret::kFastHz;

    // cuda's link through VIA1 PB3-PB5 (VIA1InitPDM)
    enum Via1PortB : unsigned { kTreq = 3, kByteAck = 4, kTip = 5 };
    // cuda's own pins, as the quadra 840av's
    enum CudaPortA : unsigned {
        kCudaShutdownEnable = 0, kCudaPowerKey = 2, kCudaPa4 = 4, kCudaAdbIn = 6, kCudaAdbOut = 7,
    };
    enum CudaPortB : unsigned {
        kCudaPowerSense = 0, kCudaTreq = 1, kCudaByteAck = 2, kCudaTip = 3,
        kCudaViaClock = 4, kCudaViaData = 5, kCudaIicData = 6, kCudaIicClock = 7,
    };
    // pc2 is CudaNmi*, pc3 the reset (8100 board 051-0333 sheet 16)
    enum CudaPortC : unsigned { kCudaNmi = 2, kCudaReset = 3 };

    Machine& machine() { return machine_; }
    Cpu& cpu() { return cpu_; }
    Via& via1() { return via1_; }
    Awacs& awacs() { return awacs_; }
    Egret& cuda() { return cuda_; }
    // a powerbook's power management unit, where the others have cuda; null on them
    PowerBookPower* powerBookPower() { return pmu_.get(); }
    AdbWire& adbWire() { return adbWire_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    // a unit's own address in its prom
    void setStationAddress(const std::array<uint8_t, 6>& station) {
        ethernetProm_.program(ethernetPromImage(station));
    }

    // --- the speaker: awacs's output c, one call a serial frame ---
    void onSpeakerFrame(std::function<void(int16_t, int16_t)> sink) {
        speaker_ = std::move(sink);
        followLoopThrough();
    }
    // the internal cd drive's line out, cabled to awacs's input c (8100 sheet 19, J18)
    void attachCdAudio(Awacs::AnalogInput cd) {
        awacs_.attachCdInput(std::move(cd));
        followLoopThrough();
    }
    // a source in the sound input jack (awacs's input b), one level a codec frame; null unplugs
    void plugSoundInput(std::function<double()> level) {
        const bool plugged = bool(level);
        if (plugged)
            awacs_.attachMicrophoneInput([this, level = std::move(level)](Tick from, Tick) {
                // the speaker's loopthrough and the adc ask for the same frame
                if (from != soundInputFrom_ || !soundInputHeld_) {
                    soundInputFrom_ = from;
                    soundInputLevel_ = level();
                    soundInputHeld_ = true;
                }
                return Awacs::Analog{soundInputLevel_, soundInputLevel_};
            });
        else
            awacs_.attachMicrophoneInput(nullptr);
        soundInputHeld_ = false;
        awacs_.setInputPins((plugged ? kAwacsInputPinsPlugged : kAwacsInputPins) | (pmu_ ? kAwacsNoHeadphones : 0));
        followLoopThrough();
    }
    bool soundInputPlugged() const { return awacs_.hasMicrophoneInput(); }

    bool supplyOn() const { return supply_.on(); }
    bool heldInReset() const { return heldInReset_; }

    // --- what the user does: the adb keyboard and mouse on cuda's adb ---
    void key(uint8_t transitionCode, bool down) {
        if (pmu_) return pmu_->key(transitionCode, down);
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    // cuda's clock and parameter ram, kept by its battery, put back at reset's release
    void restoreBattery(uint32_t seconds, const uint8_t* pram) {
        if (pmu_) {
            pmu_->chip().setSeconds(seconds);
            for (unsigned i = 0; pram && i < 256; ++i) pmu_->chip().setParameterRam(i, pram[i]);
            return;
        }
        pendingSeconds_ = seconds;
        hasPendingSeconds_ = true;
        if (pram) pendingPram_.assign(pram, pram + 256);
    }

    // something not built yet was reached; the machine stops after the instruction
    bool stopped() const { return !stopReason_.empty(); }
    const std::string& stopReason() const { return stopReason_; }

    void powerOn() {
        resetDevices();
        heldInReset_ = true;
        if (pmu_) {
            pmu_->powerOn();
            return startSlots();
        }
        cuda_.reset();
        cuda_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kCudaClock));
        startSlots();
        keyboardReadyAt_ = machine_.scheduler().now() +
                           Tick(machine_.clock().masterRate() / 1000u * kBatteryBeforeKeyMs);
    }
    // cuda's cold start is long over when the power key is pressed
    static constexpr unsigned kBatteryBeforeKeyMs = 500;

    // the interrupt switch on the rear (S3): it grounds CudaNmi* while held
    void interruptSwitch(bool down) { nmiLine_.driveTristate(nmiSwitchDriver_, false, down); }

    void powerKey(bool down) {
        if (pmu_) return pmu_->powerKey(down);
        const Tick now = machine_.scheduler().now();
        const Tick at = std::max(now, keyboardReadyAt_);
        if (at == now) {
            keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
            return;
        }
        machine_.scheduler().scheduleAfter(at - now, [this, down] {
            keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        }, "power key");
    }

    // up to `instructions`, or idle time while reset is held
    uint64_t run(uint64_t instructions) {
        Scheduler& s = machine_.scheduler();
        uint64_t ran = 0;
        while (ran < instructions && !stopped()) {
            if (heldInReset_) {
                s.runUntil(s.now() + idleTicks_);
                clockRtc();  // the pin runs through reset
                if (runEnds_ && runEnds_(runEndsContext_)) break;
                if (s.now() >= idleBudgetEnd_) break;
                continue;
            }
            if (cpu_.state() != PpcProcessor::State::Running) break;
            if (clockDivider_ != wantedDivider_) {
                clockDivider_ = wantedDivider_;
                followClock();
            }
            // a batch runs to the next event; the 601 may trail queued writes
            batchStart_ = s.now() == schedulerAtFinish_ ? cpuAt_ : s.now();
            batchCycles_ = cpu_.cycles();
            machine_.setProcessorActive(true);
            ran += cpu_.run(instructions - ran, batches_ ? batchLimit() : batchCycles_);
            machine_.setProcessorActive(false);
            cpuAt_ = finishInstruction();
            s.runUntil(cpuAt_);
            schedulerAtFinish_ = s.now();
            clockRtc(cpuAt_);
            if (runEnds_ && runEnds_(runEndsContext_)) break;
            if (!kRtcPin && s.now() >= idleBudgetEnd_) break;  // asleep, only an event ends it
        }
        return ran;
    }
    // the experimental faster processor: no caches, a clock an instruction, that
    // clock 1/multiplier of the 601's own; 1 is the 601 as it is
    void setFasterProcessor(unsigned multiplier) {
        const unsigned m = std::max(1u, multiplier);
        if (m == fasterMultiplier_) return;
        fasterMultiplier_ = m;
        cpu_.setFaster(m > 1);
        if (jitChoice_ < 0 && batches_) translate(m > 1 && blocksWanted_);
        followClock();
    }
    void followClock() {
        instructionTicks_ =
            std::max<Tick>(1, machine_.clock().ticksPerCycle(cpuClock_) * clockDivider_ / fasterMultiplier_);
        if constexpr (!kRtcPin) cpu_.setClocksPerTimeBase(clocksPerTimeBase_ * fasterMultiplier_);
    }
    // the processor's clock slowed by the board, from the next instruction on
    void divideClock(unsigned by) { wantedDivider_ = by; }
    // the machine's code in blocks, at any speed: a 603's, 604's or 750's as host code, the
    // 601's timed whole, and as host code with the faster processor
    void setTranslatedBlocks(bool on) {
        blocksWanted_ = on;
        if constexpr (kRtcPin) cpu_.setBlocks(batches_ && on), cpu_.setHostBlocks(jitChoice_ < 0 ? on : jitChoice_ == 1);
        else cpu_.setTranslated(jitChoice_ < 0 ? on : jitChoice_ == 1);
        if (jitChoice_ < 0 && batches_) translate(fasterMultiplier_ > 1 && on);
    }
    // the experimental estimated timing: not the 601's
    void setEstimatedTiming(bool on) {
        if constexpr (!kRtcPin) cpu_.setEstimated(on);
    }
    unsigned fasterProcessor() const { return fasterMultiplier_; }
    // one instruction at a time, and every idle pass run, as an instrument to compare against
    void setInstructionBatches(bool on) {
        batches_ = on;
        cpu_.setIdlePasses(on);
        cuda_.setRunAhead(on);
        if (pmu_) pmu_->setRunAhead(on);
        cpu_.setBlocks(on && (blocksWanted_ || !kRtcPin));
        if (!on) translate(false);
    }
    // the rtc edge before which the dec cannot request an exception
    Tick decrementerHorizon() {
        if constexpr (kRtcPin) {
            const uint64_t edge = rtcEdges_ + cpu_.rtcEdgesBeforeDecrementer();
            if (edge != horizonEdge_) {
                const Tick product = Tick(edge) * machine_.clock().masterRate();
                horizonEdge_ = edge;
                horizonAt_ = (product + kRtcClock - 1) / kRtcClock;
            }
        }
        return horizonAt_;
    }
    UnseenEvents::Batch batch() const { return {batchStart_, batchCycles_, instructionTicks_, idleBudgetEnd_}; }
    // the processor clock where the batch must stop: at least one instruction on
    uint64_t batchLimit() {
        // the later cores watch their own decrementer, and may nap to the end
        const Tick horizon = std::min(machine_.scheduler().nextEventTime(), kRtcPin ? decrementerHorizon() : idleBudgetEnd_);
        return batchCycles_ + UnseenEvents::clocksTo(batch(), horizon);
    }
    // --- events the processor cannot see, run ahead while its idle passes are counted ---
    void unseenOn(PpcProcessor::Bus& bus) {
        bus.nextUnseen = [this] { return !kRtcPin && machine_.scheduler().nextUnseen(); };
        bus.runUnseen = [this](uint64_t until, uint64_t pass) {
            return unseen_.run(machine_.scheduler(), batch(), until, pass);
        };
    }
    bool ranAhead() { return unseen_.ahead(machine_.scheduler()); }
    void spend(Tick ticks) {
        Scheduler& s = machine_.scheduler();
        const bool ahead = ranAhead();
        const Tick from = ahead ? std::max(instructionStart(), heldUntil_) : s.now();
        busFreeAt_ = std::max(from, busFreeAt_) + ticks;
        s.runUntil(busFreeAt_);
    }
    // an instruction in a batch reached the board: its time, and the rtc, brought to its start
    void batchSync() {
        if (cpu_.stepsThisRun() == 0) return;  // the first is already current
        const Tick start = instructionStart();
        machine_.scheduler().runUntil(start);
        clockRtc(start);
    }
    Tick instructionStart() const {
        return batchStart_ + Tick(cpu_.stepCycles() - batchCycles_) * instructionTicks_;
    }
    // the just-run instruction's end, stalled for the tenures it waited on
    Tick finishInstruction() {
        const Tick start = instructionStart();
        if (heldUntil_ > start) {
            const uint64_t ticks = uint64_t(heldUntil_ - start), clock = uint64_t(instructionTicks_);
            cpu_.stall((ticks + clock - 1) / clock);
        }
        heldUntil_ = 0;
        return start + Tick(cpu_.cycles() - cpu_.stepCycles()) * instructionTicks_;
    }
    // the 601's rtc pin, from machine time: the edges by the 601's own time
    void clockRtc() { clockRtc(machine_.scheduler().now()); }
    void clockRtc([[maybe_unused]] Tick now) {
        if constexpr (kRtcPin) stepRtc(now);
    }
    void stepRtc(Tick now) {
        // edge k at ceil(k * rate / rtc), stepped without division
        if (now < nextRtcEdgeAt_) return;
        uint64_t edges = rtcEdges_;
        unsigned stepped = 0;
        while (rtcStepQuotient_ != 0 && now >= nextRtcEdgeAt_ && stepped < kRtcEdgesStepped) {
            ++edges;
            ++stepped;
            rtcEdgeRemainder_ += rtcStepRemainder_;
            rtcEdgeQuotient_ += rtcStepQuotient_;
            if (rtcEdgeRemainder_ >= kRtcClock) {
                rtcEdgeRemainder_ -= kRtcClock;
                ++rtcEdgeQuotient_;
            }
            nextRtcEdgeAt_ = rtcEdgeQuotient_ + (rtcEdgeRemainder_ != 0);
        }
        // the first call, or a long jump: found by division
        if (now >= nextRtcEdgeAt_) edges = seekRtcEdge(now);
        if (edges > rtcEdges_) cpu_.clockRtc(uint32_t(edges - rtcEdges_));
        rtcEdges_ = edges;
    }
    // the edges by `now`, floor(now * rtc / rate), and the next edge's time
    uint64_t seekRtcEdge(Tick now) {
        const uint64_t rate = machine_.clock().masterRate();
        const uint64_t edges = uint64_t(now * kRtcClock / rate);
        const Tick product = Tick(edges + 1) * rate;
        rtcEdgeQuotient_ = product / kRtcClock;
        rtcEdgeRemainder_ = uint64_t(product % kRtcClock);
        rtcStepQuotient_ = rate / kRtcClock;
        rtcStepRemainder_ = rate % kRtcClock;
        nextRtcEdgeAt_ = rtcEdgeQuotient_ + (rtcEdgeRemainder_ != 0);
        return edges;
    }
    // how long run() may wait for cuda to release reset
    void setIdleBudget(Tick until) { idleBudgetEnd_ = until; }
    // asked after each batch's events: true ends run(), as at the end of a frame
    void endRunWhen(bool (*ends)(void*), void* context) {
        runEnds_ = ends;
        runEndsContext_ = context;
    }

    using Transfer = PpcProcessor::Bus::Transfer;
    void timeTransfer(Transfer t, uint32_t a, bool starting) {
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        if (write && starting) waitForWriteQueueEntry();
        timeTenure(t, a, starting);
        if (starting) return;
        const Tick done = ranAhead() ? busFreeAt_ : machine_.scheduler().now();
        busFreeAt_ = done;
        if (write) queueWrite(done);
        else heldUntil_ = done;
    }

    // whether every write posted before the instruction about to run is done
    bool writesDone() const {
        const Tick now = batchStart_ + Tick(cpu_.cycles() - batchCycles_) * instructionTicks_;
        return busFreeAt_ <= now && *std::max_element(writeQueueDone_.begin(), writeQueueDone_.end()) <= now;
    }

    // --- the 601's write queue (601UM 4.10.1, 7.2.2.2) ---
    // two entries hold writes; the 601 stalls only when both are full
    static constexpr unsigned kWriteQueueEntries = 2;
    void waitForWriteQueueEntry() {
        const Tick at = std::max(instructionStart(), heldUntil_);
        const Tick free = *std::min_element(writeQueueDone_.begin(), writeQueueDone_.end());
        if (free > at) heldUntil_ = free;
    }
    void queueWrite(Tick done) {
        *std::min_element(writeQueueDone_.begin(), writeQueueDone_.end()) = done;
    }

protected:
    // --- what the machine provides ---
    virtual void resetDevices() = 0;
    // the slots' cards as the supply comes on
    virtual void startSlots() {}
    // the transfer's clocks on the processor bus
    virtual void timeTenure(Transfer t, uint32_t a, bool starting) = 0;
    // the codec's frame, 0 at a rate not built, and whether dma feeds it
    virtual Tick soundFrameTicks() = 0;
    virtual bool soundRunning() = 0;
    // CudaNmi*
    virtual void nmiChanged(bool high) = 0;
    // cuda's pins only this board wires, over the shared ones' levels
    virtual uint8_t cudaBoardPins(unsigned port, uint8_t level) const = 0;
    // cuda's irq pin: pulled up where nothing drives it
    virtual bool cudaIrqLevel() const { return true; }

    uint8_t cudaPortLevel(unsigned port) const {
        uint8_t v = 0xFF;
        auto put = [&](unsigned bit, bool level) {
            if (!level) v = static_cast<uint8_t>(v & ~(1u << bit));
        };
        switch (port) {
        case 0:
            put(kCudaAdbIn, adbLine_.level());
            put(kCudaShutdownEnable, pfwLine_.level());
            put(kCudaPowerKey, keyboardPowerLine_.level());
            break;
        case 1:
            put(kCudaPowerSense, supply_.on());
            put(kCudaByteAck, byteAckLine_.level());
            put(kCudaTip, tipLine_.level());
            put(kCudaViaClock, shiftClockLine_.level());
            put(kCudaViaData, shiftDataLine_.level());
            put(kCudaIicData, iicDataLine_.level());
            put(kCudaIicClock, iicClockLine_.level());
            break;
        case 2:
            put(kCudaNmi, nmiLine_.level());
            put(kCudaReset, resetLine_.level());
            break;
        }
        return cudaBoardPins(port, v);
    }

    void cudaDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
        auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
        switch (port) {
        case 0:
            adbLine_.drive(adbDriver_, !(out(kCudaAdbOut) && high(kCudaAdbOut)));
            pfwLine_.driveTristate(pfwDriver_, high(kCudaShutdownEnable), out(kCudaShutdownEnable));
            break;
        case 1:
            treqLine_.driveTristate(treqDriver_, high(kCudaTreq), out(kCudaTreq));
            shiftClockLine_.driveTristate(shiftClockDriver_, high(kCudaViaClock), out(kCudaViaClock));
            shiftDataLine_.driveTristate(shiftDataDriver_, high(kCudaViaData), out(kCudaViaData));
            iicDataLine_.driveTristate(iicDataDriver_, high(kCudaIicData), out(kCudaIicData));
            iicClockLine_.driveTristate(iicClockDriver_, high(kCudaIicClock), out(kCudaIicClock));
            break;
        case 2:
            nmiLine_.driveTristate(nmiDriver_, high(kCudaNmi), out(kCudaNmi));
            resetLine_.driveTristate(resetDriver_, high(kCudaReset), out(kCudaReset));
            break;
        }
    }

    // cuda's pins, the power supply, the adb and the reset it holds; via1's side of the link
    void wireCuda() {
        awacs_.onRegisterSent([this] { followLoopThrough(); });
        if (pmu_) return wirePowerManager();
        Egret::Pins pins;
        pins.portLevel = [this](unsigned port) { return cudaPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            cudaDriven(port, driven, level);
        };
        pins.irqLevel = [this] { return cudaIrqLevel(); };
        cuda_.setPins(pins);
        adbDriver_ = adbLine_.addDriver();
        adbLine_.drive(adbDriver_, true);
        treqDriver_ = treqLine_.addDriver();
        shiftClockDriver_ = shiftClockLine_.addDriver();
        shiftDataDriver_ = shiftDataLine_.addDriver();
        // amic pin 13 to cuda pb5, unpulled: keeps its last level (051-0333 sheet 16)
        shiftDataLine_.setUnterminated();
        resetDriver_ = resetLine_.addDriver();
        // CudaNmi*: cuda's pc2 and the switch, the amic's nmi (051-0333 sheet 16)
        nmiDriver_ = nmiLine_.addDriver();
        nmiSwitchDriver_ = nmiLine_.addDriver();
        nmiLine_.driveTristate(nmiDriver_, true, false);
        nmiLine_.driveTristate(nmiSwitchDriver_, true, false);
        nmiLine_.observe([this](bool high) { nmiChanged(high); });
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);
        pfwDriver_ = pfwLine_.addDriver();
        pfwLine_.driveTristate(pfwDriver_, true, false);
        // the pull-up is on main +5 V: SHUTDOWN_ENABLE high only with the supply on
        pfwLine_.setIdleLevel(supply_.on());
        supply_.observe([this](bool on) {
            cuda_.irqChanged();  // its power sense pin, port b's or irq
            pfwLine_.setIdleLevel(on);
        });
        // a pin cuda read changing first rewinds its run-ahead
        for (Signal* line : {&adbLine_, &pfwLine_, &keyboardPowerLine_, &byteAckLine_, &tipLine_,
                             &shiftClockLine_, &shiftDataLine_, &iicDataLine_, &iicClockLine_, &resetLine_, &nmiLine_})
            line->observe([this](bool) { cuda_.inputChanged(); });
        cuda_.setRunAhead(batches_);
        supply_.attachPowerFailWarning(pfwLine_);
        // the adb line reaches nothing but cuda
        cuda_.setUnseenBits(0, uint8_t(1u << kCudaAdbIn | 1u << kCudaAdbOut));
        adbWire_.setQuiet(true);
        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);
        // cuda's reset line is the 601's HRESET
        resetLine_.observe([this](bool high) {
            if (high && heldInReset_) {
                applyBattery();
                resetDevices();
                cpu_.hardReset();
                heldInReset_ = false;
            } else if (!high && !heldInReset_) {
                heldInReset_ = true;
            }
        });
    }
    // before the wiring
    void fitPowerManager() { pmu_ = std::make_unique<PowerBookPower>(machine_, via1_, supply_, adbLine_); }
    void wirePowerManager() {
        pmu_->onProcessorPower([this] { followPower(); });
        nmiDriver_ = nmiLine_.addDriver();
        nmiSwitchDriver_ = nmiLine_.addDriver();
        nmiLine_.driveTristate(nmiDriver_, true, false);
        nmiLine_.driveTristate(nmiSwitchDriver_, true, false);
        nmiLine_.observe([this](bool high) { nmiChanged(high); });
        pmu_->onNmi([this](bool on) { nmiLine_.driveTristate(nmiDriver_, false, on); });
        pmu_->wire();
        pmu_->setRunAhead(batches_);
        adbWire_.setQuiet(true);
        // the keyboard is the unit's own; the trackpad is on its adb
        adbWire_.addDevice(adbMouse_);
    }
    void followPower() {
        const bool held = pmu_->processorHeld();
        if (pmu_->asleep()) slept_ = !heldInReset_ || slept_;
        if (pmu_->stateLost()) slept_ = false;
        if (held == heldInReset_) return;
        heldInReset_ = held;
        if (held) return;
        if (slept_) {
            slept_ = false;  // it runs on, and the unit's interrupt wakes it (3400 DN ch. 4)
            return;
        }
        resetDevices();
        cpu_.hardReset();
    }
    bool slept_ = false;  // held while asleep, its state kept
    void wireVia1ToCuda() {
        if (pmu_) return;  // wired with it
        via1_.attachPortB(kTreq, treqLine_);
        via1_.attachPortB(kByteAck, byteAckLine_);
        via1_.attachPortB(kTip, tipLine_);
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
    }

    void chooseTranslation() {
        // translated blocks: with the faster processor, unless a developer says otherwise
        if (const char* jit = developerSetting("HAPPYMAC_PPC_JIT")) {
            jitChoice_ = jit[0] == '1' ? 1 : 0;
            if constexpr (!kRtcPin) cpu_.setTranslated(jitChoice_ == 1);
            else cpu_.setHostBlocks(jitChoice_ == 1);
            translate(jitChoice_ == 1);
        }
    }
    // the 601's own
    void translate([[maybe_unused]] bool on) {
        if constexpr (kRtcPin) cpu_.setJit(on);
    }

    // rom pages the 601 may read directly; none while watched
    const uint8_t* romReadPage(uint32_t page, uint32_t romStart) {
        constexpr Address kPageBits = 0xFFF;
        const AddressDecoder& d = machine_.decoder();
        if (page < romStart || machine_.observed() || machine_.translating() || d.overlayExitArmed())
            return nullptr;
        for (const DecodeRule& r : d.rules()) {
            if (r.acknowledgeOnly || !(r.modes & d.mode())) continue;
            const Address high = r.significant & ~kPageBits;
            if ((page & high) != (r.match & high)) continue;
            // the first rule that could claim any of the page must take all of it, linearly
            if (r.device != &romDevice_ || (r.significant & kPageBits) || (r.select & kPageBits) != kPageBits ||
                r.portBytes != 0 || r.termination != Termination::Dtack)
                return nullptr;
            const Address offset = r.deviceAddress(page);
            if (offset + kPageBits + 1 > romDevice_.size()) return nullptr;
            return romDevice_.data() + offset;
        }
        return nullptr;
    }

    // cuda's seconds count at $AB-$AE and its parameter ram, as the 840av's cuda
    void applyBattery() {
        if (hasPendingSeconds_) {
            for (unsigned i = 0; i < 4; ++i)
                cuda_.poke(uint16_t(0xAB + i), uint8_t(pendingSeconds_ >> (24 - 8 * i)));
            hasPendingSeconds_ = false;
        }
        for (size_t i = 0; i < pendingPram_.size(); ++i)
            cuda_.setParameterRam(unsigned(i), pendingPram_[i]);
        pendingPram_.clear();
    }

    void stop(const std::string& what) {
        if (stopReason_.empty()) stopReason_ = what + " is not built";
    }

    // a part reached before it is built: the machine stops, never a guess
    struct NotBuilt : Device {
        PowerMacBoardOn& mac;
        std::string name_;
        NotBuilt(PowerMacBoardOn& m, std::string n) : mac(m), name_(std::move(n)) {}
        const std::string& name() const override { return name_; }
        // not memory: an instrument's read is refused, never a stop
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            char where[96];
            std::snprintf(where, sizeof where, " ($%08X, a %s of %u byte%s)", unsigned(c.address),
                          c.kind == AccessKind::Write ? "write" : "read", c.size,
                          c.size == 1 ? "" : "s");
            (void)a;
            mac.stop(name_ + where);
            if (c.kind == AccessKind::Write) c.completeWrite();
            else c.completeRead(0);
        }
    };

    // a curio part's byte registers, every stride up to span
    struct ByteRegisterWindow : Device {
        PowerMacBoardOn& mac;
        Device& part;
        std::string name_;
        Address span, stride;
        ByteRegisterWindow(PowerMacBoardOn& m, Device& p, std::string n, Address sp, Address st)
            : mac(m), part(p), name_(std::move(n)), span(sp), stride(st) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.size == 1 && a <= span && a % stride == 0) {
                part.access(c, a);
                return;
            }
            char where[128];
            std::snprintf(where, sizeof where, "%s offset $%04X ($%08X, a %s of %u byte%s)", name_.c_str(),
                          unsigned(a), unsigned(c.address), c.kind == AccessKind::Write ? "write" : "read",
                          c.size, c.size == 1 ? "" : "s");
            mac.stop(where);
            if (c.kind == AccessKind::Write) c.completeWrite();
            else c.completeRead(0);
        }
    };

    // an undecoded address: the amic's TEA after 40 us (DN "Memory Management")
    struct AddressErrorTimeout : Device {
        Machine& machine;
        Tick limit;
        Tick started = 0;
        bool timing = false;
        std::string name_;
        AddressErrorTimeout(Machine& m, Tick t, std::string n) : machine(m), limit(t), name_(std::move(n)) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const Tick now = machine.scheduler().now();
            if (!timing) {
                timing = true;
                started = now;
            }
            if (now - started < limit) return;  // held: time passes, other parts run
            timing = false;
            c.termination = Termination::TransferError;
        }
    };

    // a wide read of a byte register repeats it per lane (PDM ERS 4.1.1)
    struct CpuIdRegister : Device {
        std::string name_ = "CPU ID";
        uint32_t value = 0;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            const uint64_t byte = (value >> (8u * (3u - (a & 3u)))) & 0xFFu;
            uint64_t smeared = 0;
            for (unsigned i = 0; i < c.size && i < 8; ++i) smeared = smeared << 8 | byte;
            c.completeRead(BusData(smeared));
        }
    };

    // an empty chip select: writes vanish, reads float to ones
    struct EmptyByteSelect : Device {
        std::string name_;
        explicit EmptyByteSelect(std::string n) : name_(std::move(n)) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) c.completeWrite();
            else c.completeRead(BusData(~uint64_t(0) >> (64u - 8u * std::min(c.size, 8u))));
        }
    };

    RomImage rom_;
    Machine machine_;
    Rom romDevice_;
    std::string stopReason_;
    std::array<Tick, kWriteQueueEntries> writeQueueDone_{};  // when each entry's tenure ends
    Tick heldUntil_ = 0;                                      // the instruction waits on the bus to here
    Tick busFreeAt_ = 0;                                      // the last tenure's end
    UnseenEvents unseen_;
    Tick cpuAt_ = 0, schedulerAtFinish_ = 0;                  // the 601's own time, and the board's then
    // u6's address prom, bit-reversed, xor $ff (PDMMaceEnet.a); bytes 8-31 read 0
    static constexpr unsigned kEthernetPromBytes = 32;
    static constexpr Address kEthernetPromSpan = kEthernetPromBytes * 0x10;
    static constexpr std::array<uint8_t, 6> kStationAddress = {0x08, 0x00, 0x07, 0x00, 0x00, 0x01};
    static std::vector<uint8_t> ethernetPromImage(const std::array<uint8_t, 6>& station) {
        auto reverse = [](uint8_t b) {
            uint8_t r = 0;
            for (unsigned i = 0; i < 8; ++i) r = uint8_t((r << 1) | ((b >> i) & 1u));
            return r;
        };
        std::array<uint8_t, kEthernetPromBytes> prom{};
        uint8_t sum = 0;
        for (unsigned i = 0; i < 6; ++i) sum ^= (prom[i] = reverse(station[i]));
        prom[7] = uint8_t(0xFF ^ sum);
        std::vector<uint8_t> image(kEthernetPromSpan);
        for (unsigned k = 0; k < image.size(); ++k) image[k] = prom[k >> 4];
        return image;
    }
    Rom ethernetProm_{"Ethernet address PROM", ethernetPromImage(kStationAddress)};
    Awacs awacs_{[this](const std::string& what) { stop(what); }};
    std::function<void(int16_t, int16_t)> speaker_;
    Tick lastSpeakerFrame_ = 0;
    // the sound input jack's level for the frame from soundInputFrom_
    Tick soundInputFrom_ = 0;
    double soundInputLevel_ = 0;
    bool soundInputHeld_ = false;
    Scheduler::Handle idleFrame_ = 0;
    void speakerFrame(uint32_t dac) {
        const Tick now = machine_.scheduler().now();
        const Awacs::Frame f = awacs_.speakerFrame(dac, lastSpeakerFrame_, now);
        lastSpeakerFrame_ = now;
        // one speaker, its amplifier fed both channels summed (8100 schematic sheet 19)
        const auto mono = int16_t((int(f.left) + int(f.right)) / 2);
        if (speaker_) speaker_(mono, mono);
    }
    // between dma frames the codec still plays the looped input
    void followLoopThrough() {
        if (idleFrame_ || !speaker_ || !awacs_.loopsThrough() || (!awacs_.hasCdInput() && !awacs_.hasMicrophoneInput()))
            return;
        const Tick period = soundFrameTicks();
        if (period == 0) return;
        idleFrame_ = machine_.scheduler().scheduleAfter(period, [this] {
            idleFrame_ = 0;
            if (!awacs_.loopsThrough()) return;
            if (!soundRunning()) speakerFrame(0);
            followLoopThrough();
        }, "AWACS frame");
    }
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Egret cuda_;
    Signal& iicDataLine_ = machine_.addSignal("IIC_Data", Combine::WiredAnd, true);
    int iicDataDriver_ = iicDataLine_.addDriver();
    Signal& iicClockLine_ = machine_.addSignal("IIC_Clk", Combine::WiredAnd, true);
    int iicClockDriver_ = iicClockLine_.addDriver();
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    AdbWire adbWire_{machine_, adbLine_};
    Signal& treqLine_ = machine_.addSignal("TREQ*", Combine::WiredAnd, true);
    int treqDriver_ = 0;
    Signal& byteAckLine_ = machine_.addSignal("BYTEACK*", Combine::Exclusive, true);
    Signal& tipLine_ = machine_.addSignal("TIP*", Combine::Exclusive, true);
    Signal& shiftClockLine_ = machine_.addSignal("VIA_CLK", Combine::WiredAnd, true);
    int shiftClockDriver_ = 0;
    Signal& shiftDataLine_ = machine_.addSignal("VIA_DATA", Combine::WiredAnd, true);
    int shiftDataDriver_ = 0;
    Signal& resetLine_ = machine_.addSignal("Reset*", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    Signal& nmiLine_ = machine_.addSignal("CudaNmi*", Combine::WiredAnd, true);
    int nmiDriver_ = 0, nmiSwitchDriver_ = 0;
    Signal& keyboardPowerLine_ = machine_.addSignal("PwrOn*", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    Tick keyboardReadyAt_ = 0;
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& pfwLine_ = machine_.addSignal("SHUTDOWN_ENABLE", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    PowerSupply supply_{machine_, false};
    std::unique_ptr<PowerBookPower> pmu_;
    Cpu cpu_;
    Hertz cpuClock_;
    bool heldInReset_ = true;
    Tick instructionTicks_ = 1, idleTicks_ = 1;
    unsigned fasterMultiplier_ = 1;
    unsigned clockDivider_ = 1, wantedDivider_ = 1;
    int jitChoice_ = -1;  // a developer's HAPPYMAC_PPC_JIT (0 or 1), or -1: the faster processor's
    bool blocksWanted_ = true;
    uint32_t clocksPerTimeBase_ = 1;  // a later core's, four bus clocks
    uint64_t rtcEdges_ = 0;
    // the batch running: its start in machine time and in the 601's clocks
    Tick batchStart_ = 0;
    uint64_t batchCycles_ = 0;
    bool batches_ = true;
    uint64_t horizonEdge_ = ~uint64_t(0);
    Tick horizonAt_ = 0;
    Tick nextRtcEdgeAt_ = 0;
    // edge k + 1 at ceil(k * rate / rtc), as quotient and remainder; the step per edge
    Tick rtcEdgeQuotient_ = 0;
    uint64_t rtcEdgeRemainder_ = 0, rtcStepQuotient_ = 0, rtcStepRemainder_ = 0;
    // past this many edges in one call the next is found by division
    static constexpr unsigned kRtcEdgesStepped = 64;
    Tick idleBudgetEnd_ = ~Tick(0);
    bool (*runEnds_)(void*) = nullptr;
    void* runEndsContext_ = nullptr;
};

using PowerMacBoard = PowerMacBoardOn<Ppc601>;

}  // namespace happymac
