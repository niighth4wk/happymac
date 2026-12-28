// saa7110.hpp - philips' one-chip video decoder front end, a slave on an iic bus
// references: Philips SAA7110; SAA7110A product specification (18 October 1995), sections 9, 16

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "happymac/devices/system/iic_register_slave.hpp"
#include "happymac/devices/video/video_input.hpp"

namespace happymac {

class Saa7110 : public IicRegisterSlave {
public:
    static constexpr uint8_t kAddress = 0x9C >> 1;  // SA low
    enum Register : uint8_t {
        kLuminance = 0x06, kHue = 0x07, kStandard = 0x0D, kMisc1 = 0x0E, kMisc2 = 0x0F,
        kSaturation = 0x12, kContrast = 0x13, kBrightness = 0x19, kAnalog1 = 0x20, kMixer3 = 0x31, kRegisters = 0x35,
    };
    // --- bits ---
    static constexpr uint8_t kSelectStatus1 = 1u << 1;                          // $0D, SSTB
    static constexpr uint8_t kDataOn = 1u << 3, kSyncsOn = 1u << 4;             // $0E, OEYC and OEHV
    static constexpr uint8_t kAutomaticField = 1u << 7, kSelect60Hz = 1u << 6;  // $0F
    static constexpr uint8_t kUnlocked = 1u << 6, kSixtyHz = 1u << 5, kColour = 1u << 0;
    static constexpr uint8_t kVersion = 1;  // the SAA7110A V1 (16.2)
    // the settings that give ccir levels (tables 30 and 36)
    static constexpr int kCcirContrast = 70, kCcirBrightness = 139;

    Saa7110(Signal& data, Signal& clock) : IicRegisterSlave(data, clock, kAddress) { reset(); }

    // power-on: the outputs float until written (table 8)
    void reset() {
        held_[kStandard] = 0x7D;
        held_[kMisc1] = 0;
        held_[kMixer3] = 0;
    }
    uint8_t held(uint8_t subaddress) const { return subaddress < kRegisters ? held_[subaddress] : 0; }

    void connect(VideoSource* source) { source_ = source; }
    VideoSource* source() const { return source_; }
    bool sending() const { return (held_[kMisc1] & (kDataOn | kSyncsOn)) == (kDataOn | kSyncsOn); }

    // the pll is locked only on a signal
    uint8_t status() const {
        if (!(held_[kStandard] & kSelectStatus1)) return kVersion;
        return uint8_t((source_ ? kColour : kUnlocked) | (sixtyHz() ? kSixtyHz : 0));
    }
    bool sixtyHz() const {
        if (!(held_[kMisc2] & kAutomaticField)) return held_[kMisc2] & kSelect60Hz;
        return !source_ || source_->sixtyHz();
    }
    unsigned activePixels() const { return sixtyHz() ? 640 : 768; }
    unsigned pictureLines() const { return sixtyHz() ? 240 : 288; }

    // a picture line through the monitor controls (section 9.8)
    void line(bool odd, unsigned number, VideoLine& to) const {
        const unsigned pixels = activePixels();
        if (!source_ || number >= pictureLines()) {
            to.y.fill(16);
            to.u.fill(0);
            to.v.fill(0);
            return;
        }
        source_->line(odd, number, pixels, to);
        const int contrast = int8_t(held_[kContrast]), saturation = int8_t(held_[kSaturation]);
        const int brightness = held_[kBrightness];
        const double hue = int8_t(held_[kHue]) * 3.14159265358979 / 128;
        const int c = int(std::lround(std::cos(hue) * 256)), s = int(std::lround(std::sin(hue) * 256));
        for (unsigned x = 0; x < pixels; ++x) {
            to.y[x] = uint8_t(limit((to.y[x] - kCcirBrightness) * contrast / kCcirContrast + brightness, 1, 254));
            const int u = to.u[x], v = to.v[x];
            to.u[x] = int8_t(limit((u * c - v * s) / 256 * saturation / 64, -127, 126));
            to.v[x] = int8_t(limit((v * c + u * s) / 256 * saturation / 64, -127, 126));
        }
    }

protected:
    uint8_t nextRead() override { return status(); }
    // the subaddress counts up with each byte (section 16.1)
    void byteWritten(uint8_t byte, unsigned index) override {
        if (index == 0) {
            subaddress_ = byte;
            return;
        }
        if (subaddress_ < kRegisters) held_[subaddress_] = byte;
        ++subaddress_;
    }

private:
    static int limit(int v, int low, int high) { return std::clamp(v, low, high); }

    std::array<uint8_t, kRegisters> held_{};
    uint8_t subaddress_ = 0;
    VideoSource* source_ = nullptr;
};

}  // namespace happymac
