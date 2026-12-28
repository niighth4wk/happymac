// scanned_keyboard.hpp - a powerbook's own keyboard: a matrix of switches the power manager scans
// references: Macintosh PowerBook 5300 and 190 Developer Notes ch. 2 ("scanning the keyboard");
//             the scan tables of the power managers' programs in the ROMs 0024D346, FDA22562, 4D27039C,
//             852CFBDF, 83A21950 and 276EC1F1

#pragma once

#include <array>
#include <cstdint>

namespace happymac {

// the columns are port C, driven low one at a time or together; the rows are port A and port B bits 0-2
class ScannedKeyboard {
public:
    static constexpr unsigned kRows = 11, kColumns = 8;
    static constexpr uint8_t kNone = 0xFF;  // no switch there
    using Layout = std::array<std::array<uint8_t, kColumns>, kRows>;

    // --- adb key codes, rows by columns ---
    // the 500, 190, 5300, 1400 and 3400: one table in all their programs (the 5300's at $95DF)
    static constexpr Layout kPowerBook = {{
        {0x7A, 0x12, 0x0C, 0x00, 0x06, 0x67, 0x6F, 0x33},
        {0x78, 0x13, 0x0D, 0x01, 0x07, 0x35, 0x32, 0x30},
        {0x63, 0x14, 0x0E, 0x02, 0x08, 0x66, 0x0A, 0x5E},
        {0x76, 0x15, 0x0F, 0x03, 0x09, 0x68, 0x74, 0x5D},
        {0x60, 0x17, 0x11, 0x05, 0x0B, 0x1B, 0x21, 0x27},
        {0x61, 0x16, 0x10, 0x04, 0x2D, 0x72, 0x70, 0x31},
        {0x62, 0x1A, 0x20, 0x26, 0x2E, 0x73, 0x71, 0x75},
        {0x64, 0x1C, 0x22, 0x28, 0x2B, 0x34, 0x3C, 0x3B},
        {0x65, 0x19, 0x1F, 0x25, 0x2F, 0x2A, 0x3E, 0x3D},
        {0x6D, 0x1D, 0x23, 0x29, 0x2C, 0x24, 0x18, 0x1E},
        {kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone},
    }};
    // the duos. a zero in the table is a blank or A; A's place, row 2 by column 4, is chosen
    static constexpr Layout kDuo = {{
        {0x30, kNone, 0x35, kNone, kNone, 0x0C, 0x06, kNone},
        {0x0D, 0x07, 0x63, 0x61, 0x01, 0x13, 0x32, 0x12},
        {0x0F, 0x02, kNone, 0x08, 0x00, 0x15, 0x0E, 0x14},
        {0x10, 0x05, 0x62, 0x60, 0x03, 0x16, 0x11, 0x17},
        {0x22, 0x26, 0x09, kNone, 0x04, kNone, 0x20, 0x1A},
        {0x7E, 0x25, kNone, 0x0B, 0x28, 0x1C, 0x1F, 0x19},
        {0x23, kNone, kNone, 0x2D, 0x29, 0x1D, 0x21, 0x1B},
        {0x1E, 0x27, 0x2E, 0x2B, 0x2F, 0x0A, kNone, kNone},
        {kNone, kNone, 0x34, kNone, 0x2C, 0x18, 0x2A, 0x33},
        {0x3E, 0x3D, 0x31, 0x3B, 0x3C, kNone, 0x24, kNone},
        {kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone},
    }};

    explicit ScannedKeyboard(const Layout& layout) : layout_(layout) {}

    // the volume, brightness and eject buttons are points of the same matrix, with no key on them
    static constexpr bool isButton(uint8_t code) { return code >= 0x70 && code <= 0x75; }
    void key(uint8_t code, bool down) {
        if (!isButton(code)) closed_[code & 0x7F] = down;
    }
    void button(uint8_t code, bool down) { closed_[code & 0x7F] = down; }
    // port C, as the chip drives it
    void drive(uint8_t driven, uint8_t level) { columnsLow_ = driven & uint8_t(~level); }
    uint8_t columnsLow() const { return columnsLow_; }

    uint8_t portA() const { return rows(0); }
    uint8_t portB() const {
        uint8_t v = rows(8);
        for (unsigned i = 0; i < kModifiers.size(); ++i)
            if (closed_[kModifiers[i]]) v &= uint8_t(~(1u << (i + 3)));
        return v;
    }

private:
    // port B bits 3-7, on no column: command, control, shift, option, caps lock
    static constexpr std::array<uint8_t, 5> kModifiers = {0x37, 0x36, 0x38, 0x3A, 0x39};

    // a closed switch pulls its row low while its column is driven
    uint8_t rows(unsigned first) const {
        uint8_t v = 0xFF;
        if (!columnsLow_) return v;
        for (unsigned row = first; row < first + 8 && row < kRows; ++row)
            for (unsigned column = 0; column < kColumns; ++column) {
                const uint8_t code = layout_[row][column];
                if (code != kNone && closed_[code] && (columnsLow_ >> column & 1)) v &= uint8_t(~(1u << (row - first)));
            }
        return v;
    }

    const Layout& layout_;
    std::array<bool, 128> closed_{};
    uint8_t columnsLow_ = 0;
};

}  // namespace happymac
