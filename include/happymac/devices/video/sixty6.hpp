// sixty6.hpp - sixty6, the 8500's second video stream: vram, a flicker filter, then the encoder
// references: Power Macintosh 8500/7500 ERS 062-1457 1.3.5.5, 2.7.6 (its ports; it is "Ninety9" there); the
//             registers as the ROM's .Display_Video_Apple_Sixty6 driver sets them

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

class Sixty6 : public Device {
public:
    enum Port : unsigned { kPaletteData = 0, kPaletteAddress = 1, kData = 2, kAddress = 3 };
    static constexpr unsigned kCursorBytes = 128;
    // --- registers, after the cursor's bytes; two-byte values low byte first ---
    enum Register : uint8_t {
        kFirstTop = 0x80, kFirstBottom = 0x82, kSecondTop = 0x84, kSecondBottom = 0x86, kLeft = 0x88, kRight = 0x8A,
        kStart = 0x8C, kRowBytes = 0x8F, kCursorY = 0x91, kCursorX = 0x93, kInterruptLine = 0x95, kControl = 0x97,
        kStandard = 0x98, kLast = kStandard,
    };
    static constexpr uint8_t kOn = 1u << 0, kLaterChip = 1u << 1, kInterrupt = 1u << 7;
    static constexpr uint8_t kSixtyHz = 1u << 1;  // $98
    enum class Filter : uint8_t { None = 0, Doubled = 1, Flicker = 2, Flicker2 = 3 };

    using NotBuilt = std::function<void(const std::string&)>;
    using Vram = std::function<uint8_t(uint32_t offset)>;

    explicit Sixty6(NotBuilt notBuilt) : notBuilt_(std::move(notBuilt)) {}
    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }

    void attach(Scheduler& scheduler, Tick masterRate, Vram vram) {
        scheduler_ = &scheduler;
        rate_ = double(masterRate);
        vram_ = std::move(vram);
    }
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }

    void clearRegisters() {
        register_.fill(0);
        address_ = paletteAddress_ = component_ = 0;
        follow();
        restart();
    }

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

    bool on() const { return register_[kControl] & kOn; }
    unsigned bitsPerPixel() const {
        const unsigned d = register_[kControl] >> 4 & 3;
        return d == 3 ? 32 : d == 2 ? 16 : 8;
    }
    Filter filter() const { return Filter(register_[kControl] >> 2 & 3); }
    unsigned long long fields() const { return fields_; }

    // both fields woven, as a television shows them
    bool picture(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        const unsigned first = word(kFirstBottom) - std::min(word(kFirstBottom), word(kFirstTop));
        width = word(kRight) - std::min(word(kRight), word(kLeft));
        const bool filtered = filter() >= Filter::Flicker;
        // the filter's own line of delay is not the picture's
        height = 2 * (first + (filtered ? 1 : 0));
        if (!on() || !width || !height || width > 1024 || height > 1024) return false;
        rgb.assign(size_t(width) * height, 0);
        const bool doubled = filter() == Filter::Doubled;
        std::vector<uint32_t> row(width), above(width), below(width);
        for (unsigned y = 0; y < height; ++y) {
            uint32_t* out = &rgb[size_t(y) * width];
            const int source = int(doubled ? y / 2 : y);
            line(source, width, doubled, row);
            if (!filtered) {
                std::copy(row.begin(), row.end(), out);
                continue;
            }
            line(source - 1, width, false, above);
            line(source + 1, width, false, below);
            for (unsigned x = 0; x < width; ++x) out[x] = blend(above[x], row[x], below[x]);
        }
        return true;
    }

    std::string describe() const {
        char text[240];
        std::snprintf(text, sizeof text,
                      "sixty6: control $%02X, standard $%02X, lines %u-%u and %u-%u, clocks %u-%u, start $%06X, "
                      "row %u, interrupt line %u, %llu field(s)",
                      register_[kControl], register_[kStandard], word(kFirstTop), word(kFirstBottom),
                      word(kSecondTop), word(kSecondBottom), word(kLeft), word(kRight), unsigned(start()),
                      unsigned(rowBytes()), word(kInterruptLine), fields_);
        return text;
    }

private:
    unsigned word(uint8_t r) const { return unsigned(register_[r]) | unsigned(register_[r + 1]) << 8; }
    // both in units of eight bytes
    uint32_t start() const {
        return (uint32_t(register_[kStart]) | uint32_t(register_[kStart + 1]) << 8 |
                uint32_t(register_[kStart + 2]) << 16) << 3;
    }
    uint32_t rowBytes() const { return word(kRowBytes) << 3; }

    void line(int y, unsigned width, bool doubled, std::vector<uint32_t>& to) const {
        const uint32_t row = start() + uint32_t(y) * rowBytes();
        const unsigned bytes = bitsPerPixel() / 8;
        for (unsigned x = 0; x < width; ++x) {
            const uint32_t at = row + (doubled ? x / 2 : x) * bytes;
            uint8_t r, g, b;
            if (bytes == 1) {
                r = g = b = vram_(at);
            } else if (bytes == 2) {
                // five bits index the table as radacal's do
                const unsigned v = unsigned(vram_(at)) << 8 | vram_(at + 1);
                r = v >> 10 & 0x1F, g = v >> 5 & 0x1F, b = v & 0x1F;
            } else {
                r = vram_(at + 1), g = vram_(at + 2), b = vram_(at + 3);
            }
            to[x] = uint32_t(palette_[r][0]) << 16 | uint32_t(palette_[g][1]) << 8 | palette_[b][2];
        }
    }
    // a line and half of each neighbour: apple's driver keeps a black row above and three below for it
    static uint32_t blend(uint32_t a, uint32_t b, uint32_t c) {
        uint32_t out = 0;
        for (unsigned s : {0u, 8u, 16u})
            out |= (((a >> s & 0xFF) + 2 * (b >> s & 0xFF) + (c >> s & 0xFF) + 2) / 4) << s;
        return out;
    }

    uint8_t read(Port port) {
        switch (port) {
            case kPaletteAddress: return paletteAddress_;
            case kPaletteData: return paletteByte();
            case kAddress: return address_;
            case kData: break;
        }
        const uint8_t at = address_;
        if (at < kCursorBytes) address_ = uint8_t((address_ + 1) % kCursorBytes);
        return at <= kLast ? register_[at] : 0;
    }
    void write(Port port, uint8_t v) {
        switch (port) {
            case kPaletteAddress:
                paletteAddress_ = v;
                component_ = 0;
                return;
            case kPaletteData: paletteByte() = v; return;
            case kAddress: address_ = v; return;
            case kData: break;
        }
        const uint8_t at = address_;
        if (at < kCursorBytes) {
            // the driver never loads one
            if (v && notBuilt_) notBuilt_("Sixty6's cursor");
            register_[at] = v;
            address_ = uint8_t((address_ + 1) % kCursorBytes);
            return;
        }
        if (at > kLast) {
            char what[48];
            std::snprintf(what, sizeof what, "Sixty6's register $%02X", at);
            if (notBuilt_) notBuilt_(what);
            return;
        }
        const uint8_t before = register_[at];
        if (at == kControl) {
            // the request: written 0 it goes, written 1 it stays; bit 1 is a later chip's, whose
            // absence 8.1's driver looks for by reading it back
            v = uint8_t((v & ~(kInterrupt | kLaterChip)) | (v & before & kInterrupt));
        }
        register_[at] = v;
        if (at == kControl) follow();
        if ((at == kControl && (v ^ before) & kOn) || (v != before && (at == kStandard || at == kInterruptLine ||
                                                                      at == kInterruptLine + 1))) restart();
    }
    uint8_t& paletteByte() {
        uint8_t& b = palette_[paletteAddress_][component_];
        if (++component_ == 3) {
            component_ = 0;
            ++paletteAddress_;
        }
        return b;
    }

    // --- the fields: a request as the last line of each ends ---
    void follow() {
        const bool now = register_[kControl] & kInterrupt;
        if (now != requested_ && interrupt_) interrupt_(now);
        requested_ = now;
    }
    void restart() {
        const uint64_t mine = ++generation_;
        if (!scheduler_ || !on()) return;
        const bool sixty = register_[kStandard] & kSixtyHz;
        const double lineTicks = rate_ / (sixty ? 12'272'727.0 / 780 : 14'750'000.0 / 944);
        fieldTicks_ = Tick(lineTicks * (sixty ? 262.5 : 312.5));
        request(scheduler_->now() + std::max<Tick>(1, Tick(lineTicks * word(kInterruptLine))), mine);
    }
    void request(Tick at, uint64_t mine) {
        scheduler_->schedule(at, [this, at, mine] {
            if (mine != generation_) return;
            ++fields_;
            register_[kControl] |= kInterrupt;
            follow();
            request(at + fieldTicks_, mine);
        }, "Sixty6's field");
    }

    std::string name_ = "Sixty6";
    NotBuilt notBuilt_;
    Vram vram_;
    std::array<uint8_t, 256> register_{};
    std::array<std::array<uint8_t, 3>, 256> palette_{};
    uint8_t address_ = 0, paletteAddress_ = 0;
    unsigned component_ = 0;
    Scheduler* scheduler_ = nullptr;
    double rate_ = 1;
    Tick fieldTicks_ = 1;
    uint64_t generation_ = 0;
    unsigned long long fields_ = 0;
    bool requested_ = false;
    std::function<void(bool)> interrupt_;
};

}  // namespace happymac
