// wd90c26.hpp - the western digital wd90c26a vga lcd controller
// references: WD90C26A Low Power VGA LCD Controller (WD 7131192, July 1992); WD90C26 (June 1992); PowerBook 165c/180c Developer Notes

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "happymac/machines/machine.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// the wd90c26a at its host pins, behind pangola
// registers and locks, reset and wake-up, memory, crtc timing
// scan-out of the 256-colour packed mode only
class Wd90c26 {
public:
    // 512 KB in four planes (table 5-17)
    static constexpr size_t kVideoRamBytes = 512u * 1024u;
    static constexpr size_t kPlaneBytes = kVideoRamBytes / 4u;
    // VCLK0: the typical 25.175 MHz
    static constexpr Hertz kTypicalVclk0 = 25'175'000;
    static constexpr Hertz kTypicalVclk1 = 28'322'000;

    // cnf: configuration pulls latched at reset (6.6)
    Wd90c26(Machine& machine, uint16_t cnf, Hertz vclk0 = kTypicalVclk0,
            Hertz vclk1 = kTypicalVclk1);

    // reset held: nothing; released: asleep until woken
    void setReset(bool asserted);
    bool inReset() const { return reset_; }

    uint8_t readPort(uint16_t port);
    void writePort(uint16_t port, uint8_t value);
    // a host memory cycle; false if not decoded
    bool readMemory(uint32_t hostAddress, uint8_t& value);
    bool writeMemory(uint32_t hostAddress, uint8_t value);

    // the picture; width 0 when nothing is scanned out
    const uint32_t* frame() const { render(); return frame_.data(); }
    unsigned frameWidth() const { render(); return frameWidth_; }
    unsigned frameHeight() const { render(); return frameHeight_; }
    // frames since reset
    unsigned long long frameCount() const;

    // instruments and tests
    uint8_t crtc(unsigned index) const { return crtc_[index & 0x3Fu]; }
    uint8_t graphics(unsigned index) const { return gr_[index & 0x1Fu]; }
    uint8_t sequencer(unsigned index) const { return seq_[index & 0x1Fu]; }
    uint8_t attribute(unsigned index) const { return attr_[index & 0x1Fu]; }
    const uint8_t* dacEntry(unsigned index) const { return dac_[index & 0xFFu].data(); }
    uint8_t plane(unsigned p, size_t offset) const { return vram_[(p & 3u) * kPlaneBytes + offset % kPlaneBytes]; }
    bool awake() const { return awake_; }

private:
    bool responding() const { return !reset_ && awake_ && ioEnabled_; }
    bool colourEmulation() const { return (misc_ & 0x01u) != 0; }

    // register groups and locks
    uint8_t readCrtc(unsigned index) const;
    void writeCrtc(unsigned index, uint8_t value);
    uint8_t readGraphics(unsigned index) const;
    void writeGraphics(unsigned index, uint8_t value);
    uint8_t readSequencer(unsigned index) const;
    void writeSequencer(unsigned index, uint8_t value);

    // memory
    bool decode(uint32_t hostAddress, uint32_t& sa) const;
    uint32_t memoryAddress(uint32_t sa) const;
    uint32_t displayAddress(uint32_t ca) const;
    unsigned organisation() const;
    unsigned addressing() const;

    // timing
    Tick framePeriod() const;
    uint64_t dotsPerLine() const;
    unsigned linesPerFrame() const;
    unsigned verticalDisplayEnd() const;
    unsigned verticalRetraceStart() const;
    unsigned horizontalDisplayEnd() const;
    Hertz dotClock() const;
    uint8_t inputStatus1();

    void render() const;
    void resetRegisters();

    Machine& machine_;
    const uint16_t cnfPins_;
    const Hertz vclk0_, vclk1_;
    uint16_t cnf_ = 0;
    bool reset_ = true;
    bool awake_ = false;
    bool setupMode_ = false;
    bool ioEnabled_ = false;

    uint8_t misc_ = 0;
    uint8_t featureControl_ = 0;
    uint8_t seqIndex_ = 0, crtcIndex_ = 0, grIndex_ = 0, attrIndex_ = 0;
    bool attrFlipFlop_ = false;
    std::array<uint8_t, 0x20> seq_{};
    std::array<uint8_t, 0x40> crtc_{};
    std::array<uint8_t, 0x20> gr_{};
    std::array<uint8_t, 0x20> attr_{};
    std::array<std::array<uint8_t, 3>, 256> dac_{};
    uint8_t dacMask_ = 0xFF;
    uint8_t dacWriteIndex_ = 0, dacReadIndex_ = 0, dacComponent_ = 0;
    bool dacReading_ = false;
    std::array<uint8_t, 4> latch_{};
    std::vector<uint8_t> vram_;
    // when the frame count began (reset)
    Tick epoch_ = 0;

    mutable std::vector<uint32_t> frame_;
    mutable unsigned frameWidth_ = 0, frameHeight_ = 0;
    mutable bool rendered_ = false;
    mutable unsigned long long renderedFrame_ = 0;
    mutable Tick renderedEpoch_ = 0;
};

}  // namespace happymac
