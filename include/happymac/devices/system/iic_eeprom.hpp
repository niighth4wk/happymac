// iic_eeprom.hpp - a serial eeprom on an iic bus: a dimm's presence detect, a G3 sound card's identity
// references: JEDEC Standard 21-C 4.1.2.5 and 4.5.4 (as the Power Macintosh G3 Developer Note cites them);
//             ROM 79D68D63's memory sizing at $FFF0_3790, for the bytes it uses

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "happymac/devices/system/iic_register_slave.hpp"

namespace happymac {

// a write sets the address counter, a read goes on from it
class IicEeprom : public IicRegisterSlave {
public:
    IicEeprom(Signal& data, Signal& clock, uint8_t address, const std::array<uint8_t, 256>& bytes)
        : IicRegisterSlave(data, clock, address), bytes_(bytes) {}

    // an sdram dimm's: rows and columns a device, its internal banks, and the dimm's banks
    static std::array<uint8_t, 256> sdramPresence(unsigned rows, unsigned columns, unsigned deviceBanks,
                                                  unsigned dimmBanks, size_t bankBytes) {
        std::array<uint8_t, 256> b{};
        b[0] = 128;                     // bytes the maker wrote
        b[1] = 8;                       // 256 in all
        b[2] = 4;                       // sdram
        b[3] = uint8_t(rows);
        b[4] = uint8_t(columns);
        b[5] = uint8_t(dimmBanks);
        b[6] = 64;                      // data width
        b[8] = 1;                       // lvttl
        b[9] = 0xA0;                    // 10 ns at cas latency 3 (DN ch. 4)
        b[10] = 0x70;                   // 7 ns access
        b[12] = 0x80;                   // 15.6 us, self refresh
        b[13] = 8;                      // device width
        b[15] = 1;                      // back to back column delay
        b[16] = 0x0F;                   // bursts of 1, 2, 4 and 8
        b[17] = uint8_t(deviceBanks);
        b[18] = 0b110;                  // cas latency 2 and 3
        b[19] = b[20] = 1;
        b[27] = 30;                     // row precharge, ns
        b[28] = 20;
        b[29] = 30;                     // ras to cas
        b[30] = 60;
        b[31] = uint8_t(bankBytes >> 22);  // bank density in 4 MB units
        b[62] = 0x12;                   // spd revision 1.2
        unsigned sum = 0;
        for (unsigned i = 0; i < 63; ++i) sum += b[i];
        b[63] = uint8_t(sum);
        return b;
    }

    // a personality card's (Open Firmware's perch package, ROM 79D68D63 file offset $336B60): a magic
    // long, then name and version pairs for the card, its codec, a video input and a front panel display
    struct Card { std::string name; uint32_t version; std::string codec; };
    static std::array<uint8_t, 256> cardIdentity(const Card& card) {
        std::array<uint8_t, 256> b{};
        size_t at = 0;
        auto number = [&](uint32_t v) { for (int s = 24; s >= 0; s -= 8) b[at++] = uint8_t(v >> s); };
        auto text = [&](const std::string& t) { for (char c : t) b[at++] = uint8_t(c); b[at++] = 0; };
        number(0x0FAA55AA);
        text(card.name);
        number(card.version);
        text(card.codec);
        number(0);
        for (size_t i = 128; i < b.size(); ++i) b[i] = b[i - 128];  // 128 bytes, repeated
        return b;
    }

    void load(const std::array<uint8_t, 256>& bytes) { bytes_ = bytes; }

protected:
    uint8_t nextRead() override { return bytes_[counter_++]; }
    void byteWritten(uint8_t byte, unsigned index) override {
        // the presence bytes are write protected
        if (index == 0) counter_ = byte;
    }

private:
    std::array<uint8_t, 256> bytes_;
    uint8_t counter_ = 0;
};

}  // namespace happymac
