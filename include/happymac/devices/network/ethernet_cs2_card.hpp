// ethernet_cs2_card.hpp - the apple ethernet cs ii twisted-pair card: a 21041 and its serial rom
// references: Apple Ethernet CS II Card User's Guide 030-9128-A; 21X4 Serial ROM Format 4.09 ("SROM");
//             Apple's "Apple Ethernet CS II" driver, for what the rom has to hold

#pragma once

#include <array>
#include <cstdint>

#include "happymac/devices/network/dec21041.hpp"

namespace happymac {

class EthernetCs2Card {
public:
    EthernetCs2Card() {
        controller_.setExternalRegister(0xF0 | kTwistedPairCard);
        setStationAddress({0x00, 0x05, 0x02, 0x00, 0x00, 0x01});
    }
    Dec21041& controller() { return controller_; }
    // before power-on
    void setStationAddress(const std::array<uint8_t, 6>& address) { controller_.serialRom().program(romImage(address)); }

    // how a driver of apple's reads the address: each byte the other way round (cs ii), or as it is
    enum class AddressBits { Reversed, AsSent };
    // no subsystem id: none is known
    static MicrowireRom::Image romImage(const std::array<uint8_t, 6>& address, AddressBits bits = AddressBits::Reversed) {
        MicrowireRom::Image rom{};
        rom[kIdBlockCrc] = idBlockCrc(rom);
        rom[kVersion] = 1;
        rom[kControllers] = 1;
        for (unsigned i = 0; i < address.size(); ++i)
            rom[kAddress + i] = bits == AddressBits::Reversed ? reversed(address[i]) : address[i];
        rom[kLeafPointer] = kLeaf;
        // the leaf: connection type 0, 10BASE-T; one medium, 10BASE-T (SROM 7.2)
        rom[kLeaf + 2] = 1;
        const uint32_t crc = crc32(rom, kCrc);
        rom[kCrc] = uint8_t(crc);
        rom[kCrc + 1] = uint8_t(crc >> 8);
        return rom;
    }

private:
    // the card's version in the external register's low bits: apple's driver takes 2 or 6 for
    // twisted pair, 1 for thin coax, 3 for aaui
    static constexpr uint8_t kTwistedPairCard = 2;

    // --- the rom's bytes (SROM ch. 3, 5) ---
    static constexpr unsigned kIdBlockCrc = 16, kVersion = 18, kControllers = 19, kAddress = 20, kLeafPointer = 27,
                              kLeaf = 30, kCrc = 126;

    static uint8_t reversed(uint8_t v) {
        uint8_t r = 0;
        for (unsigned i = 0; i < 8; ++i) r = uint8_t(r << 1 | (v >> i & 1));
        return r;
    }
    // x^8 + x^2 + x + 1 over nine words, high byte first, the crc in the last low byte (SROM app. B)
    static uint8_t idBlockCrc(const MicrowireRom::Image& rom) {
        uint8_t crc = 0xFF;
        for (unsigned i = 0; i < 17; ++i) {
            crc ^= rom[i ^ 1];
            for (unsigned k = 0; k < 8; ++k) crc = uint8_t(crc & 0x80 ? crc << 1 ^ 0x07 : crc << 1);
        }
        return crc;
    }
    // the low half of the ethernet crc (SROM app. A)
    static uint32_t crc32(const MicrowireRom::Image& rom, unsigned n) {
        return ethernet::fcs(std::vector<uint8_t>(rom.begin(), rom.begin() + n));
    }

    Dec21041 controller_{"Ethernet card (21041)"};
};

}  // namespace happymac
