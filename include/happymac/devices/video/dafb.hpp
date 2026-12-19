// dafb.hpp - dafb, the quadra 700/900 frame buffer controller
// references: Quadra 700 Developer Note ch. 1; DAFB II specification 343S0128-A;
//             Quadra 700 ROM video driver and mode tables

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/device.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// dafb at $F9800000; registers from the rom's driver
// $000/$004 frame offset, $008 row bytes / 4
// $00C bits per clock, $010 configuration, $01C sense lines
// $100 timing reset, $104-$118 vertical interrupt
// $130/$14C totals, $300-$3F0 dot clock synthesizer
// others keep their writes
class Dafb : public Device {
public:
    explicit Dafb(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    static constexpr unsigned kBlockBytes = 0x1000;
    enum Reg : unsigned {
        kClockConfig = 0x00C, kConfig = 0x010, kSense = 0x01C,
        kReset = 0x100, kInterruptEnable = 0x104, kInterruptStatus = 0x108,
        kInterruptClear = 0x10C, kInterruptLine = 0x118,
        kHorizontalTotal = 0x130, kVerticalTotal = 0x14C,
        kClockSynthesizer = 0x300,
        kBase = 0x000, kBaseLow = 0x004, kRowWords = 0x008,
        kHorizontalActiveStart = 0x140, kHorizontalActiveEnd = 0x144,
        kVerticalActiveStart = 0x15C, kVerticalActiveEnd = 0x160,
        kClutAddress = 0x200, kClutData = 0x210, kClutConfig = 0x220,
    };
    static constexpr uint32_t kVerticalInterrupt = 1u << 2;
    // $010: interlace and convolution (DAFB II spec 6.6.1)
    static constexpr uint32_t kConfigInterlace = 1u << 2;
    static constexpr uint32_t kConfigConvolution = 1u << 3;
    bool interlaced() const { return (registers_[kConfig / 4] & kConfigInterlace) != 0; }
    bool convolved() const { return (registers_[kConfig / 4] & kConfigConvolution) != 0; }
    // synthesizer reference, 20 MHz
    static constexpr double kSynthesizerReferenceHz = 20'000'000.0;

    void attachClock(Scheduler& scheduler, const MasterClock& clock) {
        scheduler_ = &scheduler;
        clock_ = &clock;
    }
    // interrupt, active low while pending and enabled
    void attachInterrupt(Signal& line) {
        interrupt_ = &line;
        interruptDriver_ = line.addDriver();
        updateInterrupt();
    }
    // 53C96 DREQ in $024 bit 9
    void attachScsiRequest(std::function<bool()> request) { scsiRequest_ = std::move(request); }
    static constexpr unsigned kScsiControl = 0x024;
    // second 53C96's DREQ in $028 bit 9 (quadra 900)
    void attachScsiRequestExternal(std::function<bool()> request) {
        scsiRequestExternal_ = std::move(request);
    }
    static constexpr unsigned kScsiControlExternal = 0x028;
    static constexpr uint32_t kScsiRequestBit = 1u << 9;

    // the monitor's sense lines
    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }

    void reset(bool asserted) override {
        if (!asserted) return;
        registers_.fill(0);
        antelopeConfig_.fill(0);
        // sense drivers start released
        registers_[kSense / 4] = 7u;
        status_ = 0;
        ++generation_;
        updateInterrupt();
    }

    void access(BusCycle& c, Address offset) override;

    // a serial dot clock behind $300 (centris 610/650)
    struct SerialClock {
        virtual ~SerialClock() = default;
        virtual void write(unsigned offset, uint32_t value) = 0;
        virtual double frequencyHz() const = 0;
    };
    void attachSerialClock(SerialClock& clock) { serialClock_ = &clock; }

    // antelope clut/dac: $220 indexed by $200 reads 6
    void fitAntelope() { antelope_ = true; }

    // programmed dot clock, Hz
    double dotClockHz() const;
    // pixels per dafb clock, from $00C
    unsigned pixelsPerClock() const;
    // the beam's line; -1 in reset
    int currentLine() const;

    // picture: $000 x 512 in, $008 x 4 a row, clut indexed
    unsigned width() const;
    unsigned height() const;
    // depth from $220 bits 4-3; $9E is antelope's 16 bits
    static constexpr uint32_t kClutConfigDirect = 0x04;
    static constexpr uint32_t kClutConfigSixteen = 0x02;
    unsigned bitsPerPixel() const {
        const uint32_t config = antelope_ ? antelopeConfig_[0] : registers_[kClutConfig / 4];
        if (config & kClutConfigDirect) return (config & kClutConfigSixteen) ? 16u : 32u;
        return 1u << ((config >> 3) & 3u);
    }
    std::vector<uint32_t> frame(const uint8_t* vram, size_t vramBytes) const;
    uint32_t clutEntry(unsigned i) const { return clut_[i & 0xFFu]; }

    using AccessHook = std::function<void(unsigned offset, bool write, uint32_t value)>;
    void onAccess(AccessHook h) { hook_ = std::move(h); }
    uint32_t registerAt(unsigned offset) const { return registers_[(offset & (kBlockBytes - 1u)) / 4]; }
    // scan-out start: $000 x 512 + $004 x 32
    size_t frameOffset() const {
        return size_t(registers_[kBase / 4] & 0xFFFu) * 512u +
               size_t(registers_[kBaseLow / 4] & 0xFu) * 32u;
    }
    unsigned long long verticalInterrupts() const { return verticalInterrupts_; }

private:
    bool running() const;
    Tick lineTicks() const;
    unsigned fieldLines() const;
    Tick fieldTicks() const;
    size_t rowAddress(unsigned y) const;
    void restartTiming();
    void scheduleInterrupt();
    void interruptLineReached(uint64_t generation);
    void updateInterrupt();
    uint32_t readRegister(unsigned at) const;

    std::string name_;
    std::array<uint32_t, kBlockBytes / 4> registers_{};
    uint32_t status_ = 0;
    const Monitor* monitor_ = &kMonitorNone;
    std::array<uint32_t, 256> clut_{};
    unsigned clutIndex_ = 0, clutPhase_ = 0;
    Scheduler* scheduler_ = nullptr;
    const MasterClock* clock_ = nullptr;
    SerialClock* serialClock_ = nullptr;
    bool antelope_ = false;
    std::array<uint32_t, 256> antelopeConfig_{};
    Signal* interrupt_ = nullptr;
    int interruptDriver_ = 0;
    Tick timingStart_ = 0;
    uint64_t generation_ = 0;
    unsigned long long verticalInterrupts_ = 0;
    AccessHook hook_;
    std::function<bool()> scsiRequest_;
    std::function<bool()> scsiRequestExternal_;
};

}  // namespace happymac
