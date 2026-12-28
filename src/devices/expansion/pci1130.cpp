// pci1130.cpp - texas instruments' pci to pc card bridge, two sockets
// references: TI PCI1130 data sheet SCPS003A (March 1996); PowerBook 3400 Developer Note ch. 2, 4

#include "happymac/devices/expansion/pci1130.hpp"

#include <cstdio>

namespace happymac {
namespace {
constexpr uint32_t kCommandWritable = 0x0147, kMediumSelect = 0x0200'0000, kStatusByOnes = 0xF900'0000;
constexpr uint32_t kTwoFunctionBridge = 0x0082'0000, kHeaderWritable = 0xFFFF;
constexpr uint32_t kSecondaryMedium = 0x0200'0000;
constexpr uint32_t kBridgeDefault = 0x0340'00FF, kBridgeWritable = 0x07EF'00FF;
constexpr uint32_t kSystemDefault = 0x0004'1020, kSystemWritable = 0x053F'003F, kSystemByOnes = 1u << 25;
constexpr uint32_t kControlsDefault = 0x0070'0000, kControlsWritable = 0x1F7E'FAC0, kControlsByOnes = 0x0000'013F;
// what both functions share: smi, the power streams, clock run; all but a socket's card control
constexpr uint32_t kSystemShared = 0x0700'0F1F, kControlsShared = 0xFFFF'80FF;
constexpr uint32_t kRevisionReadOnly = 1u << 5;
constexpr uint8_t kExcaRevision = 0x84;
// an empty socket's READY, WP and BVD lines, held high by their pull-ups
constexpr uint8_t kEmptyStatus = 0x33, kPowerOnStatus = 1u << 6, kCardIn = 0x0C;
constexpr uint8_t kReadyPin = 1u << 5, kProtectPin = 1u << 4, kBvd1Pin = 1u << 1, kBvd2Pin = 1u << 0;
// the card status change register's flags (DS table 33)
constexpr uint8_t kDetectChanged = 1u << 3, kReadyChanged = 1u << 2, kBatteryWarning = 1u << 1, kBatteryDead = 1u << 0;
constexpr uint8_t kVoltageSense2 = 1u << 7, kVoltageSense1 = 1u << 6, kSoftwareDetect = 1u << 5, kResetOnRemoval = 1u << 1;
constexpr uint8_t kWideWindow = 1u << 7, kZeroWaitWindow = 1u << 6, kAttributeWindow = 1u << 6, kProtectedWindow = 1u << 7;
constexpr uint8_t kClearByOnes = 1u << 2;
constexpr uint32_t kControlWritable = 0xF7, kPowerWritable = 0x0001'0001;
constexpr uint32_t kEvents = 0xF, kForcedState = 0x3FB0, kVoltageTest = 1u << 14;

uint32_t lanesOf(const PciCycle& c) { return (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << (8 * (c.address & 3)); }
}  // namespace

Pci1130::Pci1130(std::string name) : name_(std::move(name)) { reset(); }

void Pci1130::reset() {
    index_ = 0;
    for (unsigned s = 0; s < kSockets; ++s) {
        Socket& socket = sockets_[s];
        const bool was = socket.asserted;
        PcCard* const card = socket.card;
        socket = {};
        socket.asserted = was;
        socket.card = card;
        PciConfiguration& r = socket.configuration;
        r.set(0x00, kIdentity);
        r.set(0x08, kClassAndRevision);
        r.set(kCommandStatus, kMediumSelect, kCommandWritable, kStatusByOnes);
        r.set(kHeader, kTwoFunctionBridge, kHeaderWritable);
        r.set(kRegisterBase, 0, ~(kWindowBytes - 1));
        r.set(kSecondaryStatus, kSecondaryMedium, 0, kStatusByOnes);
        r.set(kBuses, 0, ~0u);
        for (unsigned w = 0; w < 4; ++w) r.set(kMemoryWindows + 4 * w, 0, 0xFFFFF000u);
        for (unsigned w = 0; w < 2; ++w) {
            r.set(kIoWindows + 8 * w, 0, ~3u);
            r.set(kIoWindows + 8 * w + 4, 0, 0xFFFC);
        }
        r.set(kInterruptBridge, kBridgeDefault | (s + 1) << 8, kBridgeWritable);
        r.set(kLegacyBase, 1, ~3u);
        r.set(kSystemControl, kSystemDefault, kSystemWritable, kSystemByOnes);
        r.set(kCardControls, kControlsDefault, kControlsWritable, kControlsByOnes);
        r.set(kDma0, 0, 3);
        r.set(kDma1, 0, 0xFFF7);
        socket.exca[kRevision] = kExcaRevision;
        if (socket.card) {
            interrogate(s);
            socket.event |= kDetect1 | kDetect2;
        }
        drivePins(s);
    }
    driveInterrupts();
}

// --- the bus ---

bool Pci1130::pciAccess(PciCycle& c) {
    if (c.space == PciCycle::Space::Configuration) {
        if ((c.address >> 8 & 7) >= kSockets) return false;
        configure(c);
        return true;
    }
    for (unsigned s = 0; s < kSockets; ++s) {
        const PciConfiguration& r = sockets_[s].configuration;
        const uint32_t command = r.get(kCommandStatus);
        if (c.space == PciCycle::Space::Memory) {
            const uint32_t base = r.get(kRegisterBase);
            if ((command & kMemoryEnable) && base && ((c.address ^ base) & ~(kWindowBytes - 1)) == 0) return registers(s, c);
            continue;
        }
        // the index and data pair, one for both sockets (DS 4-51)
        const uint32_t pair = r.get(kLegacyBase) & ~3u;
        if (!(command & kIoEnable) || !pair || c.address < pair || c.address + c.size > pair + 2) continue;
        if (!c.write) c.data = 0;
        for (unsigned i = 0; i < c.size; ++i) {
            const unsigned shift = 8 * i;
            if (c.address + i == pair) {
                if (c.write) index_ = uint8_t(c.data >> shift);
                else c.data |= uint32_t(index_) << shift;
            } else if (index_ < kSockets * kExcaBytes) {
                const unsigned socket = index_ / kExcaBytes, reg = index_ % kExcaBytes;
                if (c.write) writeExca(socket, reg, uint8_t(c.data >> shift));
                else c.data |= uint32_t(readExca(socket, reg)) << shift;
            }
        }
        return true;
    }
    return cardAccess(c);
}

// --- the windows to a 16-bit card ---

// start, end and offset in 4 KB pages for memory and in bytes for i/o (DS "ExCA memory window", "I/O window")
bool Pci1130::window(unsigned s, PciCycle::Space space, uint32_t address, Window& w) const {
    const auto& r = sockets_[s].exca;
    const uint32_t command = sockets_[s].configuration.get(kCommandStatus);
    if (space == PciCycle::Space::Io) {
        if (!(command & kIoEnable) || address > 0xFFFF) return false;
        for (unsigned n = 0; n < kCardIoWindows; ++n) {
            const unsigned at = kIoWindow + 4 * n, bits = r[kIoWindowControl] >> (4 * n);
            const uint32_t first = r[at] | r[at + 1] << 8, last = r[at + 2] | r[at + 3] << 8;
            if (!(r[kWindowEnable] >> (6 + n) & 1) || address < first || address > last) continue;
            w.space = PcCard::Space::Io;
            w.cardAddress = (address + (r[kIoOffset + 2 * n] & ~1u) + (uint32_t(r[kIoOffset + 1 + 2 * n]) << 8)) & 0xFFFF;
            w.wide = bits & 1;
            w.automatic = bits & 2;
            w.zeroWait = bits & 4;
            w.waits = bits >> 3 & 1;
            return true;
        }
        return false;
    }
    if (space != PciCycle::Space::Memory || !(command & kMemoryEnable) || address >> 24 != r[kPage]) return false;
    const uint32_t page = address >> 12 & 0xFFF;
    for (unsigned n = 0; n < kCardMemoryWindows; ++n) {
        const uint8_t* const at = &r[kMemoryWindow + 8 * n];
        const uint32_t first = at[0] | (at[1] & 0xFu) << 8, last = at[2] | (at[3] & 0xFu) << 8;
        if (!(r[kWindowEnable] >> n & 1) || page < first || page > last) continue;
        const uint32_t offset = at[4] | (at[5] & 0x3Fu) << 8;
        w.space = at[5] & kAttributeWindow ? PcCard::Space::Attribute : PcCard::Space::Common;
        w.cardAddress = ((address & 0xFFFFFF) + (offset << 12)) & 0x3FFFFFF;
        w.wide = at[1] & kWideWindow;
        w.zeroWait = at[1] & kZeroWaitWindow;
        w.waits = at[3] >> 6;
        w.writable = !(at[5] & kProtectedWindow);
        return true;
    }
    return false;
}

// the next card cycle's bytes: a word where the window and the address allow one
unsigned Pci1130::step(const Socket& s, const Window& w, unsigned left) {
    const bool wide = w.automatic ? s.card && s.card->wordPort(w.cardAddress) : w.wide;
    return wide && left >= 2 && !(w.cardAddress & 1) ? 2 : 1;
}

bool Pci1130::cardAccess(PciCycle& c) {
    for (unsigned s = 0; s < kSockets; ++s) {
        Socket& socket = sockets_[s];
        Window w;
        if (!window(s, c.space, c.address, w)) continue;
        if (!c.write) c.data = 0;
        for (unsigned done = 0, n = 0; done < c.size; done += n, w.cardAddress += n) {
            n = step(socket, w, c.size - done);
            PcCard::Cycle cycle;
            cycle.space = w.space;
            cycle.write = c.write;
            cycle.address = w.cardAddress;
            cycle.size = n;
            if (c.write) cycle.data = uint16_t(c.data >> (8 * done));
            if (reachable(socket) && powered(s) && (w.writable || !c.write)) socket.card->access(cycle);
            if (!c.write) c.data |= uint32_t(n == 1 ? cycle.data & 0xFF : cycle.data) << (8 * done);
        }
        return true;
    }
    return false;
}

unsigned Pci1130::cardClocks(PciCycle::Space space, uint32_t address, unsigned size) const {
    for (unsigned s = 0; s < kSockets; ++s) {
        Window w;
        if (!window(s, space, address, w)) continue;
        unsigned clocks = 0;
        for (unsigned done = 0, n = 0; done < size; done += n, w.cardAddress += n) {
            n = step(sockets_[s], w, size - done);
            const bool wide = w.automatic ? n == 2 : w.wide;
            // address setup, command active, address hold
            if (space == PciCycle::Space::Io) {
                clocks += 3 + 2 + (wide ? (w.waits ? 11 : 7) : w.waits ? 23 : w.zeroWait ? 7 : 19);
                continue;
            }
            const unsigned active = !wide ? (w.waits ? 23 : w.zeroWait ? 7 : 19) : !w.waits && w.zeroWait ? 5 : 9 + 4 * w.waits;
            clocks += (w.waits & 2 ? 4 + 3 : 2 + 2) + active;
        }
        return clocks;
    }
    return 0;
}

// --- the card ---

void Pci1130::setCard(unsigned s, PcCard* card) {
    Socket& socket = sockets_[s];
    if (card == socket.card) return;
    if (socket.card) {
        PcCard* const old = socket.card;
        socket.card = nullptr;
        old->onLines(nullptr);
        old->setPower(false);
        if (socket.exca[kDetectControl] & kResetOnRemoval) {
            const uint8_t revision = socket.exca[kRevision];
            const bool before = powered(s);
            socket.exca.fill(0);
            socket.exca[kRevision] = revision;
            notePower(s, before);
        }
    }
    socket.card = card;
    socket.event |= kDetect1 | kDetect2;
    changed(s, kDetectChanged);
    if (card) {
        interrogate(s);
        card->onLines([this, s] { followPins(s); });
    }
    drivePins(s);
    driveInterrupts();
}

// CD1, CD2 and VS1 grounded, VS2 open: a 16-bit card for 5 and 3.3 V (DS table 7)
// under power it tells the voltage supplied, which apple's rom asks for again
void Pci1130::interrogate(unsigned s) {
    const unsigned volts = sockets_[s].control >> 4 & 7;
    sockets_[s].found = kSixteenBitCard | (volts == 2 ? kTakes5V : volts == 3 ? kTakes3V : kTakes5V | kTakes3V);
    sockets_[s].pins = sockets_[s].card->lines();
}

void Pci1130::drivePins(unsigned s) {
    Socket& socket = sockets_[s];
    if (!socket.card) return;
    socket.card->setReset(!(socket.exca[kGeneral] & kResetReleased));
    socket.card->setPower(powered(s));
    followPins(s);
}

void Pci1130::changed(unsigned s, uint8_t flag) {
    // a source not enabled leaves no flag (DS "ExCA card status-change register")
    sockets_[s].exca[kChange] |= flag & sockets_[s].exca[kChangeInterrupt];
}

void Pci1130::followPins(unsigned s) {
    Socket& socket = sockets_[s];
    if (!socket.card) return;
    const PcCard::Lines was = socket.pins, now = socket.card->lines();
    socket.pins = now;
    if (socket.exca[kGeneral] & kIoCard) {
        // for a 16-bit card, on both transitions (DS table 43)
        if (now.bvd1 != was.bvd1) socket.event |= kStatusChange;
        if (was.bvd1 && !now.bvd1) changed(s, kBatteryDead);
        if (was.ready && !now.ready) socket.configuration.raise(kCardControls, kCardAsked);
    } else {
        if (!was.ready && now.ready) changed(s, kReadyChanged);
        if (was.bvd1 && !now.bvd1) changed(s, kBatteryDead);
        if (was.bvd2 && !now.bvd2) changed(s, kBatteryWarning);
    }
    driveInterrupts();
}

void Pci1130::configure(PciCycle& c) {
    const unsigned s = c.address >> 8 & 7, reg = c.address & 0xFC;
    sockets_[s].configuration.access(c);
    if (!c.write) return;
    PciConfiguration& other = sockets_[s ^ 1].configuration;
    const uint32_t value = sockets_[s].configuration.get(reg);
    const auto merged = [&](uint32_t shared) { return (other.get(reg) & ~shared) | (value & shared); };
    if (reg == kSystemControl) other.set(reg, merged(kSystemShared), kSystemWritable, kSystemByOnes);
    if (reg == kCardControls) other.set(reg, merged(kControlsShared), kControlsWritable, kControlsByOnes);
    if (reg == kLegacyBase) other.set(reg, value, ~3u);
    driveInterrupts();
}

bool Pci1130::registers(unsigned s, PciCycle& c) {
    const uint32_t offset = c.address & (kWindowBytes - 1);
    if (offset < kExca) {
        const unsigned reg = offset & ~3u, shift = 8 * (offset & 3);
        if (c.write) writeSocket(s, reg, c.data << shift, lanesOf(c));
        else c.data = (socketRegister(s, reg) & lanesOf(c)) >> shift;
        return true;
    }
    if (!c.write) c.data = 0;
    for (unsigned i = 0; i < c.size; ++i) {
        const uint32_t a = offset + i;
        const unsigned reg = a == kPageRegister ? unsigned(kPage) : a - kExca;
        if (reg >= kExcaBytes) continue;
        if (c.write) writeExca(s, reg, uint8_t(c.data >> (8 * i)));
        else c.data |= uint32_t(readExca(s, reg)) << (8 * i);
    }
    return true;
}

// --- the cardbus socket registers ---

uint32_t Pci1130::socketRegister(unsigned s, unsigned reg) const {
    const Socket& socket = sockets_[s];
    switch (reg) {
        case kEvent: return socket.event;
        case kMask: return socket.mask;
        case kPresentState: {
            uint32_t v = kSupplies | (powered(s) ? kPowerCycle : 0) | socket.forced | socket.found;
            if (!socket.card) return v | kDetect2 | kDetect1;
            if (socket.pins.ready) v |= kReadyLine;
            if ((socket.exca[kGeneral] & kIoCard) && !socket.pins.bvd1) v |= kStatusChange;
            return v;
        }
        case kControl: return socket.control;
        case kPowerManagement: return socket.power;
    }
    return 0;
}

void Pci1130::writeSocket(unsigned s, unsigned reg, uint32_t v, uint32_t lanes) {
    Socket& socket = sockets_[s];
    const auto write = [&](uint32_t& r, uint32_t writable) { r = (r & ~(lanes & writable)) | (v & lanes & writable); };
    switch (reg) {
        case kEvent: socket.event &= ~(v & lanes & kEvents); break;
        case kMask: write(socket.mask, kEvents); break;
        // bits 0 to 3 raise events, the rest write the present state (DS table 46)
        case kForce:
            socket.event |= v & lanes & kEvents;
            write(socket.forced, kForcedState);
            // the interrogation again (DS table 46, CVSTEST)
            if ((v & lanes & kVoltageTest) && socket.card) {
                interrogate(s);
                socket.forced &= kBadVoltage;
            }
            break;
        case kControl: {
            const bool before = powered(s);
            write(socket.control, kControlWritable);
            // the bridge has no X.X or Y.Y volts to give
            const unsigned volts = socket.control >> 4 & 7;
            socket.forced = (socket.forced & ~kBadVoltage) | (volts == 4 || volts == 5 ? kBadVoltage : 0);
            notePower(s, before);
            drivePins(s);
            break;
        }
        case kPowerManagement: write(socket.power, kPowerWritable); break;
    }
    driveInterrupts();
}

// 5 or 3.3 V asked for through either register set
bool Pci1130::powered(unsigned s) const {
    const unsigned volts = sockets_[s].control >> 4 & 7;
    return volts == 2 || volts == 3 || (sockets_[s].exca[kPower] & 0x10);
}

void Pci1130::notePower(unsigned s, bool before) {
    if (powered(s) != before) sockets_[s].event |= kPowerCycle;
}

// --- the ExCA registers ---

uint8_t Pci1130::excaRegister(unsigned s, unsigned reg) const {
    const Socket& socket = sockets_[s];
    if (reg == kStatus) {
        const uint8_t power = powered(s) ? kPowerOnStatus : 0;
        if (!socket.card) return kEmptyStatus | power;
        const PcCard::Lines& p = socket.pins;
        return uint8_t(power | kCardIn | (p.ready ? kReadyPin : 0) | (p.writeProtect ? kProtectPin : 0) |
                       (p.bvd1 ? kBvd1Pin : 0) | (p.bvd2 ? kBvd2Pin : 0));
    }
    // the voltage sense pins: open is high
    if (reg == kDetectControl) return uint8_t((socket.exca[reg] & 0x3F) | kVoltageSense2 | (socket.card ? 0 : kVoltageSense1));
    return socket.exca[reg];
}

uint8_t Pci1130::readExca(unsigned s, unsigned reg) {
    const uint8_t v = excaRegister(s, reg);
    // a read clears the flags unless the global control asks for ones (DS table 33)
    if (reg == kChange && v && !(sockets_[s].exca[kGlobalControl] & kClearByOnes)) {
        sockets_[s].exca[kChange] = 0;
        driveInterrupts();
    }
    return v;
}

void Pci1130::writeExca(unsigned s, unsigned reg, uint8_t v) {
    Socket& socket = sockets_[s];
    switch (reg) {
        case kRevision:
            if (!(socket.configuration.get(kSystemControl) & kRevisionReadOnly)) socket.exca[reg] = 0x80 | (v & 0x3F);
            return;
        case kStatus: return;
        case kChange:
            if (socket.exca[kGlobalControl] & kClearByOnes) socket.exca[reg] &= uint8_t(~v);
            break;
        case kPower: {
            const bool before = powered(s);
            socket.exca[reg] = v & 0x9B;
            notePower(s, before);
            drivePins(s);
            break;
        }
        case kGeneral:
            socket.exca[reg] = v;
            drivePins(s);
            break;
        case kDetectControl:
            if (v & kSoftwareDetect) changed(s, kDetectChanged);
            socket.exca[reg] = v & 0x12;
            break;
        default: socket.exca[reg] = v; break;
    }
    driveInterrupts();
}

// --- the interrupts: status changes, and an i/o card's own (DS table 12) ---

void Pci1130::driveInterrupts() {
    for (unsigned s = 0; s < kSockets; ++s) {
        Socket& socket = sockets_[s];
        const uint32_t control = socket.configuration.get(kCardControls);
        const bool change = (socket.event & socket.mask) || (socket.exca[kChange] & socket.exca[kChangeInterrupt] & 0xF);
        const bool asks = socket.card && (socket.exca[kGeneral] & kIoCard) && !socket.pins.ready;
        const bool on = (control & kInterruptEnable) &&
                        (((control & kStatusChangeToPci) && change) || ((control & kFunctionalToPci) && asks));
        if (on == socket.asserted) continue;
        socket.asserted = on;
        if (interrupt_) interrupt_(s, on);
    }
}

std::string Pci1130::describe() const {
    std::string text;
    for (unsigned s = 0; s < kSockets; ++s) {
        char line[300];
        std::snprintf(line, sizeof line, "%spc card socket %u: registers at $%08X, state $%08X event $%X mask $%X control $%X, card control $%08X%s",
                      s ? "\n  " : "", s, unsigned(configuration(s, kRegisterBase)), unsigned(socketRegister(s, kPresentState)),
                      unsigned(sockets_[s].event), unsigned(sockets_[s].mask), unsigned(sockets_[s].control),
                      unsigned(configuration(s, kCardControls)), sockets_[s].asserted ? ", interrupt" : "");
        text += line;
    }
    return text;
}

}  // namespace happymac
