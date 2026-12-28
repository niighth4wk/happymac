// duo_power_manager.hpp - the powerbook duo's 68hc05 power manager
// references: PowerBook Duo 210/230 Developer Note; M68HC05 Technical Book; GMFH ch. 8; Duo ROM's BORG image

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "happymac/cpu/m6805/m68hc05.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// the duo power manager: a 68hc05, its program loaded into sram
// the program is apple's; the mask rom is the emulator's (experimental)
// the map below is derived from the image:
// $0000-$003F registers, $0040-$03FF ram, cop at $0FF0, sram $8000-$FFFF
// $1C bit 7 maps the mask rom at $FE00-$FFFF, its vectors too
// ports A-C $00-$02/$04-$06, D $03, E-J $20-$2B
// $07 clock, egret's; 4.194304 MHz fast
// $0A-$0C spi; $0D timer flags, cleared by writing 0
// $0F key wake; $1D-$1E a/d; $2D-$2E charger; $38-$3B clock
// $18-$1A adb transceiver; $14-$16 trackball
// unknown registers keep writes and report them
class DuoPowerManager final : private M68hc05::Bus {
public:
    static constexpr uint16_t kRegisterTop = 0x0040;
    static constexpr uint16_t kRamTop = 0x0400;
    static constexpr uint16_t kCop = 0x0FF0;
    static constexpr uint16_t kSramBase = 0x8000;
    static constexpr size_t kSramBytes = 0x8000;
    static constexpr uint16_t kMaskRomBase = 0xFE00;
    static constexpr uint16_t kSwiVector = 0xFFFC;

    // time in fast bus cycles; a slow cycle is 256
    static constexpr uint64_t kFastHz = 4'194'304;
    static constexpr unsigned kSlowCycle = 256;
    // cop: "at least once every four seconds"
    static constexpr uint64_t kCopTimeout = 4 * kFastHz;
    // $0D bit 7: half of the 11 ms adb poll
    static constexpr uint64_t kTimerPeriod = kFastHz * 11 / 2000;
    // spread a frame's ball travel over a frame
    static constexpr uint64_t kBallFrame = kFastHz / 60;

    enum Port : unsigned { kA, kB, kC, kD, kE, kF, kG, kH, kI, kJ, kPorts };

    struct Pins {
        // pin level where the chip is not driving
        std::function<uint8_t(unsigned port)> portLevel;
        // outputs and their latch changed
        std::function<void(unsigned port, uint8_t driven, uint8_t level)> portDriven;
        std::function<bool()> irqLevel;
        // an a/d channel
        std::function<uint8_t(unsigned channel)> analog;
        // the inputs at $2C, where a program reads them
        std::function<uint8_t()> moreInputs;
        // charger control ($2D) or level ($2E) written
        std::function<void(uint8_t control, uint8_t level)> charger;
        // spi pins: sck and mosi out, miso in
        std::function<void(bool)> serialClock;
        std::function<void(bool)> serialDataOut;
        std::function<bool()> serialDataIn;
        // adb pin, open drain; true pulls low
        std::function<void(bool low)> adbPullLow;
        std::function<bool()> adbLevel;
    };

    DuoPowerManager();

    void setPins(Pins pins) { pins_ = std::move(pins); }
    // outputs with no direction bit (150's PG7, PI6)
    void addFixedOutputs(unsigned p, uint8_t mask) {
        fixedOutputs_[p] = static_cast<uint8_t>(fixedOutputs_[p] | mask);
    }

    // fit a 512-byte mask rom dump
    bool fitMaskRom(const std::vector<uint8_t>& image);
    bool maskRomFitted() const { return fittedMaskRom_.has_value(); }

    // a resident 32 KB program, as the ppc upgrade rom leaves it (experimental)
    bool loadResidentProgram(const std::vector<uint8_t>& image);
    bool residentProgram() const { return residentProgram_; }

    // reset; ram and sram keep their contents
    void reset();
    // reset pin held low, released by the on/off button
    void holdReset(bool low);

    // run on a board's clock
    void runOn(Scheduler& scheduler, Tick ticksPerFastCycle);

    // a port or irq pin changed outside
    void pinsChanged();
    // the adb line changed
    void adbLineChanged();

    // the emulator's own: run ahead between port accesses, put back by an input that changes first
    // off by default
    void setRunAhead(bool on);
    void inputChanged() { settle(); }
    unsigned long long aheadInstructions() const { return aheadInstructions_; }
    unsigned long long aheadSettles() const { return aheadSettles_; }

    // trackball counts, down positive; button $14 bit 7
    void trackballMove(int dx, int dy);
    void trackballButton(bool down) { settle(); trackballButton_ = down; }

    M68hc05& cpu() { settle(); return cpu_; }
    uint8_t peek(uint16_t a) { settle(); return read(a); }
    uint8_t latch(unsigned p) const { return latch_[p]; }
    uint8_t direction(unsigned p) const { return ddr_[p]; }
    bool fastClock() const { return (clock_ & kPllOn) && (clock_ & kBusFast); }
    unsigned long long copResets() const { return copResets_; }
    // mask rom holds the vectors ($1C bit 7)
    bool maskRomVectors() const { return (control_ & kMaskRomVectorsBit) != 0; }
    // real-time clock, seconds
    uint32_t seconds() { settle(); return seconds_; }
    void setSeconds(uint32_t s) { settle(); seconds_ = s; }
    // pram is ram $0300-$03FF ($9482, $94C9)
    static constexpr uint16_t kParameterRam = 0x0300;
    uint8_t parameterRam(unsigned i) { settle(); return ram_[kParameterRam - kRegisterTop + (i & 0xFF)]; }
    void setParameterRam(unsigned i, uint8_t v) { settle(); ram_[kParameterRam - kRegisterTop + (i & 0xFF)] = v; }

    using AccessHook = std::function<void(uint16_t address, bool write, uint8_t value, uint16_t pc)>;
    // instrument: accesses to underived registers
    void onUnknownAccess(AccessHook h) { unknownHook_ = std::move(h); }

private:
    uint8_t read(uint16_t a) override;
    void write(uint16_t a, uint8_t v) override;
    uint16_t pendingInterrupt() override;
    void acceptInterrupt(uint16_t vector) override;
    bool irqPinHigh() override {
        return pins_.irqLevel ? kept([this] { return uint8_t(pins_.irqLevel()); }) != 0 : true;
    }
    uint16_t resetVector() override { return 0xFFFE; }
    // stack from $C0, as the TB's figure 21
    uint8_t stackFloor() override { return 0xC0; }

    uint8_t readRegister(uint8_t r);
    void writeRegister(uint8_t r, uint8_t v);
    void drive(unsigned p);
    void step();
    void scheduleStep(Tick begin);
    bool copDue() const;
    uint64_t stepOnce();
    void advance(uint64_t fastCycles);
    void startTransfer();
    void transferEdge();

    // --- running ahead ---
    struct Ball { int pending = 0; uint64_t every = 0, phase = 0; };
    // what the chip's own instructions change without reaching outside
    struct Core {
        M68hc05::State cpu;
        std::array<uint8_t, kRamTop - kRegisterTop> ram{};
        std::array<uint8_t, kRegisterTop> registers{};
        uint8_t clock = 0, timers = 0, keyWake = 0, control = 0;
        uint8_t spiControl = 0, spiStatus = 0, trackballControl = 0, adbStatus = 0;
        bool spiStatusRead = false, keyFlagRead = false, irqLatched = false;
        uint32_t seconds = 0;
        uint64_t secondPhase = 0, timerPhase = 0, copPhase = 0;
        int trackballX = 0, trackballY = 0;
        Ball ballX, ballY;
    };
    void save(Core& s) const;
    void load(const Core& s);
    bool mayRunAhead() const;
    bool reachesOutsideNext();
    // whether an instruction with this operand reaches outside the chip
    static bool outside(const M68hc05::Operand& o);
    unsigned runCore(unsigned most, uint64_t lastStart, bool again, uint64_t& fastCycles);
    uint64_t untilDue() const;
    void runAhead(Tick begin);
    void settle();
    // a pin read: kept while running ahead, given again when run again
    template <class F> uint8_t kept(F read) {
        if (replaying_) return reads_[replayAt_++];
        const uint8_t v = read();
        if (recording_) reads_.push_back(v);
        return v;
    }
    // instructions per run ahead: halved by a run put back, doubled by one that stands
    static constexpr unsigned kAheadLeast = 16, kAheadMost = 4096;
    // no instruction or interrupt takes more bus cycles
    static constexpr unsigned kLongestInstruction = 16;

    // --- the adb transceiver ---
    enum class AdbPhase { Idle, Sending, CommandStop, AwaitAnswer, Receiving };
    Tick microseconds(double us) const;
    void adbWriteData(uint8_t v);
    void adbStart();
    // drive the queued steps
    void adbRunSteps();
    void adbStepsDone();
    void adbQueueBits(uint8_t byte);
    void adbAfterCommand();
    void adbFinish(uint8_t status);
    void adbPull(bool low);

    enum : uint8_t {
        kClock = 0x07, kSpiControl = 0x0A, kSpiStatus = 0x0B, kSpiData = 0x0C,
        kTimers = 0x0D, kKeyWake = 0x0F, kControl = 0x1C, kAdcResult = 0x1D,
        kAdcControl = 0x1E, kMoreInputs = 0x2C, kChargerControl = 0x2D, kChargerLevel = 0x2E, kSeconds = 0x38,
    };
    enum : uint8_t { kPllOn = 1u << 3, kBusFast = 1u << 6 };
    enum : uint8_t {
        kTimerFlag = 1u << 7, kSecondFlag = 1u << 6,
        kTimerEnable = 1u << 5, kSecondEnable = 1u << 4,
    };
    enum : uint8_t { kSpiEnable = 1u << 6, kSpiMaster = 1u << 4, kSpiDone = 1u << 7 };
    enum : uint8_t { kKeyFlag = 1u << 7, kKeyInterruptEnable = 1u << 5, kKeyLatch = 1u << 3 };
    enum : uint8_t { kAdcDone = 1u << 7, kAdcStart = 1u << 5, kAdcChannel = 0x07 };
    enum : uint8_t { kMaskRomVectorsBit = 1u << 7 };
    enum : uint8_t { kAdbControl = 0x18, kAdbStatus = 0x19, kAdbData = 0x1A };
    enum : uint8_t { kTrackball = 0x14, kTrackballX = 0x15, kTrackballY = 0x16 };
    enum : uint8_t { kTrackballButtonUp = 1u << 7 };
    enum : uint8_t {
        kAdbTxEmpty = 1u << 7, kAdbDone = 1u << 6, kAdbNoAnswer = 1u << 5,
        kAdbServiceRequest = 1u << 4, kAdbRxFull = 1u << 3, kAdbReset = 1u << 0,
        kAdbInterrupts = kAdbTxEmpty | kAdbDone | kAdbNoAnswer | kAdbRxFull,
    };
    // global reset: 3 ms (GMFH table 8-14)
    static constexpr unsigned kAdbGlobalResetUs = 3000;
    static constexpr uint16_t kVectorAdb = 0xFFF8;
    static constexpr uint16_t kVectorIrq = 0xFFFA;
    static constexpr uint16_t kVectorTimer = 0xFFF6;
    static constexpr uint16_t kVectorSecond = 0xFFF4;
    static constexpr uint16_t kVectorKey = 0xFFF0;
    // ports E-J data and direction
    static constexpr uint8_t kPortPairs = 0x20;
    // port H outputs without a direction bit
    static constexpr uint8_t kPortHFixedOutputs = 0x50;

    M68hc05 cpu_{*this};
    std::optional<std::array<uint8_t, 0x200>> fittedMaskRom_;
    bool residentProgram_ = false;
    std::array<uint8_t, kRamTop - kRegisterTop> ram_{};
    std::vector<uint8_t> sram_;
    std::array<uint8_t, kRegisterTop> registers_{};
    Pins pins_;
    std::array<uint8_t, kPorts> latch_{};
    std::array<uint8_t, kPorts> ddr_{};
    // fixed outputs by port
    std::array<uint8_t, kPorts> fixedOutputs_ = [] {
        std::array<uint8_t, kPorts> f{};
        f[kH] = kPortHFixedOutputs;
        return f;
    }();
    uint8_t clock_ = 0;
    uint8_t timers_ = 0;
    uint8_t keyWake_ = 0;
    uint8_t control_ = 0;
    uint8_t adcControl_ = 0, adcResult_ = 0;
    uint8_t spiControl_ = 0, spiStatus_ = 0, spiOut_ = 0, spiIn_ = 0;
    unsigned spiEdge_ = 0;  // 0 idle; 1-16 half bit cells
    bool spiStatusRead_ = false;
    // the next port C read clears the key flag
    bool keyFlagRead_ = false;
    uint32_t seconds_ = 0;
    uint64_t secondPhase_ = 0, timerPhase_ = 0, copPhase_ = 0;
    uint64_t owed_ = 0;  // cycles run ahead, not yet told to the timers
    unsigned long long copResets_ = 0;
    bool irqLatched_ = false;
    bool irqLevel_ = true;
    AccessHook unknownHook_;
    Scheduler* scheduler_ = nullptr;
    Tick ticksPerFastCycle_ = 0;
    bool resetHeld_ = false;
    Scheduler::Handle next_ = 0, spiEvent_ = 0;
    // what each port last drove (direction, latch), for telling a change
    std::array<uint32_t, kPorts> driven_{};
    bool runAheadOn_ = false;
    bool ahead_ = false, recording_ = false, replaying_ = false;
    Core saved_;
    Tick savedBegin_ = 0;
    unsigned aheadCount_ = 0, aheadLimit_ = kAheadMost;
    std::vector<uint8_t> reads_;
    size_t replayAt_ = 0;
    unsigned long long aheadInstructions_ = 0, aheadSettles_ = 0;

    uint8_t trackballControl_ = 0;
    int trackballX_ = 0, trackballY_ = 0;
    // ball travel waiting, and its pacing
    Ball ballX_, ballY_;
    void turnBall(Ball& ball, int& count, uint64_t fastCycles);
    bool trackballButton_ = false;

    uint8_t adbControl_ = 0, adbStatus_ = 0, adbRx_ = 0, adbTx_ = 0;
    bool adbTxFull_ = false;
    bool adbPulling_ = false;
    AdbPhase adbPhase_ = AdbPhase::Idle;
    uint8_t adbCommand_ = 0;
    std::vector<std::pair<bool, unsigned>> adbSteps_;
    size_t adbStepAt_ = 0;
    bool adbListenStarted_ = false;
    Tick adbFellAt_ = 0;
    unsigned adbBits_ = 0;
    uint8_t adbShift_ = 0;
    uint64_t adbGeneration_ = 0;
    Scheduler::Handle adbEvent_ = 0, adbTimeout_ = 0, adbResetEvent_ = 0;
};

}  // namespace happymac
