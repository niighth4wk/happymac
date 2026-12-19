// bt478.hpp - the brooktree bt478 ramdac of the iici
// references: Brooktree Product Databook 1989, Bt471/476/478 data sheet; GMFH ch. 12

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "happymac/core/device.hpp"

namespace happymac {

// 256 x 24 palette, overlays and a read mask; the board wires RS0-RS2
class Bt478 : public Device {
public:
    // table 1, RS2 RS1 RS0
    enum Select : unsigned {
        kAddressWrite = 0b000,     ///< "address register (RAM write mode)"
        kPalette = 0b001,          ///< "color palette RAM"
        kPixelMask = 0b010,        ///< "pixel read mask register"
        kAddressRead = 0b011,      ///< "address register (RAM read mode)"
        kOverlayWrite = 0b100,     ///< "address register (overlay write mode)"
        kOverlay = 0b101,          ///< "overlay registers"
        kReserved = 0b110,
        kOverlayRead = 0b111,      ///< "address register (overlay read mode)"
    };

    // the address line RS0 is wired to
    Bt478(std::string name, unsigned selectShift)
        : name_(std::move(name)), shift_(selectShift) {
        palette_.fill({0, 0, 0});
        overlay_.fill({0, 0, 0});
    }

    const std::string& name() const override { return name_; }

    void access(BusCycle& c, Address a) override {
        const unsigned rs = (a >> shift_) & 7u;
        if (c.kind == AccessKind::Write) {
            write(rs, static_cast<uint8_t>(c.data));
            c.completeWrite();
        } else {
            c.completeRead(read(rs));
        }
    }

    // pixel ANDed with the read mask, overlays 0 (table 3)
    uint32_t colour(uint8_t pixel) const {
        const auto& e = palette_[pixel & mask_];
        return (uint32_t(e[0]) << 16) | (uint32_t(e[1]) << 8) | e[2];
    }
    uint8_t pixelMask() const { return mask_; }

private:
    void write(unsigned rs, uint8_t v) {
        switch (rs) {
        case kAddressWrite: case kAddressRead:
        case kOverlayWrite: case kOverlayRead:
            // an address write resets the component count
            address_ = v;
            component_ = 0;
            overlayMode_ = rs == kOverlayWrite || rs == kOverlayRead;
            if (rs == kAddressRead || rs == kOverlayRead) loadForRead();
            return;
        case kPalette:
        case kOverlay:
            // red, green, blue, then write and step
            rgb_[component_] = v;
            if (++component_ == 3) {
                component_ = 0;
                if (rs == kOverlay) overlay_[address_ & 0x0Fu] = rgb_;
                else palette_[address_] = rgb_;
                ++address_;  // wraps after $FF
            }
            return;
        case kPixelMask:
            mask_ = v;
            return;
        default:
            return;               // "reserved"
        }
    }

    uint8_t read(unsigned rs) {
        switch (rs) {
        case kAddressWrite: case kAddressRead:
        case kOverlayWrite: case kOverlayRead:
            // reading the address changes nothing
            return address_;
        case kPalette:
        case kOverlay: {
            const uint8_t v = rgb_[component_];
            if (++component_ == 3) {
                component_ = 0;
                loadForRead();
            }
            return v;
        }
        case kPixelMask:
            return mask_;
        default:
            return 0;
        }
    }

    // copy the entry to rgb, then step
    void loadForRead() {
        rgb_ = overlayMode_ ? overlay_[address_ & 0x0Fu] : palette_[address_];
        ++address_;
    }

    std::string name_;
    unsigned shift_;
    std::array<std::array<uint8_t, 3>, 256> palette_;
    std::array<std::array<uint8_t, 3>, 16> overlay_;
    std::array<uint8_t, 3> rgb_{};
    uint8_t address_ = 0;
    unsigned component_ = 0;
    bool overlayMode_ = false;
    uint8_t mask_ = 0xFF;
};

}  // namespace happymac
