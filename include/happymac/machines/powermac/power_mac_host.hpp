// power_mac_host.hpp - what the power macintoshes share behind MachineHost
// references: none; the machines' own headers name their sources

#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "happymac/machines/machine_host.hpp"
#include "happymac/machines/powermac/power_mac_board.hpp"

namespace happymac {

// any powerpc machine, outside the 68k adapter
class PowerPcHost : public MachineHost {
public:
    virtual PpcProcessor& ppc() = 0;
    virtual AdbWire& adbWire() = 0;
    virtual AdbMouse& adbMouse() = 0;
    // off: one instruction at a time, to compare against
    virtual void setInstructionBatches(bool on) = 0;

    uint32_t processorPc() override { return ppc().pc(); }
    ClassicVideo* video() override { return nullptr; }
    ClassicSound* sound() override { return nullptr; }
    // the adb bus, as cuda's pin drives it (instruments)
    unsigned adbCommands() override { return unsigned(adbWire().commands()); }
    unsigned adbLastCommand() override { return adbWire().lastCommand(); }
    const unsigned* adbHistogram() override { return adbWire().commandHistogram(); }
    bool mouseTravel(int& x, int& y, unsigned long long& reports) override {
        x = adbMouse().pendingX();
        y = adbMouse().pendingY();
        reports = adbMouse().reportsSent();
        return true;
    }
    // the clock is cuda's
    RealTimeClock* clockChip() override { return nullptr; }
    bool hasBatteryController() override { return true; }
    bool hasPowerKey() override { return true; }

    bool peekLogical(uint32_t address, unsigned bytes, uint32_t& value) override {
        uint32_t physical = 0;
        // the system's own mapping, even while the processor runs untranslated
        // (before the system maps it, as the processor sees it now)
        if (!ppc().lookUp(address, physical, true) && !ppc().lookUp(address, physical)) return false;
        BusData d = 0;
        if (!machine().inspect(physical, bytes, d)) return false;
        // what the processor sees: its cache's copy over memory
        uint8_t b[4];
        for (unsigned i = 0; i < bytes && i < 4; ++i) b[i] = uint8_t(d >> (8 * (bytes - 1 - i)));
        ppc().overlayCache(physical, bytes < 4 ? bytes : 4, b);
        value = 0;
        for (unsigned i = 0; i < bytes && i < 4; ++i) value = value << 8 | b[i];
        return true;
    }

    // instructions a run between looks at the caller; a frame's end stops one early. a short
    // run would split translated blocks and cap an idle look's repeats at what is left of it
    static constexpr uint64_t kInstructionsPerLook = 1u << 20;

protected:
    // a board's processor at its own rate, or the experimental faster one at the pace's multiplier
    template <class Board>
    unsigned long long runBoard(Board& board, ProcessorPace& pace, Tick until, AfterStep afterStep, void* context) {
        Scheduler& s = board.machine().scheduler();
        // the screen's frames: the display card's when it is the screen, since the
        // built-in video with no monitor has none
        const unsigned long long startFrame = frameCount();
        // the experimental faster processor follows the pace's multiplier
        board.setFasterProcessor(pace.multiplier());
        unsigned long long steps = 0;
        // no look is longer than a quarter of a frame, asleep or held in reset too
        const Tick idleLook = board.machine().clock().masterRate() / 250;
        struct Frame {
            PowerPcHost* host;
            unsigned long long start;
        } frame{this, startFrame};
        board.endRunWhen([](void* f) {
            return static_cast<Frame*>(f)->host->frameCount() != static_cast<Frame*>(f)->start;
        }, &frame);
        while (s.now() < until && frameCount() == startFrame) {
            if (processorHalted()) break;
            board.setIdleBudget(std::min(until, s.now() + idleLook));
            const uint64_t ran = board.run(kInstructionsPerLook);
            steps += ran;
            if (afterStep(context, board.supplyOn())) break;
            if (ran == 0 && s.now() >= until) break;
        }
        board.endRunWhen(nullptr, nullptr);
        return steps;
    }
};

// a machine on the shared board
template <class Cpu>
class PowerMacHostOn : public PowerPcHost {
public:
    virtual PowerMacBoardOn<Cpu>& board() = 0;
    PpcProcessor& ppc() override { return board().cpu(); }
    AdbWire& adbWire() override { return board().adbWire(); }
    AdbMouse& adbMouse() override { return board().adbMouse(); }
    void setInstructionBatches(bool on) override { board().setInstructionBatches(on); }

    Machine& machine() override { return board().machine(); }
    bool processorHalted() override {
        return board().stopped() || board().cpu().state() != PpcProcessor::State::Running;
    }
    void setTranslatedBlocks(bool on) override { board().setTranslatedBlocks(on); }
    void setEstimatedTiming(bool on) override { board().setEstimatedTiming(on); }
    Egret* egretChip() override { return &board().cuda(); }
    std::string stopReason() override {
        if (board().stopped()) return board().stopReason();
        if (board().cpu().state() == PpcProcessor::State::Checkstop) return "the processor's checkstop";
        if (board().cpu().state() == PpcProcessor::State::NotBuilt) return "an instruction that is not built";
        if (board().cpu().state() == PpcProcessor::State::DebugStop) return "a stop the processor's debug mode asked for";
        return {};
    }

    unsigned long long runFrame(ProcessorPace& pace, Tick, Tick until, AfterStep afterStep,
                                void* context) override {
        return runBoard(board(), pace, until, afterStep, context);
    }

    // the speaker: awacs's output c
    void onCodecSample(std::function<void(int16_t, int16_t)> sink) override {
        board().onSpeakerFrame(std::move(sink));
    }
    bool attachCdAudio(const ScsiCdRom& drive) override {
        board().attachCdAudio([&drive](Tick from, Tick to) {
            const ScsiCdRom::AudioFrame f = drive.audioOutput(from, to);
            return Awacs::Analog{f.left, f.right};
        });
        return true;
    }
    bool plugSoundInput(std::function<double()> level) override {
        board().plugSoundInput(std::move(level));
        return true;
    }
    Via* secondVia() override { return nullptr; }
    uint8_t batteryParameterRam(unsigned i) override { return board().cuda().parameterRam(i); }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        board().restoreBattery(seconds, pram);
    }

    void setEthernetAddress(const std::array<uint8_t, 6>& address) override {
        board().setStationAddress(address);
    }

    void powerOn() override { board().powerOn(); }
    bool supplyOn() override { return board().supplyOn(); }
    void powerKey(bool down) override { board().powerKey(down); }
    std::vector<std::string> frontPanelButtons() override { return {"Interrupt Button (rear panel)"}; }
    void frontPanelButton(unsigned i, bool down) override {
        if (i == 0) board().interruptSwitch(down);
    }

    void key(uint8_t transitionCode, bool down) override { board().key(transitionCode, down); }
    void moveMouse(int dx, int dy) override { board().moveMouse(dx, dy); }
    void setMouseButton(bool down) override { board().setMouseButton(down); }
};

using PowerMacHost = PowerMacHostOn<Ppc601>;

}  // namespace happymac
