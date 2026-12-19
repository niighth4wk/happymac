// lc_ethernet_card.hpp - apple's lc ethernet cards (pds): aaui and twisted-pair
// references: the cards' declaration ROMs 341-0842 and 341-0740, their .ENET
// driver and System 7.5.2's 'ecf2' resources; Color Classic Service Manual

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "happymac/devices/network/sonic.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

// lc pds ethernet card; placement derived from apple's code
// rom: 32 KB at $FEFF 8000, every byte lane
// address prom bits reversed: $FE40 0000 (A22) on the aaui card,
// $FE04 0000 (A18) on the twisted-pair card ('ecf2' 49:46 and 49:93)
// sonic at the slot base, 16-bit, four bytes apart
// INT on /SLOTIRQ; masters main memory
// aaui: a transceiver on its own cable (user, 2026-10-24); twisted-pair: its own
class LcEthernetCard {
public:
    static constexpr Address kSlotBase = 0xFE000000;     ///< slot $E, 32-bit
    static constexpr Address kRomBytes = 0x8000;         ///< the format block's length
    static constexpr Address kPromSelect = 0x00400000;   ///< A22, the aaui card
    static constexpr Address kTwistedPairPromSelect = 0x00040000;  ///< A18
    static constexpr unsigned kAddressBytes = 6;
    // board ids in the declaration roms' board sresource
    static constexpr uint16_t kAauiBoard = 0x2E, kTwistedPairBoard = 0x5D;

    // `rom` as the file holds it; `address` msb first
    LcEthernetCard(std::vector<uint8_t> rom, const std::array<uint8_t, kAddressBytes>& address)
        : rom_(std::move(rom)), prom_(address), board_(boardId(rom_)) {}

    bool twistedPair() const { return board_ == kTwistedPairBoard; }
    const char* cardName() const {
        return twistedPair() ? "Apple Ethernet LC Twisted-Pair Card" : "Apple Macintosh LC Ethernet Card";
    }

    // the board id (sresource 1, entry $20) from a declaration rom; 0 if none
    static uint16_t boardId(const std::vector<uint8_t>& rom) {
        const size_t n = rom.size();
        if (n < 20) return 0;
        auto offset24 = [&](size_t at) -> long {
            long v = long(rom[at]) << 16 | long(rom[at + 1]) << 8 | rom[at + 2];
            return (v & 0x800000) ? v - 0x1000000 : v;
        };
        // the format block's directory offset, from itself (Designing Cards and Drivers ch. 8)
        const size_t block = n - 20;
        const long dir = long(block) + offset24(block + 1);
        for (long e = dir; e >= 0 && size_t(e) + 4 <= n; e += 4) {
            if (rom[size_t(e)] == 0xFF) break;
            if (rom[size_t(e)] != 0x01) continue;
            for (long r = e + offset24(size_t(e) + 1); r >= 0 && size_t(r) + 4 <= n; r += 4) {
                if (rom[size_t(r)] == 0xFF) break;
                if (rom[size_t(r)] == 0x20) return uint16_t(rom[size_t(r) + 2] << 8 | rom[size_t(r) + 3]);
            }
            break;
        }
        return 0;
    }
    LcEthernetCard(const LcEthernetCard&) = delete;
    LcEthernetCard& operator=(const LcEthernetCard&) = delete;

    // fit the card: rom over prom over sonic
    void fit(Machine& machine, Signal& slotInterrupt) {
        AddressDecoder& d = machine.decoder();
        DecodeRule rom;
        rom.name = "LC Ethernet card ROM";
        rom.significant = 0xFFFFFFFFu & ~(kRomBytes - 1u);
        rom.match = kSlotBase + 0x01000000u - kRomBytes;
        rom.select = kRomBytes - 1u;
        rom.modes = MapMode::Any;
        rom.device = &romPart_;
        rom.portBytes = 1;
        d.addRule(rom);

        const Address select = twistedPair() ? kTwistedPairPromSelect : kPromSelect;
        DecodeRule prom;
        prom.name = "LC Ethernet card address PROM";
        prom.significant = 0xFF000000u | 0x00800000u | select;
        prom.match = kSlotBase | select;
        prom.select = 0x7;
        prom.modes = MapMode::Any;
        prom.device = &prom_;
        prom.portBytes = 1;
        d.addRule(prom);

        DecodeRule sonic;
        sonic.name = "SONIC (LC Ethernet card)";
        sonic.significant = 0xFF000000u;
        sonic.match = kSlotBase;
        sonic.select = Sonic::kBlockBytes - 1u;
        sonic.modes = MapMode::Any;
        sonic.device = &sonic_;
        sonic.portBytes = 2;
        d.addRule(sonic);

        sonic_.attachClock(machine.scheduler(), machine.clock());
        sonic_.attachMemory(
            [&machine](uint32_t a, unsigned bytes) { return uint32_t(machine.read(a, bytes)); },
            [&machine](uint32_t a, unsigned bytes, uint32_t v) { machine.write(a, bytes, v); });
        sonic_.attachInterrupt(slotInterrupt);
        sonic_.fitTransceiver(true);
    }

    // the slot's /RESET
    void reset() {
        sonic_.reset(true);
        sonic_.reset(false);
    }

    Sonic& sonic() { return sonic_; }
    const std::array<uint8_t, kAddressBytes>& stationAddress() const { return prom_.address; }

private:
    class RomPart : public Device {
    public:
        explicit RomPart(const std::vector<uint8_t>& image) : image_(image) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            // a short rom sits at the window's top
            const size_t n = image_.size();
            const size_t at = size_t(offset) + n;
            if (n == 0 || at < kRomBytes) return;        // nothing there: undriven
            c.completeRead(image_[at - kRomBytes]);
        }
    private:
        std::string name_ = "LC Ethernet card ROM";
        const std::vector<uint8_t>& image_;
    };

    // eight bytes: reversed address, then xor to $FF
    // the seventh byte is not known
    class PromPart : public Device {
    public:
        static constexpr unsigned kBytes = 8;
        static constexpr uint8_t kCheck = 0xFF;          ///< XOR of all eight
        static constexpr uint8_t kSeventhByte = 0x00;    ///< not known

        explicit PromPart(const std::array<uint8_t, kAddressBytes>& a) : address(a) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            if (offset >= kBytes) return;
            c.completeRead(byteAt(offset));
        }
        uint8_t byteAt(Address offset) const {
            if (offset < kAddressBytes) return reverse(address[offset]);
            if (offset == kAddressBytes) return kSeventhByte;
            uint8_t x = kCheck ^ kSeventhByte;
            for (unsigned i = 0; i < kAddressBytes; ++i) x ^= reverse(address[i]);
            return x;
        }
        static uint8_t reverse(uint8_t b) {
            uint8_t r = 0;
            for (unsigned i = 0; i < 8; ++i) r = uint8_t((r << 1) | ((b >> i) & 1u));
            return r;
        }
        std::array<uint8_t, kAddressBytes> address;
    private:
        std::string name_ = "LC Ethernet card address PROM";
    };

    std::vector<uint8_t> rom_;
    RomPart romPart_{rom_};
    PromPart prom_;
    uint16_t board_;
    Sonic sonic_{"SONIC (LC Ethernet card)"};
};

}  // namespace happymac
