// trex.hpp - trex, the pc card controller of the powerbook 190, 5300 and 1400
// references: Macintosh PowerBook 5300 Computer Developer Note ("DN") ch. 2, ch. 4 "PCMCIA Slot";
// the socket services in the machines' ROM 83C54F75, which its registers are derived from

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/expansion/pc_card.hpp"

namespace happymac {

// two sockets of 16 byte registers, and at +$28 a long identity
// +$3 bit 0 the socket asks; +$4 enables; +$9 what happened: a bit written 0 is cleared, 1 leaves it
// each socket has a memory window, then an i/o window, of 64 MB each; bytes in the 68k's order (DN ch. 4)
class Trex : public Device {
public:
    enum Reg : unsigned { kControl = 0x1, kPower = 0x2, kAsking = 0x3, kEnable = 0x4, kPins = 0x5,
                          kMemoryTiming = 0x6, kEvents = 0x9, kIoTiming = 0xA };
    static constexpr unsigned kSockets = 2, kSocketBytes = 0x10, kSpan = 0x40, kIdentityAt = 0x28;
    static constexpr uint32_t kIdentity = 0x4B560300u;
    static constexpr uint8_t kAsks = 0x01;
    // --- +$1: the card's RESET, an i/o card's pins, REG* for the memory window ---
    static constexpr uint8_t kCardReset = 0x02, kIoCard = 0x10, kAttribute = 0x20;
    // --- +$2: the socket's supply, 5 volts or none (DN ch. 4) ---
    static constexpr uint8_t kSupply = 0x03, kFiveVolts = 0x02;
    // --- +$5: a card pulls both detects low; the other inputs are pulled up to the socket's supply ---
    static constexpr uint8_t kBattery1 = 0x01, kBattery2 = 0x02, kCardDetect = 0x0C, kReady = 0x10,
                             kWriteProtect = 0x20, kEmptyPins = 0x7F,
                             kSupplied = kBattery1 | kBattery2 | kReady | kWriteProtect;
    // --- +$4 and +$9 ---
    static constexpr uint8_t kBatteryEvent = 0x01, kDetectEvent = 0x04, kReadyEvent = 0x10, kProtectEvent = 0x20;
    // --- the windows ---
    static constexpr Address kWindows = 0x80000000, kWindowBytes = 0x04000000, kWindowsSpan = 0x10000000;

    Trex() {
        for (unsigned s = 0; s < kSockets; ++s) sockets_[s].pins = pinsNow(s);
    }

    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    bool asking() const { return asks(0) || asks(1); }

    // --- the cards ---
    void setCard(unsigned socket, PcCard* card) {
        Socket& s = sockets_[socket];
        if (s.card) {
            s.card->onLines({});
            s.card->setPower(false);
        }
        s.card = card;
        if (card) {
            card->onLines([this, socket] { follow(socket); });
            drive(s);
        }
        follow(socket);
    }
    PcCard* card(unsigned socket) const { return sockets_[socket].card; }

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }
    void reset(bool asserted) override {
        if (!asserted) return;
        for (unsigned i = 0; i < kSockets; ++i) {
            Socket& s = sockets_[i];
            s.regs.fill(0);
            drive(s);
            s.pins = pinsNow(i);
            s.regs[kEvents] = 0;
        }
        update();
    }
    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        if (c.kind == AccessKind::Read) {
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) v = (v << 8) | read(unsigned(a + i) & (kSpan - 1u));
            c.completeRead(v);
            return;
        }
        for (unsigned i = 0; i < c.size; ++i)
            write(unsigned(a + i) & (kSpan - 1u), uint8_t(c.data >> (8u * (c.size - 1u - i))));
        c.completeWrite();
        update();
    }

    // the four windows, by the offset in them
    Device& windows() { return windows_; }
    // how long the card cycles of one access take, in the controller's clocks
    unsigned windowClocks(Address a, unsigned size) const {
        const bool io = isIoWindow(a);
        const Socket& s = sockets_[socketOf(a)];
        const uint8_t t = s.regs[io ? kIoTiming : kMemoryTiming];
        // memory: the services write the card's access time in clocks; i/o: 160 ns, and what is taken for its hold
        const unsigned each = io ? (t & 0x0Fu) + (t >> 4 & 3u) : t & 0x3Fu;
        unsigned cycles = 0;
        for (unsigned done = 0; done < size; ++cycles) done += step(s, io, a + done, size - done);
        return cycles * each;
    }

    std::string describe() const {
        std::string text = "trex:";
        for (unsigned i = 0; i < kSockets; ++i) {
            char line[120];
            const auto& r = sockets_[i].regs;
            std::snprintf(line, sizeof line, " socket %u control $%02X power $%02X enable $%02X pins $%02X timing $%02X/$%02X events $%02X;",
                          i, r[kControl], r[kPower], r[kEnable], sockets_[i].pins, r[kMemoryTiming], r[kIoTiming], events(i));
            text += line;
        }
        return text;
    }

private:
    struct Socket {
        std::array<uint8_t, kSocketBytes> regs{};
        PcCard* card = nullptr;
        uint8_t pins = kEmptyPins;
        bool powered() const { return (regs[kPower] & kSupply) == kFiveVolts; }
        bool ioCard() const { return regs[kControl] & kIoCard; }
    };
    struct Windows : Device {
        explicit Windows(Trex& t) : trex(t) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override { trex.cardAccess(c, a); }
        Trex& trex;
        const std::string name_ = "PC card window";
    };

    // --- the pins and what they set off ---
    uint8_t pinsNow(unsigned socket) const {
        const Socket& s = sockets_[socket];
        const uint8_t in = uint8_t(kEmptyPins & ~(s.card ? kCardDetect : 0));
        // low without the supply: the services look at a card that does not drive READY
        // only after its rise at power up (the ROM's interrupt handler)
        if (!s.powered()) return uint8_t(in & ~kSupplied);
        if (!s.card) return in;
        const PcCard::Lines l = s.card->lines();
        return uint8_t(in & ~((l.bvd1 ? 0 : kBattery1) | (l.bvd2 ? 0 : kBattery2) | (l.ready ? 0 : kReady) |
                              (l.writeProtect ? 0 : kWriteProtect)));
    }
    void follow(unsigned socket) {
        Socket& s = sockets_[socket];
        const uint8_t now = pinsNow(socket), moved = uint8_t(now ^ s.pins);
        s.pins = now;
        uint8_t& e = s.regs[kEvents];
        if (moved & (kBattery1 | kBattery2)) e |= kBatteryEvent;
        if (moved & kCardDetect) e |= kDetectEvent;
        if (moved & kWriteProtect) e |= kProtectEvent;
        // an i/o card's is IREQ*, a level and not kept (DN ch. 4, "level mode only")
        if ((moved & kReady) && !s.ioCard()) e |= kReadyEvent;
        update();
    }
    uint8_t events(unsigned socket) const {
        const Socket& s = sockets_[socket];
        return uint8_t(s.regs[kEvents] | (s.ioCard() && !(s.pins & kReady) ? kReadyEvent : 0));
    }
    bool asks(unsigned socket) const { return (events(socket) & sockets_[socket].regs[kEnable]) != 0; }
    // the socket's supply and RESET to its card
    void drive(Socket& s) {
        if (!s.card) return;
        s.card->setReset(s.regs[kControl] & kCardReset);
        s.card->setPower(s.powered());
    }

    uint8_t read(unsigned at) const {
        if (at >= kIdentityAt && at < kIdentityAt + 4) return uint8_t(kIdentity >> (8u * (3u - (at - kIdentityAt))));
        const unsigned socket = at / kSocketBytes, r = at % kSocketBytes;
        if (socket >= kSockets) return 0;
        const Socket& s = sockets_[socket];
        if (r == kPins) return s.pins;
        if (r == kEvents) return events(socket);
        if (r == kAsking) return uint8_t((s.regs[r] & ~kAsks) | (asks(socket) ? kAsks : 0));
        return s.regs[r];
    }
    void write(unsigned at, uint8_t v) {
        const unsigned socket = at / kSocketBytes, r = at % kSocketBytes;
        if (socket >= kSockets || r == kPins) return;
        Socket& s = sockets_[socket];
        s.regs[r] = r == kEvents ? uint8_t(s.regs[r] & v) : v;
        if (r != kControl && r != kPower) return;
        drive(s);
        follow(socket);
    }
    void update() {
        if (asking() == signalled_) return;
        signalled_ = asking();
        if (interrupt_) interrupt_(signalled_);
    }

    // --- the windows ---
    static bool isIoWindow(Address a) { return (a / kWindowBytes) & 1u; }
    static unsigned socketOf(Address a) { return unsigned(a / (2 * kWindowBytes)) % kSockets; }
    // one card cycle's bytes: a word at an even address, where an i/o port takes one (IOIS16*)
    static unsigned step(const Socket& s, bool io, Address a, unsigned left) {
        if (left < 2 || (a & 1u)) return 1;
        return io && !(s.card && s.card->wordPort(uint32_t(a % kWindowBytes))) ? 1 : 2;
    }
    void cardAccess(BusCycle& c, Address a) {
        if (c.kind == AccessKind::InterruptAck) return;
        const bool io = isIoWindow(a);
        Socket& s = sockets_[socketOf(a)];
        const bool write = c.kind == AccessKind::Write;
        // no card, no supply or a memory card's i/o window: nothing drives the pulled up lines
        const bool reached = s.card && s.powered() && (!io || s.ioCard());
        BusData v = 0;
        for (unsigned done = 0, n = 0; done < c.size; done += n) {
            n = step(s, io, a + done, c.size - done);
            PcCard::Cycle cycle;
            cycle.space = io ? PcCard::Space::Io : s.regs[kControl] & kAttribute ? PcCard::Space::Attribute : PcCard::Space::Common;
            cycle.write = write;
            cycle.address = uint32_t((a + done) % kWindowBytes);
            cycle.size = n;
            // the card's even byte is the processor's first
            if (write) cycle.data = inOrder(uint16_t(c.data >> (8u * (c.size - done - n))), n);
            if (reached) s.card->access(cycle);
            v = (v << (8u * n)) | inOrder(cycle.data, n);
        }
        if (write) c.completeWrite();
        else c.completeRead(v);
    }
    static uint16_t inOrder(uint16_t v, unsigned bytes) {
        return bytes == 1 ? uint16_t(v & 0xFF) : uint16_t(v >> 8 | v << 8);
    }

    std::string name_ = "TREX";
    std::array<Socket, kSockets> sockets_{};
    Windows windows_{*this};
    bool signalled_ = false;
    std::function<void(bool)> interrupt_;
};

}  // namespace happymac
