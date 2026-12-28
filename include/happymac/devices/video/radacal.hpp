// radacal.hpp - radacal, the power macintosh 7500 and 8500's palette, dac and cursor
// references: Power Macintosh 8500/7500 ERS 062-1457 ("ERS") 2.7.3; the registers' bits as the
//             ROM's own Control video driver sets them for each monitor and depth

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
class Radacal : public Device {
public:
    enum Port : unsigned { kAddress = 0, kCursorColour = 1, kControl = 2, kPalette = 3 };
    enum Register : uint8_t {
        kCursorXHigh = 0x10, kCursorXLow = 0x11,
        kMode = 0x20, kDoubleBuffer = 0x21, kTest = 0x22,
        kTestRed = 0x30, kTestBlue = 0x32,
    };
    // mode: bits 6-7 pixels a clock, 4-5 the vram bus used, 2-3 depth, 1 cursor
    static constexpr uint8_t kCursorOn = 1 << 1;
    // double buffer: which bank's 64 bits show when only 64 are used
    static constexpr uint8_t kFirstBank = 1 << 0;
    static constexpr unsigned kCursorWidth = 32, kCursorBytes = 16;

    struct Colour {
        uint8_t r = 0, g = 0, b = 0;
    };
    using NotBuilt = std::function<void(const std::string&)>;

    explicit Radacal(NotBuilt notBuilt) : notBuilt_(std::move(notBuilt)) {}

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }

    // the timing clock changes with the pixels it covers
    void onModeChange(std::function<void()> f) { modeChanged_ = std::move(f); }

    void clearRegisters() {
        register_.fill(0);
        address_ = component_ = 0;
        if (modeChanged_) modeChanged_();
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
    // bytes of vram a load: one bank's 8, or both banks' 16
    unsigned loadBytes() const { return (register_[kMode] >> 4 & 3) == 2 ? 16 : 8; }
    unsigned pixelsPerClock() const { return register_[kMode] >> 6 ? 4 : 2; }
    bool firstBank() const { return register_[kDoubleBuffer] & kFirstBank; }
    bool cursorOn() const { return register_[kMode] & kCursorOn; }
    unsigned cursorX() const { return unsigned(register_[kCursorXHigh]) << 8 | register_[kCursorXLow]; }
    const std::array<Colour, 256>& palette() const { return palette_; }
    // cursor pixels 8 to 15; 0 shows the picture and 1 inverts it
    const Colour& cursorColour(unsigned pixel) const { return cursor_[pixel & 7]; }

    std::string describe() const {
        char line[160];
        std::snprintf(line, sizeof line, "radacal: mode $%02X (%u bits, %u-byte loads), bank %u, cursor %s x %u",
                      register_[kMode], bitsPerPixel(), loadBytes(), firstBank() ? 1 : 2, cursorOn() ? "on" : "off",
                      cursorX());
        return line;
    }

private:
    static bool known(uint8_t r) {
        return r == kCursorXHigh || r == kCursorXLow || (r >= kMode && r <= kTest) || (r >= kTestRed && r <= kTestBlue);
    }
    void unknown(const char* what) {
        char text[80];
        std::snprintf(text, sizeof text, "RaDACal's control register $%02X (%s)", address_, what);
        if (notBuilt_) notBuilt_(text);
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
        if (!known(address_)) unknown("read");
        if (address_ >= kTestRed) unknown("the DAC's test read");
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
        if (address_ == kMode && (v >> 7 || (v >> 4 & 3) == 3 || (v >> 2 & 3) == 3)) unknown("an unused mode");
        if (address_ == kTest && v) unknown("a test mode");
        register_[address_] = v;
        if (address_ == kMode && modeChanged_) modeChanged_();
    }

    std::string name_ = "RaDACal";
    NotBuilt notBuilt_;
    std::function<void()> modeChanged_;
    std::array<uint8_t, 256> register_{};
    std::array<Colour, 256> palette_{};
    std::array<Colour, 8> cursor_{};
    uint8_t address_ = 0, component_ = 0;
};

}  // namespace happymac
