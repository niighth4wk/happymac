// rgb514.hpp - ibm's rgb514 palette dac: palette, dot clock and cursor
// references: IBM RGB514 High Performance Palette DAC data sheet (20 July 1994) ch. 2-5, 10

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

namespace happymac {

class Rgb514 {
public:
    // --- direct registers, by RS[2:0] ---
    enum Port : unsigned {
        kPaletteWrite = 0, kPaletteData = 1, kPixelMask = 2, kPaletteRead = 3,
        kIndexLow = 4, kIndexHigh = 5, kIndexData = 6, kIndexControl = 7,
    };
    // --- indexed registers (table 13) ---
    enum Index : unsigned {
        kRevision = 0x00, kIdentity = 0x01, kClockControl = 0x02, kSyncControl = 0x03, kPower = 0x05,
        kDacOperation = 0x06, kPaletteControl = 0x07, kPixelFormat = 0x0A, k8Bit = 0x0B, k16Bit = 0x0C,
        k24Bit = 0x0D, k32Bit = 0x0E, kPllControl1 = 0x10, kPllControl2 = 0x11, kPllReference = 0x14,
        kPllTable = 0x20, kCursorControl = 0x30, kCursorX = 0x31, kCursorY = 0x33, kHotSpotX = 0x35,
        kHotSpotY = 0x36, kCursorColours = 0x40, kMisc1 = 0x70, kMisc2 = 0x71, kMisc3 = 0x72, kDacSense = 0x82,
    };
    static constexpr unsigned kCursorArray = 0x100, kCursorBytes = 0x400, kIndices = 0x800;
    static constexpr uint8_t kIdentityValue = 0x01, kPllEnabled = 0x01, kDacOff = 0x01, kClocksOff = 0x02;
    static constexpr uint8_t kPixelPort = 0x01, kEightBitColour = 0x04, kBlanked = 0x10;

    using NotBuilt = std::function<void(const std::string&)>;
    void onNotBuilt(NotBuilt f) { notBuilt_ = std::move(f); }
    void setReference(double hz) { referenceHz_ = hz; }

    void reset() {
        index_.fill(0);
        index_[kIdentity] = kIdentityValue;
        at_ = 0;
        address_ = 0;
        component_ = 0;
        reading_ = increment_ = false;
        mask_ = 0xFF;
        armed_ = false;
        wantedX_ = wantedY_ = shownX_ = shownY_ = 0;
        shownControl_ = 0;
    }

    uint8_t read(unsigned port) {
        switch (port & 7) {
            case kPaletteWrite: return address_;
            case kPaletteData: {
                const uint8_t v = uint8_t(palette_[address_] >> (16 - 8 * component_));
                nextComponent();
                return index_[kMisc2] & kEightBitColour ? v : uint8_t(v >> 2);
            }
            case kPixelMask: return mask_;
            // the access state, or the address (miscellaneous control 1 bit 5)
            case kPaletteRead: return index_[kMisc1] & 0x20 ? uint8_t(reading_ ? 3 : 0) : address_;
            case kIndexLow: return uint8_t(at_);
            case kIndexHigh: return uint8_t(at_ >> 8);
            case kIndexControl: return increment_;
            default: {
                const uint8_t v = readIndex(at_);
                advance();
                return v;
            }
        }
    }

    // true when the dot clock may have moved
    bool write(unsigned port, uint8_t v) {
        switch (port & 7) {
            case kPaletteWrite:
            case kPaletteRead:
                address_ = v;
                component_ = 0;
                reading_ = (port & 7) == kPaletteRead;
                return false;
            case kPaletteData: {
                if (!(index_[kMisc2] & kEightBitColour)) v = uint8_t(v << 2);
                const unsigned shift = 16 - 8 * component_;
                palette_[address_] = (palette_[address_] & ~(0xFFu << shift)) | uint32_t(v) << shift;
                nextComponent();
                return false;
            }
            case kPixelMask: mask_ = v; return false;
            case kIndexLow: at_ = (at_ & 0x700) | v; return false;
            case kIndexHigh: at_ = (at_ & 0xFF) | unsigned(v & 7) << 8; return false;
            case kIndexControl: increment_ = v & 1; return false;
            default: {
                const bool moved = writeIndex(at_, v);
                advance();
                return moved;
            }
        }
    }

    // --- the dot clock; select: the FS pins (tables 3, 4) ---
    double pixelClockHz(unsigned select) const {
        switch (index_[kMisc2] >> 6) {
            case 1: break;
            case 2: return referenceHz_;
            default: return 0;  // the load clock, which the vga port runs on
        }
        // off, the pll drifts at its lowest frequency (2.5)
        if (!(index_[kClockControl] & kPllEnabled) || (index_[kPower] & kClocksOff)) return 0;
        const unsigned mode = index_[kPllControl1] & 7;
        const unsigned fs = mode >= 2 ? index_[kPllControl2] : select;
        unsigned f, n;
        if (mode == 0 || mode == 2) {
            f = index_[kPllTable + (fs & 15)];
            n = index_[kPllReference] & 0x1F;
        } else if (mode == 1 || mode == 3) {
            f = index_[kPllTable + 2 * (fs & 7)];
            n = index_[kPllTable + 2 * (fs & 7) + 1] & 0x1F;
        } else {
            return 0;
        }
        if (n == 0) return 0;
        const double vco = referenceHz_ * ((f & 0x3F) + 65) / n;
        static constexpr double kScale[4] = {1.0 / 8, 1.0 / 4, 1.0 / 2, 1.0};
        return vco * kScale[f >> 6];
    }

    // --- the picture ---
    // bits in the frame buffer for a pixel; 0 with no pixel port
    unsigned bitsPerPixel() const {
        if (!(index_[kMisc2] & kPixelPort)) return 0;
        switch (index_[kPixelFormat] & 7) {
            case 2: return 4;
            case 3: return 8;
            case 4: return 16;
            case 5: return 24;
            case 6: return 32;
            default: return 0;
        }
    }
    bool dark() const { return (index_[kPower] & (kDacOff | kClocksOff)) || (index_[kMisc2] & kBlanked); }

    // a line of the vram's bytes to colours, the cursor over them
    void line(const uint8_t* p, unsigned y, unsigned width, uint32_t* out) const {
        switch (bitsPerPixel()) {
            case 4: {
                const bool lowFirst = index_[kMisc3] & 2;
                const unsigned base = (index_[kPaletteControl] & 15) << 4;
                for (unsigned x = 0; x < width; ++x) {
                    const unsigned v = ((x & 1) != 0) == lowFirst ? p[x >> 1] >> 4 : p[x >> 1] & 15;
                    out[x] = looked(uint8_t(base | v), uint8_t(base | v), uint8_t(base | v), 0xF0);
                }
                break;
            }
            case 8:
                for (unsigned x = 0; x < width; ++x) {
                    const uint8_t v = p[x];
                    out[x] = index_[k8Bit] & 1 ? v * 0x010101u : looked(v, v, v);
                }
                break;
            case 16:
                for (unsigned x = 0; x < width; ++x) out[x] = pixel16(unsigned(p[2 * x] | p[2 * x + 1] << 8));
                break;
            case 24:
                for (unsigned x = 0; x < width; ++x, p += 3) {
                    const uint32_t v = ordered(uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]);
                    out[x] = index_[k24Bit] & 1 ? v : looked(uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v));
                }
                break;
            case 32:
                for (unsigned x = 0; x < width; ++x, p += 4) {
                    const uint32_t v = ordered(uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]);
                    const unsigned mode = index_[k32Bit] & 3;
                    const bool flag = (p[3] & 1) != ((index_[k32Bit] >> 2) & 1);
                    out[x] = mode == 3 || (mode == 1 && flag)
                                 ? v
                                 : looked(uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v));
                }
                break;
            default: std::fill_n(out, width, 0u); break;
        }
        cursorLine(y, width, out);
    }

    // the cursor's position and control are sampled here (5.7)
    void verticalBlanking() {
        shownControl_ = index_[kCursorControl];
        if (!armed_) return;
        armed_ = false;
        shownX_ = wantedX_;
        shownY_ = wantedY_;
    }

    uint8_t indexed(unsigned i) const { return i < kIndices ? index_[i] : 0; }

private:
    void nextComponent() {
        if (++component_ < 3) return;
        component_ = 0;
        ++address_;
    }
    void advance() {
        if (increment_) at_ = (at_ + 1) & (kIndices - 1);
    }

    static int signedPosition(uint8_t low, uint8_t high) {
        return int(int16_t(uint16_t((high & 0x80 ? 0xF0 : 0) | (high & 0x0F)) << 8 | low));
    }

    uint8_t readIndex(unsigned i) {
        if (i == kDacSense && notBuilt_) notBuilt_("the RGB514's DAC comparators");
        if (i >= kCursorX && i < kHotSpotX) {
            const bool actual = index_[kCursorControl] & 0x10;
            const int x = actual ? shownX_ : wantedOrWritten(kCursorX), y = actual ? shownY_ : wantedOrWritten(kCursorY);
            const int v = i < kCursorY ? x : y;
            return uint8_t((i - kCursorX) & 1 ? v >> 8 : v);
        }
        return index_[i];
    }
    int wantedOrWritten(unsigned i) const { return signedPosition(index_[i], index_[i + 1]); }

    bool writeIndex(unsigned i, uint8_t v) {
        if (i == kRevision || i == kIdentity || i == kDacSense) return false;
        const bool moved = index_[i] != v &&
                           (i == kClockControl || i == kPower || i == kMisc2 ||
                            (i >= kPllControl1 && i < kPllTable + 16));
        index_[i] = v;
        if (i >= kCursorX && i < kHotSpotX) {
            if (index_[kCursorControl] & 0x08) {
                shownX_ = wantedOrWritten(kCursorX);
                shownY_ = wantedOrWritten(kCursorY);
            } else if (i == kCursorY + 1) {
                wantedX_ = wantedOrWritten(kCursorX);
                wantedY_ = wantedOrWritten(kCursorY);
                armed_ = true;
            }
        }
        if (i == kMisc1 && (v & 0xC0) && notBuilt_) notBuilt_("the RGB514's signature and VRAM masks");
        if (i == kMisc2 && (v & 0x20) && notBuilt_) notBuilt_("the RGB514's interlaced mode");
        if (i == kDacOperation && (v & 0x04) && notBuilt_) notBuilt_("the RGB514's green-only output");
        return moved;
    }

    // miscellaneous control 3 bit 7 swaps red and blue
    uint32_t ordered(uint32_t v) const {
        return index_[kMisc3] & 0x80 ? (v >> 16 & 0xFF) | (v & 0xFF00) | (v & 0xFF) << 16 : v;
    }
    uint8_t shaped(uint32_t v) const {
        const uint8_t b = uint8_t(v);
        // 6-bit colour repeats its top bits below (3.4)
        if ((index_[kMisc2] & kEightBitColour) || (index_[kPaletteControl] & 0x80)) return b;
        return uint8_t((b & 0xFC) | b >> 6);
    }
    // the partition's bits are not masked (3.3.1, 3.3.3)
    uint32_t looked(uint8_t r, uint8_t g, uint8_t b, uint8_t partition = 0) const {
        const uint8_t m = uint8_t(mask_ | partition);
        return uint32_t(shaped(palette_[r & m] >> 16)) << 16 | uint32_t(shaped(palette_[g & m] >> 8)) << 8 |
               shaped(palette_[b & m]);
    }
    uint32_t pixel16(unsigned v) const {
        const uint8_t c = index_[k16Bit];
        const unsigned mode = c >> 6;
        const bool dynamic = mode == 1;
        const bool six = (c & 2) && !dynamic;
        unsigned r = six ? v >> 11 & 31 : v >> 10 & 31, g = six ? v >> 5 & 63 : v >> 5 & 31, b = v & 31;
        if (index_[kMisc3] & 0x80) std::swap(r, b);
        const bool direct = mode == 3 || (dynamic && ((v >> 15 & 1) != 0) != ((c & 0x20) != 0));
        // zeros in the low bits, or the high bits again (ZIB/LIN)
        const bool linear = (c & 4) && !dynamic;
        auto wide5 = [linear](unsigned p) { return uint8_t(p << 3 | (linear ? p >> 2 : 0)); };
        auto wide6 = [linear](unsigned p) { return uint8_t(p << 2 | (linear ? p >> 4 : 0)); };
        if (direct) return uint32_t(wide5(r)) << 16 | uint32_t(six ? wide6(g) : wide5(g)) << 8 | wide5(b);
        if ((c & 1) && !dynamic) {
            // contiguous: the partition is the index's top
            const unsigned base = six ? (index_[kPaletteControl] & 12) << 4 : (index_[kPaletteControl] & 14) << 4;
            return looked(uint8_t(base | r), uint8_t(base | g), uint8_t(base | b), six ? 0xC0 : 0xE0);
        }
        return looked(uint8_t(r << 3), uint8_t(six ? g << 2 : g << 3), uint8_t(b << 3));
    }

    // --- the cursor: two bits a pixel over the dacs (5.1 to 5.5) ---
    void cursorLine(unsigned y, unsigned width, uint32_t* out) const {
        const unsigned mode = shownControl_ & 3;
        if (!mode) return;
        const bool large = shownControl_ & 4;
        const int size = large ? 64 : 32;
        const int row = int(y) - (shownY_ - (index_[kHotSpotY] & (size - 1)));
        if (row < 0 || row >= size) return;
        const unsigned start = kCursorArray + (large ? 0 : (shownControl_ >> 6) * 0x100u) + unsigned(row * size / 4);
        const int left = shownX_ - (index_[kHotSpotX] & (size - 1));
        const bool leftFirst = shownControl_ & 0x20;
        for (int x = std::max(0, -left); x < size && left + x < int(width); ++x) {
            const unsigned shift = 2 * (leftFirst ? 3 - (x & 3) : x & 3);
            const unsigned v = index_[start + unsigned(x >> 2)] >> shift & 3;
            uint32_t& p = out[left + x];
            // table 8; 0 transparent, 4 the complement
            static constexpr uint8_t kShown[3][4] = {{0, 1, 2, 3}, {1, 2, 0, 4}, {0, 0, 1, 2}};
            const unsigned colour = kShown[mode - 1][v];
            if (colour == 4) {
                p = ~p & 0xFFFFFF;
            } else if (colour) {
                const uint8_t* c = &index_[kCursorColours + 3 * (colour - 1)];
                p = uint32_t(c[0]) << 16 | uint32_t(c[1]) << 8 | c[2];
            }
        }
    }

    NotBuilt notBuilt_;
    double referenceHz_ = 0;
    std::array<uint8_t, kIndices> index_{};
    std::array<uint32_t, 256> palette_{};
    unsigned at_ = 0;
    uint8_t address_ = 0, mask_ = 0xFF;
    unsigned component_ = 0;
    bool reading_ = false, increment_ = false, armed_ = false;
    int wantedX_ = 0, wantedY_ = 0, shownX_ = 0, shownY_ = 0;
    uint8_t shownControl_ = 0;
};

}  // namespace happymac
