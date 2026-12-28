// saa7140.hpp - philips' high performance video scaler, a slave on an iic bus: a decoder's picture, cut and scaled
// references: Philips SAA7140A; SAA7140B objective specification (4 September 1996), sections 7.2 to 7.4, 8

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>

#include "happymac/devices/system/iic_register_slave.hpp"
#include "happymac/devices/video/video_input.hpp"

namespace happymac {

class Saa7140 : public IicRegisterSlave {
public:
    static constexpr uint8_t kAddressLow = 0x70 >> 1, kAddressHigh = 0x72 >> 1;  // IICSA's level
    enum Register : uint8_t {
        kInitial = 0x00, kVramPort = 0x01, kExpansionOut = 0x02, kScalerIn = 0x03, kFormat = 0x04, kBrightness = 0x05,
        kContrast = 0x06, kSaturation = 0x07, kAcross = 0x08, kPhaseAcross = 0x0B, kDown = 0x0C, kPhaseDown = 0x0F,
        kPrescale = 0x10, kLumaWeights = 0x11, kChromaWeights = 0x12, kPrefilter = 0x13, kVertical = 0x14,
        kLineWeightsA = 0x15, kLineWeightsB = 0x16, kGains = 0x17, kStepAcross = 0x18, kStepDown = 0x1A,
        kStatus = 0x20, kPorts = 0x21, kRegisters = 0x40,
    };
    static constexpr uint8_t kInvertSet = 1u << 4, kFixSet = 1u << 5;       // $00, IREGS and SREGS
    static constexpr uint8_t kVramPortOn = 1u << 7;                         // $01, VPE
    static constexpr uint8_t kFromExpansion = 0x0F;                         // $03, VSI HSI VIPSI LLCS
    static constexpr uint8_t kNoOverlap = 1u << 6;                          // $10, XACM
    static constexpr uint8_t kMirror = 1u << 7, kAccumulateLines = 1u << 6; // $14
    static constexpr uint8_t kVersion = 0x00;  // V0, the first

    Saa7140(Signal& data, Signal& clock, uint8_t address) : IicRegisterSlave(data, clock, address) { reset(); }

    // the bits that come up set (table 14, note 4)
    void reset() {
        held_.fill(0);
        held_[kInitial] = held_[kVramPort] = 0x40;  // RSEN, TTR
        for (unsigned set : {0x00u, 0x20u}) {
            held_[set | kScalerIn] = 0xC0;              // VSYP, SRIO
            held_[set | 0x0F] = held_[set | 0x10] = 0x40;  // YP6, XACM
        }
        held_[kPorts] = 0xF0;  // all four pins inputs
    }
    uint8_t held(uint8_t subaddress) const { return subaddress < kRegisters ? held_[subaddress] : 0; }

    // --- the scaled picture on the vram port ---
    // which fields go out: both, the odd or the even (table 24)
    bool passes(bool odd) const {
        const unsigned mode = held_[kVramPort] >> 2 & 3;
        return !(mode & 2) || odd == !(mode & 1);
    }
    // yuv from the decoder's port, the only format and source a board here uses
    bool sendsDecoder(bool odd) const {
        return (held_[kVramPort] & kVramPortOn) && !(at(odd, kScalerIn) & kFromExpansion) && (at(odd, kFormat) & 3) == 1;
    }
    unsigned pixels(bool odd) const {
        const unsigned taken = pair(odd, kAcross + 1, kAcross + 2, 7, 0), step = stepAcross(odd);
        return step ? std::min(taken / prescale(odd) * 1024 / step, VideoLine::kMaximum) & ~1u : 0;
    }
    unsigned lines(bool odd) const {
        const unsigned taken = pair(odd, kDown + 1, kDown + 2, 7, 0), step = pair(odd, kStepDown, kStepDown + 1, 3, 0);
        return at(odd, kVertical) & kAccumulateLines ? taken * (1024 - step) / 1024 : taken * 1024 / (1024 + step);
    }
    // a line of the output; `take` gives a line of the input, counted from the vertical sync
    void line(bool odd, unsigned number, const std::function<void(unsigned, VideoLine&)>& take, VideoLine& to) const {
        const unsigned first = pair(odd, kDown, kDown + 2, 7, 4), step = pair(odd, kStepDown, kStepDown + 1, 3, 0);
        if (at(odd, kVertical) & kAccumulateLines) return accumulated(odd, first, number, step, take, to);
        // between two lines, by 64ths (7.4.2.2); a step of 0 is every line
        const unsigned place = number * (1024 + step) + (at(odd, kPhaseDown) & 0x7F) * 16;
        const unsigned part = step ? place % 1024 / 16 : at(odd, kPhaseDown) & 0x7F;
        across(odd, first + (step ? place / 1024 : number), take, to);
        if (!part) return;
        VideoLine next;
        across(odd, first + (step ? place / 1024 : number) + 1, take, next);
        for (unsigned x = 0; x < VideoLine::kMaximum; ++x) {
            to.y[x] = uint8_t((to.y[x] * int(64 - part) + next.y[x] * int(part)) / 64);
            to.u[x] = int8_t((to.u[x] * int(64 - part) + next.u[x] * int(part)) / 64);
            to.v[x] = int8_t((to.v[x] * int(64 - part) + next.v[x] * int(part)) / 64);
        }
    }

    // --- the four port pins ---
    void setPins(uint8_t levels) { pins_ = levels & 0x0F; }  // what the board puts on them
    uint8_t ports() const {
        const uint8_t inputs = held_[kPorts] >> 4;
        return uint8_t((held_[kPorts] & ~inputs & 0x0F) | (pins_ & inputs));
    }

protected:
    uint8_t nextRead() override {
        const uint8_t r = subaddress_++;
        if (r == kStatus) return kVersion;
        if (r == kPorts) return uint8_t((held_[kPorts] & 0xF0) | ports());
        return held(r);
    }
    void byteWritten(uint8_t byte, unsigned index) override {
        if (index == 0) {
            subaddress_ = byte;
            return;
        }
        if (subaddress_ < kRegisters && subaddress_ != kStatus) held_[subaddress_] = byte;
        ++subaddress_;
    }

private:
    static constexpr double kPhases = 128;

    // --- two sets of registers, by field or fixed (tables 18, 19); set A is the odd fields' ---
    uint8_t at(bool odd, unsigned r) const {
        const bool second = ((held_[kInitial] & kFixSet) || !odd) != bool(held_[kInitial] & kInvertSet);
        return held_[r + (second ? 0x20 : 0)];
    }
    unsigned pair(bool odd, unsigned low, unsigned high, unsigned mask, unsigned shift) const {
        return at(odd, low) | (at(odd, high) >> shift & mask) << 8;
    }
    unsigned prescale(bool odd) const { return (at(odd, kPrescale) & 0x3F) + 1; }
    unsigned stepAcross(bool odd) const { return pair(odd, kStepAcross, kStepAcross + 1, 15, 0); }

    // the prefilter: 1 + z, 1 + az + zz, and 1 + z again or 1 + zz for the colours (tables 65, 66)
    static void prefilter(std::array<double, VideoLine::kMaximum>& p, unsigned n, unsigned bits, bool colour) {
        static constexpr double kMiddle[4] = {2, 15.0 / 16, 7.0 / 8, 3.0 / 4};
        const unsigned select = bits & 3;
        const double a = kMiddle[bits >> 2 & 3];
        auto pass = [&](double b, double c) {
            for (unsigned x = n; x-- > 0;)
                p[x] = (p[x] + b * p[x ? x - 1 : 0] + c * p[x > 1 ? x - 2 : 0]) / (1 + b + c);
        };
        if (select) pass(1, 0);
        if (select == 3 || (colour && select == 2)) pass(a, 1);
        if (select == 3 || (!colour && select == 2)) colour ? pass(0, 1) : pass(1, 0);
    }

    // one input line through the levels, the prescaler and the fine scaler (7.3, 7.4.1, 7.4.3)
    void across(bool odd, unsigned number, const std::function<void(unsigned, VideoLine&)>& take, VideoLine& to) const {
        VideoLine in;
        take(number, in);
        const unsigned start = pair(odd, kAcross, kAcross + 2, 7, 4), length = pair(odd, kAcross + 1, kAcross + 2, 7, 0);
        const unsigned factor = prescale(odd), taps = factor + !(at(odd, kPrescale) & kNoOverlap);
        const unsigned few = length / factor, out = pixels(odd), step = stepAcross(odd);
        const double contrast = (at(odd, kContrast) & 0x7F) / 64.0, saturation = (at(odd, kSaturation) & 0x7F) / 64.0;
        const int brightness = at(odd, kBrightness) - 128;
        const unsigned phase = at(odd, kPhaseAcross);
        // the levels' excess makes up for the prescaler's gain, so nothing is limited between them (table 1)
        auto component = [&](auto&& sample, uint8_t weights, unsigned gain, unsigned filter, bool colour, auto&& put) {
            static constexpr double kGain[8] = {1, 1.0 / 2, 1.0 / 4, 1.0 / 8, 1.0 / 2, 1.0 / 4, 1.0 / 8, 1.0 / 16};
            std::array<double, VideoLine::kMaximum> p{};
            const unsigned n = std::min(length, VideoLine::kMaximum);
            for (unsigned x = 0; x < n; ++x) p[x] = sample(start + x);
            prefilter(p, n, filter, colour);
            for (unsigned x = 0; factor > 1 && x < few; ++x) {
                double sum = 0;
                for (unsigned t = 0; t < taps; ++t) {
                    // the sequence runs in and back out, its ends always 1 (table 1); without the
                    // overlap its last pixel is left out
                    const unsigned w = std::min(t, factor - t);
                    sum += p[std::min(x * factor + t, n - 1)] * (w && weights >> w % 8 & 1 ? 2 : 1);
                }
                p[x] = sum * kGain[gain] / (factor > 32 ? 8 : factor > 16 ? 4 : factor > 8 ? 2 : 1);
            }
            for (unsigned x = 0; x < out; ++x) {
                const double place = phase & 0x80 ? x + (phase & 0x7F) / kPhases : x * double(step) / 1024 + phase / kPhases;
                const unsigned left = std::min(unsigned(place), few - 1), right = std::min(left + 1, few - 1);
                put(x, p[left] + (p[right] - p[left]) * (place - unsigned(place)));
            }
        };
        if (!out || !few) return;
        const uint8_t gains = at(odd, kGains), filters = at(odd, kPrefilter);
        const bool mirror = at(odd, kVertical) & kMirror;
        auto where = [&](unsigned x) { return mirror ? out - 1 - x : x; };
        auto input = [](unsigned x) { return std::min(x, VideoLine::kMaximum - 1); };
        component([&](unsigned x) { return (in.y[input(x)] - 128) * contrast + brightness; }, at(odd, kLumaWeights),
                  gains >> 4 & 7, filters & 15, false,
                  [&](unsigned x, double v) { to.y[where(x)] = uint8_t(std::clamp(v + 128, 0.0, 255.0)); });
        component([&](unsigned x) { return in.u[input(x)] * saturation; }, at(odd, kChromaWeights), gains >> 4 & 7,
                  filters >> 4, true, [&](unsigned x, double v) { to.u[where(x)] = int8_t(std::clamp(v, -128.0, 127.0)); });
        component([&](unsigned x) { return in.v[input(x)] * saturation; }, at(odd, kChromaWeights), gains >> 4 & 7,
                  filters >> 4, true, [&](unsigned x, double v) { to.v[where(x)] = int8_t(std::clamp(v, -128.0, 127.0)); });
    }

    // several lines weighted and added for each one out (7.4.2.1)
    void accumulated(bool odd, unsigned first, unsigned number, unsigned step,
                     const std::function<void(unsigned, VideoLine&)>& take, VideoLine& to) const {
        const unsigned count = (at(odd, kVertical) & 0x3F) + 1, from = first + number * 1024 / std::max(1024 - step, 1u);
        std::array<int, VideoLine::kMaximum> y{}, u{}, v{};
        int weights = 0;
        for (unsigned i = 0; i < count; ++i) {
            const unsigned w = std::min(i, count - 1 - i) % 8;
            const int code = (at(odd, kLineWeightsA) >> w & 1) | (at(odd, kLineWeightsB) >> w & 1) << 1;
            if (!code) continue;
            const int weight = 1 << (code - 1);
            VideoLine one;
            across(odd, from + i, take, one);
            for (unsigned x = 0; x < VideoLine::kMaximum; ++x)
                y[x] += one.y[x] * weight, u[x] += one.u[x] * weight, v[x] += one.v[x] * weight;
            weights += weight;
        }
        if (!weights) return;
        // the gain register is set to undo the weights' sum
        for (unsigned x = 0; x < VideoLine::kMaximum; ++x) {
            to.y[x] = uint8_t(y[x] / weights);
            to.u[x] = int8_t(u[x] / weights);
            to.v[x] = int8_t(v[x] / weights);
        }
    }

    std::array<uint8_t, kRegisters> held_{};
    uint8_t subaddress_ = 0, pins_ = 0x0F;
};

}  // namespace happymac
