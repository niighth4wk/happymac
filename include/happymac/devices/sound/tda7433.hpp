// tda7433.hpp - the tone control chip between a sound codec and its amplifiers
// references: SGS-Thomson TDA7433 data sheet (1999); Wings ERS (February 1997), "Tone Control"

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "happymac/devices/system/iic_register_slave.hpp"

namespace happymac {

// written over iic: a subaddress, then data; it has nothing to read
class Tda7433 : public IicRegisterSlave {
public:
    static constexpr uint8_t kAddress = 0x8A >> 1;
    // --- the subaddresses, and the autoincrement bit above them ---
    enum Function : unsigned { kInput, kVolume, kTone, kLeftFront, kLeftRear, kRightFront, kRightRear, kFunctions };
    static constexpr uint8_t kFunctionBits = 0x0F, kAutoIncrement = 0x10;
    // --- the data bytes ---
    static constexpr uint8_t kInputBits = 0b111;
    static constexpr uint8_t kSymmetricalCut = 1u << 3, kStandardBass = 1u << 4;  // in the input selector
    static constexpr uint8_t kSpeakerMute = 1u << 5, kSpeakerSteps = 0x1F, kVolumeBits = 0x7F;
    static constexpr int kVolumeZero = 32;  // 0 dB; a step down is 1 dB

    Tda7433(Signal& data, Signal& clock) : IicRegisterSlave(data, clock, kAddress) {}

    uint8_t function(unsigned n) const { return functions_[n % kFunctions]; }

    // one output's gain from an input, tone aside
    double gain(uint8_t input, Function speaker) const {
        const uint8_t s = functions_[speaker];
        if ((functions_[kInput] & kInputBits) != input || (s & kSpeakerMute)) return 0;
        const double decibels = kVolumeZero - int(functions_[kVolume] & kVolumeBits) - attenuation(s & kSpeakerSteps);
        return std::pow(10.0, decibels / 20.0);
    }
    // 1 dB a step to -24, then wider
    static double attenuation(unsigned step) {
        constexpr double kWide[] = {25.5, 27, 28.5, 30, 32, 34.5, 37.5};
        return step <= 24 ? double(step) : kWide[std::min(step, 31u) - 25];
    }

    // --- bass and treble: decibels from the tone byte ---
    int treble() const { return toneStep(functions_[kTone] & 0x0F); }
    // the extended range moves the two outermost steps each way out by 4 dB
    int bass() const {
        const unsigned nibble = functions_[kTone] >> 4;
        if (!(functions_[kInput] & kStandardBass) && (nibble & 0b110) == 0)
            return (nibble & 0b1000 ? 1 : -1) * (nibble & 1 ? 18 : 16);
        return toneStep(nibble);
    }

    struct Stereo { double left = 0, right = 0; };
    // one frame through the tone stages; the levels are gain()'s
    Stereo filter(Stereo in, double framesPerSecond) {
        if ((bass() == 0 && treble() == 0) || framesPerSecond <= 0) {
            channel_ = {};
            return in;
        }
        if (functions_[kTone] != madeFor_ || (functions_[kInput] & kStandardBass) != madeRange_ || framesPerSecond != madeRate_)
            design(framesPerSecond);
        return {channel_[0].run(bassStage_, trebleStage_, in.left), channel_[1].run(bassStage_, trebleStage_, in.right)};
    }

protected:
    void byteWritten(uint8_t byte, unsigned index) override {
        if (index == 0) {
            subaddress_ = byte;
            return;
        }
        const unsigned at = (subaddress_ & kFunctionBits) + ((subaddress_ & kAutoIncrement) ? index - 1 : 0);
        if (at < kFunctions) functions_[at] = byte;
    }

private:
    // --- the data sheet's application circuit, with the chip's own resistors ---
    static constexpr double kBassFeedback = 65e3, kBassResistor = 4.7e3, kBassCapacitor = 100e-9,
                            kTrebleResistor = 50e3, kTrebleCapacitor = 2.7e-9;
    // 0 to 7 cut, 14 dB down to none; 15 to 8 boost
    static int toneStep(unsigned nibble) { return nibble < 8 ? 2 * int(nibble) - 14 : 30 - 2 * int(nibble); }

    struct Stage { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    static Stage normal(std::array<double, 3> over, std::array<double, 3> under, bool cut) {
        if (cut) std::swap(over, under);  // a cut is the boost's mirror
        return {over[0] / under[0], over[1] / under[0], over[2] / under[0], under[1] / under[0], under[2] / under[0]};
    }
    void design(double rate) {
        madeFor_ = functions_[kTone];
        madeRange_ = functions_[kInput] & kStandardBass;
        madeRate_ = rate;
        // bass: the T network's resonance in the feedback, 91 Hz
        const double resistance = std::sqrt(kBassFeedback * kBassResistor), q = resistance / (2 * kBassResistor);
        const double k = 1 / std::tan(1 / (resistance * kBassCapacitor) / rate / 2);
        const double lift = std::pow(10.0, std::abs(bass()) / 20.0);
        auto resonance = [&](double at) {
            return std::array<double, 3>{k * k + k * at / q + 1, 2 * (1 - k * k), k * k - k * at / q + 1};
        };
        bassStage_ = normal(resonance(lift), resonance(1), bass() < 0);
        // treble: a shelf from 1.2 kHz
        const double c = 2 * kTrebleResistor * kTrebleCapacitor * rate, top = std::pow(10.0, std::abs(treble()) / 20.0);
        trebleStage_ = normal({1 + top * c, 1 - top * c, 0}, {1 + c, 1 - c, 0}, treble() < 0);
    }
    struct Channel {
        double bass1 = 0, bass2 = 0, treble1 = 0;
        double run(const Stage& b, const Stage& t, double x) {
            const double y = b.b0 * x + bass1;
            bass1 = b.b1 * x - b.a1 * y + bass2;
            bass2 = b.b2 * x - b.a2 * y;
            const double z = t.b0 * y + treble1;
            treble1 = t.b1 * y - t.a1 * z;
            return z;
        }
    };
    Stage bassStage_, trebleStage_;
    std::array<Channel, 2> channel_;
    uint8_t madeFor_ = 0, madeRange_ = 0;
    double madeRate_ = 0;

    uint8_t subaddress_ = 0;
    // the data sheet gives no power-on values: muted until written
    uint8_t functions_[kFunctions] = {0, kVolumeZero, 0x77, kSpeakerMute, kSpeakerMute, kSpeakerMute, kSpeakerMute};
};

}  // namespace happymac
