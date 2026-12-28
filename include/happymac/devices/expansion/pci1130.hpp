// pci1130.hpp - texas instruments' pci to pc card bridge, two sockets
// references: TI PCI1130 data sheet SCPS003A (March 1996); PowerBook 3400 Developer Note ch. 2, 4

#pragma once

#include "happymac/devices/expansion/pc_card.hpp"
#include "happymac/devices/expansion/pci.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace happymac {

// one pci device of two functions, a socket each for a 16-bit card
class Pci1130 : public PciTarget {
public:
    static constexpr unsigned kSockets = 2;
    static constexpr uint32_t kIdentity = 0xAC12104C;
    static constexpr uint32_t kClassAndRevision = 0x06070004;  // class DS 4-57; revision a 3400's own
    static constexpr uint32_t kWindowBytes = 4096;             // the socket and ExCA registers (DS 4-59)

    // --- configuration space (DS table 16) ---
    static constexpr unsigned kCommandStatus = 0x04, kHeader = 0x0C, kRegisterBase = 0x10, kSecondaryStatus = 0x14;
    static constexpr unsigned kBuses = 0x18, kMemoryWindows = 0x1C, kIoWindows = 0x2C, kInterruptBridge = 0x3C;
    static constexpr unsigned kSubsystem = 0x40, kLegacyBase = 0x44, kSystemControl = 0x80, kCardControls = 0x90;
    static constexpr unsigned kDma0 = 0x94, kDma1 = 0x98;
    static constexpr uint32_t kIoEnable = 1u << 0, kMemoryEnable = 1u << 1;
    // card control ($91), as its long at $90 has it (DS table 23)
    static constexpr uint32_t kInterruptEnable = 1u << 13, kFunctionalToPci = 1u << 12, kStatusChangeToPci = 1u << 11;
    static constexpr uint32_t kCardAsked = 1u << 8;

    // --- the cardbus socket registers (DS table 42) ---
    static constexpr unsigned kEvent = 0x00, kMask = 0x04, kPresentState = 0x08, kForce = 0x0C, kControl = 0x10, kPowerManagement = 0x20;
    static constexpr uint32_t kPowerCycle = 1u << 3, kDetect2 = 1u << 2, kDetect1 = 1u << 1, kStatusChange = 1u << 0;
    static constexpr uint32_t kBadVoltage = 1u << 9, kSupplies = 3u << 28;  // 3.3 and 5 V
    static constexpr uint32_t kSixteenBitCard = 1u << 4, kReadyLine = 1u << 6, kTakes5V = 1u << 10, kTakes3V = 1u << 11;

    // --- the ExCA registers, from $800 (DS table 8) ---
    static constexpr unsigned kExca = 0x800, kExcaBytes = 0x40, kPageRegister = 0x840;
    enum Exca : unsigned { kRevision = 0x00, kStatus = 0x01, kPower = 0x02, kGeneral = 0x03, kChange = 0x04,
                           kChangeInterrupt = 0x05, kWindowEnable = 0x06, kIoWindowControl = 0x07,
                           kIoWindow = 0x08, kMemoryWindow = 0x10, kDetectControl = 0x16, kGlobalControl = 0x1E,
                           kIoOffset = 0x36, kPage = 0x3C };
    static constexpr unsigned kCardMemoryWindows = 5, kCardIoWindows = 2;
    // general control: RESET released, an i/o card; power control: the card's outputs
    static constexpr uint8_t kResetReleased = 1u << 6, kIoCard = 1u << 5, kOutputs = 1u << 7;

    explicit Pci1130(std::string name);
    const std::string& pciName() const override { return name_; }
    bool pciAccess(PciCycle& cycle) override;

    // INTA* and INTB*
    void onInterrupt(std::function<void(unsigned socket, bool asserted)> f) { interrupt_ = std::move(f); }
    bool interruptAsserted(unsigned socket) const { return sockets_[socket].asserted; }
    void reset();

    // --- a card, put in or taken out while running; not owned, and null for none ---
    void setCard(unsigned socket, PcCard* card);
    PcCard* card(unsigned socket) const { return sockets_[socket].card; }
    // the pci clocks a cycle spends at a card, 0 where no window has it (DS tables 54 to 57)
    unsigned cardClocks(PciCycle::Space space, uint32_t address, unsigned size) const;

    uint32_t configuration(unsigned socket, unsigned reg) const { return sockets_[socket].configuration.get(reg); }
    uint32_t socketRegister(unsigned socket, unsigned reg) const;
    uint8_t excaRegister(unsigned socket, unsigned reg) const;
    std::string describe() const;

private:
    struct Socket {
        PciConfiguration configuration;
        uint32_t event = 0, mask = 0, forced = 0, control = 0, power = 0;
        std::array<uint8_t, kExcaBytes> exca{};
        bool asserted = false;
        PcCard* card = nullptr;
        uint32_t found = 0;  // what the last insertion's interrogation told the present state
        PcCard::Lines pins{};
    };
    // a pci address in one of a socket's windows
    struct Window {
        PcCard::Space space = PcCard::Space::Common;
        uint32_t cardAddress = 0;
        bool wide = false, automatic = false, writable = true;
        bool zeroWait = false;
        unsigned waits = 0;
    };
    bool window(unsigned socket, PciCycle::Space space, uint32_t address, Window& w) const;
    static unsigned step(const Socket& s, const Window& w, unsigned left);
    bool cardAccess(PciCycle& c);
    bool reachable(const Socket& s) const { return s.card && (s.exca[kPower] & kOutputs); }
    void interrogate(unsigned socket);
    void followPins(unsigned socket);
    void drivePins(unsigned socket);
    void changed(unsigned socket, uint8_t flag);

    void configure(PciCycle& c);
    bool registers(unsigned socket, PciCycle& c);
    void writeSocket(unsigned socket, unsigned reg, uint32_t v, uint32_t lanes);
    uint8_t readExca(unsigned socket, unsigned reg);
    void writeExca(unsigned socket, unsigned reg, uint8_t v);
    void notePower(unsigned socket, bool before);
    bool powered(unsigned socket) const;
    void driveInterrupts();

    std::string name_;
    std::array<Socket, kSockets> sockets_;
    uint8_t index_ = 0;  // the legacy pair's
    std::function<void(unsigned, bool)> interrupt_;
};

}  // namespace happymac
