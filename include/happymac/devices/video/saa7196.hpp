// saa7196.hpp - philips' video decoder and scaler
// references: Philips SAA7196 product specification (4 November 1996)

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "happymac/devices/video/video_input.hpp"

namespace happymac {

class Saa7196 {
public:
    // --- subaddresses (tables 16 and 29) ---
    enum Register : uint8_t {
        kLuminance = 0x06, kHue = 0x07, kChromaGain = 0x0C, kMode = 0x0D, kIoControl = 0x0E, kControl1 = 0x0F,
        kSaturation = 0x12, kContrast = 0x13, kBrightness = 0x19,
        kFormats = 0x20, kOutputPixels = 0x21, kInputPixels = 0x22, kWindowX = 0x23, kHorizontal = 0x24,
        kOutputLines = 0x25, kInputLines = 0x26, kWindowY = 0x27, kVertical = 0x28, kPolarity = 0x2B,
        kKeyVLow = 0x2C, kKeyVHigh = 0x2D, kKeyULow = 0x2E, kKeyUHigh = 0x2F, kDataPath = 0x30, kRegisters = 0x31,
    };
    static constexpr uint8_t kSVideo = 1u << 7;                                   // $06
    static constexpr uint8_t kSelectStatus1 = 1u << 1;                            // $0D
    static constexpr uint8_t kChromaInput = 1u << 2, kSwitches = 3;               // $0E
    static constexpr uint8_t kAutomaticField = 1u << 7, kSelect60Hz = 1u << 6;    // $0F
    static constexpr uint8_t kTableBypass = 1u << 7, kPortEnabled = 1u << 4;      // $20
    static constexpr uint8_t kAdaptive = 1u << 7;                                 // $28
    static constexpr uint8_t kLimited = 1u << 5, kTwosComplement = 1u << 4, kExtended = 1;  // $30
    // --- the status bytes (tables 14 and 15) ---
    static constexpr uint8_t kUnlocked = 1u << 6, kSixtyHz = 1u << 5, kAlternating = 1u << 1, kColour = 1u << 0;
    static constexpr uint8_t kOddField = 1u << 1, kPortActive = 1u << 0;

    // --- a field: lines counted from the rising edge of vs ---
    static constexpr unsigned kVsLines = 6;       // table 30: the 1st line after vs falls is start 3, plus 3
    static constexpr unsigned kFirstOffset = 3;   // both starts are 3 at the first valid sample
    static constexpr double kLineHz60 = 15734.264, kLineHz50 = 15625.0;

    void reset() {
        // power-on: the sync outputs and the port are off (7.5)
        registers_[kMode] = 0;
        registers_[kIoControl] = 0;
        registers_[kDataPath] = 0;
        registers_[kFormats] &= uint8_t(~kPortEnabled);
        inUse_ = registers_;
    }
    void write(uint8_t subaddress, uint8_t v) {
        if (subaddress >= kRegisters) return;
        registers_[subaddress] = v;
        // the decoder's own at once, the scaler's at the next vs (section 2)
        if (subaddress < kFormats) inUse_[subaddress] = v;
    }
    uint8_t registerValue(uint8_t subaddress) const { return subaddress < kRegisters ? registers_[subaddress] : 0; }

    void connect(VideoSource* source) { source_ = source; }
    VideoSource* source() const { return source_; }

    // the pll is locked only on a signal
    uint8_t status(bool oddField) const {
        if (!(registers_[kMode] & kSelectStatus1))
            return uint8_t((oddField ? kOddField : 0) | (registers_[kFormats] & kPortEnabled ? kPortActive : 0));
        return uint8_t((source_ ? kColour : kUnlocked) | (sixtyHz() ? kSixtyHz : 0) |
                       (source_ && !source_->sixtyHz() ? kAlternating : 0));
    }
    bool sixtyHz() const {
        if (!(registers_[kControl1] & kAutomaticField)) return registers_[kControl1] & kSelect60Hz;
        return !source_ || source_->sixtyHz();
    }
    double lineHz() const { return sixtyHz() ? kLineHz60 : kLineHz50; }
    unsigned linesPerField(bool odd) const { return sixtyHz() ? (odd ? 263 : 262) : (odd ? 313 : 312); }
    unsigned activePixels() const { return sixtyHz() ? 640 : 768; }
    // the first line with a picture, from the rise of vs: 22 and 23 of the standards' own count
    unsigned firstPictureLine() const { return sixtyHz() ? 18 : 22; }
    unsigned pictureLines() const { return sixtyHz() ? 240 : 288; }

    // vs fell: the scaler takes its new settings (7.4.12)
    void startField(bool odd) {
        inUse_ = registers_;
        odd_ = odd;
        lineCredit_ = 0;
        haveLine_ = false;
        const unsigned mode = inUse_[kFormats] >> 5 & 3;
        accepted_ = !(mode & 2) || (mode == 2) == odd;  // table 31
    }

    // a source line: true when the scaler sends one, its bytes as they are in memory
    bool scaleLine(unsigned line, std::vector<uint8_t>& out) {
        const auto& r = inUse_;
        const unsigned top = (r[kWindowY] | (r[kVertical] & 0x10u) << 4) + kFirstOffset;
        const unsigned source = r[kInputLines] | (r[kVertical] & 0x0Cu) << 6;
        const unsigned target = std::min(r[kOutputLines] | (r[kVertical] & 3u) << 8, source);
        if (!(r[kFormats] & kPortEnabled) || !accepted_ || line < top || line >= top + source) return false;
        decode(line);
        filterVertically(source ? double(target) / source : 1);
        lineCredit_ += target;
        if (lineCredit_ < source) return false;
        lineCredit_ -= source;
        scalePixels(out);
        return true;
    }

private:
    static int limit(int v, int low, int high) { return std::clamp(v, low, high); }

    // the decoded line through the monitor controls (tables 26 to 28)
    void decode(unsigned line) {
        const unsigned pixels = activePixels();
        const unsigned first = firstPictureLine();
        if (source_ && line >= first && line < first + pictureLines()) source_->line(odd_, line - first, pixels, line_);
        else blank(line_);
        const auto& r = inUse_;
        const int contrast = r[kContrast] & 0x7F, saturation = r[kSaturation] & 0x7F, brightness = r[kBrightness];
        const double hue = int8_t(r[kHue]) * 3.14159265358979 / 128;
        const int c = int(std::lround(std::cos(hue) * 256)), s = int(std::lround(std::sin(hue) * 256));
        for (unsigned x = 0; x < pixels; ++x) {
            line_.y[x] = uint8_t(limit((line_.y[x] - 128) * contrast / 64 + brightness, 1, 254));
            const int u = line_.u[x], v = line_.v[x];
            line_.u[x] = int8_t(limit((u * c - v * s) / 256 * saturation / 64, -127, 126));
            line_.v[x] = int8_t(limit((v * c + u * s) / 256 * saturation / 64, -127, 126));
        }
    }
    static void blank(VideoLine& l) {
        l.y.fill(16);
        l.u.fill(0);
        l.v.fill(0);
    }

    // luminance alone (7.4.2, tables 6 and 36)
    void filterVertically(double ratio) {
        unsigned filter = inUse_[kVertical] >> 5 & 3;
        if (inUse_[kVertical] & kAdaptive) filter = ratio <= 4.0 / 15 ? 3 : ratio <= 13.0 / 15 ? 2 : 0;
        const std::array<uint8_t, VideoLine::kMaximum> now = line_.y;
        if (!haveLine_) before_ = beforeThat_ = now;
        haveLine_ = true;
        for (unsigned x = 0; x < activePixels(); ++x) {
            if (filter == 1) line_.y[x] = before_[x];
            else if (filter == 2) line_.y[x] = uint8_t((now[x] + before_[x] + 1) / 2);
            else if (filter == 3) line_.y[x] = uint8_t((now[x] + 2 * before_[x] + beforeThat_[x] + 2) / 4);
        }
        beforeThat_ = before_;
        before_ = now;
    }

    struct Filter {
        unsigned taps, sum;
        uint8_t weight[9];
    };
    // the sheet gives the taps and the -6 dB points (7.4.1); these weights have both
    static const Filter& filter(unsigned hf) {
        static constexpr Filter kFilter[8] = {
            {2, 2, {1, 1}}, {3, 4, {1, 2, 1}}, {5, 5, {1, 1, 1, 1, 1}}, {9, 16, {1, 2, 2, 2, 2, 2, 2, 2, 1}},
            {1, 1, {1}}, {1, 1, {1}}, {8, 8, {1, 1, 1, 1, 1, 1, 1, 1}}, {4, 8, {1, 3, 3, 1}}};
        return kFilter[hf];
    }

    void scalePixels(std::vector<uint8_t>& out) {
        const auto& r = inUse_;
        const unsigned start = r[kWindowX] | (r[kHorizontal] & 0x10u) << 4;
        const unsigned left = start > kFirstOffset ? start - kFirstOffset : 0;
        const unsigned source = r[kInputPixels] | (r[kHorizontal] & 0x0Cu) << 6;
        const unsigned target = std::min(r[kOutputPixels] | (r[kHorizontal] & 3u) << 8, source);
        const double ratio = source ? double(target) / source : 1;
        unsigned hf = r[kHorizontal] >> 5;
        if (r[kVertical] & kAdaptive)
            hf = ratio <= 3.0 / 15 ? 3 : ratio <= 7.0 / 15 ? 2 : ratio <= 11.0 / 15 ? 7 : ratio <= 14.0 / 15 ? 0 : 4;
        const Filter& f = filter(hf);
        const int pixels = int(activePixels());
        const unsigned format = (r[kDataPath] & kExtended) << 2 | (r[kFormats] & 3u);
        out.clear();
        unsigned credit = 0, sent = 0;
        int u = 0, v = 0;
        for (unsigned i = 0; i < source && int(left + i) < pixels; ++i) {
            credit += target;
            if (credit < source) continue;
            credit -= source;
            const int at = int(left + i);
            unsigned sum = f.sum / 2;
            for (unsigned t = 0; t < f.taps; ++t)
                sum += f.weight[t] * line_.y[size_t(limit(at - int(f.taps / 2) + int(t), 0, pixels - 1))];
            // 4:2:2: a pair shares its first pixel's colour
            if (!(sent & 1) || (format & 3) == 0 || format == 6) {
                u = line_.u[size_t(at)];
                v = line_.v[size_t(at)];
            }
            pixel(out, format, int(sum / f.sum), u, v, sent++ & 1);
        }
    }

    // table 34's formats; the byte at the lowest address first
    void pixel(std::vector<uint8_t>& out, unsigned format, int y, int u, int v, bool second) const {
        const uint8_t path = inUse_[kDataPath];
        const unsigned kind = format & 3;
        if (kind == 0 || format == 6) {
            const bool key = v >= int8_t(inUse_[kKeyVLow]) && v <= int8_t(inUse_[kKeyVHigh]) &&
                             u >= int8_t(inUse_[kKeyULow]) && u <= int8_t(inUse_[kKeyUHigh]);
            // the matrix (7.4.3)
            const uint8_t red = level(y + (v * 352) / 256), green = level(y - (v * 180 + u * 88) / 256),
                          blue = level(y + (u * 444) / 256);
            if (kind == 0) {
                const unsigned p = (key ? 0x8000u : 0) | unsigned(red >> 3) << 10 | unsigned(green >> 3) << 5 | blue >> 3;
                out.push_back(uint8_t(p >> 8));
                out.push_back(uint8_t(p));
            } else {
                for (uint8_t b : {uint8_t(key ? 0xFF : 0), red, green, blue}) out.push_back(b);
            }
            return;
        }
        if (path & kLimited) y = limit(y, 16, 235);
        if (kind == 3) {
            out.push_back(uint8_t(path & kTwosComplement ? y : 255 - y));
            return;
        }
        const int c = second ? v : u;
        out.push_back(uint8_t(y));
        out.push_back(uint8_t(path & kTwosComplement ? c : c + 128));
    }
    // 1 to 254, through the gamma 1.4 tables unless bypassed (7.4.3.1)
    uint8_t level(int v) const {
        v = limit(v, 1, 254);
        if (inUse_[kFormats] & kTableBypass) return uint8_t(v);
        static const std::array<uint8_t, 256> table = [] {
            std::array<uint8_t, 256> t{};
            for (unsigned i = 0; i < 256; ++i) t[i] = uint8_t(std::lround(255 * std::pow(i / 255.0, 1.4)));
            return t;
        }();
        return table[size_t(v)];
    }

    std::array<uint8_t, kRegisters> registers_{}, inUse_{};
    VideoSource* source_ = nullptr;
    VideoLine line_;
    std::array<uint8_t, VideoLine::kMaximum> before_{}, beforeThat_{};
    unsigned lineCredit_ = 0;
    bool odd_ = false, accepted_ = true, haveLine_ = false;
};

}  // namespace happymac
