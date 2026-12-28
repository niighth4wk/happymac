// dacula.hpp - dacula, the power macintosh 7200's palette, dac, cursor and pixel clock
// references: Power Macintosh 7200 schematic; Platinum ASIC ERS 1.0 ch. 1, 4.7; the registers as
// the 7200 rom's own Platinum video driver uses them

#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>

#include "happymac/core/device.hpp"

namespace happymac {

// four byte registers: address, cursor colours, control registers by address, palette
class Dacula : public Device {
public:
    enum Port : unsigned { kAddress = 0, kCursorColour = 1, kControl = 2, kPalette = 3 };
    enum Register : uint8_t {
        kCursorXHigh = 0x10, kCursorXLow = 0x11,
        kMode = 0x20,
        kClockSelect = 0x23,
        kClockSetA = 0x24, kClockSetB = 0x27,  // three registers each
        kIdentity = 0x40,
    };
    // mode: bits 6-7 VidClk, 4 the 64-bit pixel bus, 2-3 depth, 1 cursor
    static constexpr uint8_t kCursorOn = 1 << 1, kWideBus = 1 << 4;
    // clock select: bit 0 the second set, 1 the synthesizer, 2-3 its power-down
    static constexpr uint8_t kSecondSet = 1 << 0, kSynthesizerOn = 1 << 1, kPowerDown = 3 << 2;
    static constexpr uint8_t kIdentity84 = 0x84;  // the revision with three registers a clock set
    static constexpr double kReferenceHz = 14318180.0;
    // a fetched line: 16 bytes unused, 16 of cursor, then the picture (the driver writes
    // the cursor 16 bytes before its screen, itself 32 past the base)
    static constexpr unsigned kCursorWidth = 32, kCursorStart = 16, kPictureStart = 32;

    struct Colour {
        uint8_t r = 0, g = 0, b = 0;
    };
    using NotBuilt = std::function<void(const std::string&)>;

    explicit Dacula(NotBuilt notBuilt) : notBuilt_(std::move(notBuilt)) {}

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }

    // VidClk, given again whenever a register moves it
    void onVideoClock(std::function<void(double)> f) { videoClockChanged_ = std::move(f); }

    void clearRegisters() {
        register_.fill(0);
        address_ = component_ = 0;
        clockMoved();
    }

    // a port every 16 bytes, one byte wide
    void access(BusCycle& c, Address reg) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const Port port = Port(reg >> 4 & 3);
        if (c.kind == AccessKind::Write) {
            write(port, uint8_t(c.data));
            c.completeWrite();
        } else {
            c.completeRead(read(port));
        }
    }

    // --- what the picture needs ---
    unsigned bitsPerPixel() const { return 8u << (register_[kMode] >> 2 & 3); }
    bool cursorOn() const { return register_[kMode] & kCursorOn; }
    unsigned cursorX() const { return unsigned(register_[kCursorXHigh]) << 8 | register_[kCursorXLow]; }
    const std::array<Colour, 256>& palette() const { return palette_; }
    // cursor pixels 8 to 15; 0 shows the picture and 1 inverts it
    const Colour& cursorColour(unsigned pixel) const { return cursor_[pixel & 7]; }

    double pixelClock() const {
        const uint8_t select = register_[kClockSelect];
        if (!(select & kSynthesizerOn) || (select & kPowerDown)) return 0;
        const uint8_t* set = &register_[select & kSecondSet ? kClockSetB : kClockSetA];
        // the third register sets the loop, not the ratio
        const double m = set[0] + 2.0, n = (set[1] & 0x1F) + 2.0;
        return kReferenceHz * m / (n * double(1u << (set[1] >> 5)));
    }
    // pixels a VidClk: the timing tables' own ratio for each code
    unsigned pixelsPerVideoClock() const {
        switch (register_[kMode] >> 6) {
            case 0: return 2;
            case 1: return 4;
            case 3: return 1;
            default: return 0;
        }
    }
    double videoClock() const {
        const unsigned pixels = pixelsPerVideoClock();
        return pixels ? pixelClock() / pixels : 0;
    }

    std::string describe() const {
        char line[200];
        std::snprintf(line, sizeof line, "dacula: mode $%02X (%u bits), clock select $%02X, pixel clock %.3f MHz, cursor %s x %u",
                      register_[kMode], bitsPerPixel(), register_[kClockSelect], pixelClock() / 1e6,
                      cursorOn() ? "on" : "off", cursorX());
        return line;
    }

private:
    static bool known(uint8_t r) {
        return r == kCursorXHigh || r == kCursorXLow || r == kMode || (r >= kClockSelect && r <= kClockSetB + 2) ||
               r == kIdentity;
    }
    void unknown(const char* what) {
        char text[80];
        std::snprintf(text, sizeof text, "DACula's control register $%02X (%s)", address_, what);
        if (notBuilt_) notBuilt_(text);
    }
    void clockMoved() {
        const double hz = videoClock();
        if (hz == videoHz_) return;
        videoHz_ = hz;
        if (videoClockChanged_) videoClockChanged_(hz);
    }
    // red, green, blue, then the next entry
    template <size_t N>
    uint8_t& colourByte(std::array<Colour, N>& table) {
        Colour& c = table[address_ % N];
        uint8_t& byte = component_ == 0 ? c.r : component_ == 1 ? c.g : c.b;
        if (++component_ == 3) {
            component_ = 0;
            ++address_;
        }
        return byte;
    }
    uint8_t read(Port port) {
        switch (port) {
            case kAddress: return address_;
            case kCursorColour: return colourByte(cursor_);
            case kPalette: return colourByte(palette_);
            case kControl: break;
        }
        if (address_ == kIdentity) return kIdentity84;
        if (!known(address_)) unknown("read");
        return register_[address_];
    }
    void write(Port port, uint8_t v) {
        switch (port) {
            case kAddress:
                address_ = v;
                component_ = 0;
                return;
            case kCursorColour: colourByte(cursor_) = v; return;
            case kPalette: colourByte(palette_) = v; return;
            case kControl: break;
        }
        if (!known(address_)) unknown("written");
        if (address_ == kMode && (v >> 6) == 2) unknown("VidClk code 2");
        if (address_ == kMode && (v >> 2 & 3) == 3) unknown("depth code 3");
        register_[address_] = v;
        clockMoved();
    }

    std::string name_ = "DACula";
    NotBuilt notBuilt_;
    std::function<void(double)> videoClockChanged_;
    std::array<uint8_t, 256> register_{};
    std::array<Colour, 256> palette_{};
    std::array<Colour, 8> cursor_{};
    uint8_t address_ = 0, component_ = 0;
    double videoHz_ = 0;
};

}  // namespace happymac
