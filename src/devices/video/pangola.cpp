// pangola.cpp - pangola, the powerbook 165c/180c video bridge
// references: PowerBook 165c and 180c Developer Notes; WD90C26A data book

#include "happymac/devices/video/pangola.hpp"

namespace happymac {

namespace {
// controller memory repeats every 512 KB
constexpr uint32_t kControllerMemoryMask = Wd90c26::kVideoRamBytes - 1u;
}  // namespace

void Pangola::access(BusCycle& c, Address a) {
    if (c.kind == AccessKind::InterruptAck) return;
    const bool write = c.kind == AccessKind::Write;
    // a wide cycle, byte by byte, msb first
    auto lanes = [&](auto&& byte) {
        BusData out = 0;
        for (unsigned i = 0; i < c.size; ++i) {
            const unsigned shift = 8u * (c.size - 1u - i);
            out = (out << 8) | byte(a + i, uint8_t(c.data >> shift));
        }
        return out;
    };

    if (a >= kDeclarationRomBase) {
        if (a + c.size > kDeclarationRomBase + kDeclarationRomBytes) return;
        if (write) {
            c.completeWrite();
            return;
        }
        c.completeRead(lanes([&](Address at, uint8_t) { return rom_[at - kDeclarationRomBase]; }));
        return;
    }
    if (a < kFrameBufferWindow) {
        if (a + c.size > kFrameBufferWindow) return;
        bool driven = true;
        const BusData v = lanes([&](Address at, uint8_t in) -> uint8_t {
            if (write) {
                writeFrameBuffer(at, in);
                return 0;
            }
            uint8_t b = 0;
            if (!readFrameBuffer(at, b)) driven = false;
            return b;
        });
        if (write) c.completeWrite();
        else if (driven) c.completeRead(v);
        else c.termination = Termination::Dtack;  // acknowledged, nothing driven
        return;
    }
    if (a >= kIoBase && a < kIoBase + kIoBytes) {
        if (a + c.size > kIoBase + kIoBytes) return;
        const BusData v = lanes([&](Address at, uint8_t in) -> uint8_t {
            const uint16_t port = uint16_t(at - kIoBase);
            if (write) {
                wd_.writePort(port, in);
                return 0;
            }
            return wd_.readPort(port);
        });
        if (write) c.completeWrite();
        else c.completeRead(v);
        return;
    }
    const Address reg = a & kRegisterSelect;
    if (reg == kControl || reg == kSecondRegister) {
        uint16_t& held = reg == kControl ? control_ : second_;
        // an even byte is a word register's high half
        uint16_t next = held;
        const BusData v = lanes([&](Address at, uint8_t in) -> uint8_t {
            const bool high = (at & 1u) == 0;
            if (write) {
                next = high ? uint16_t((next & 0x00FFu) | in << 8) : uint16_t((next & 0xFF00u) | in);
                return 0;
            }
            return uint8_t(high ? held >> 8 : held);
        });
        if (!write) {
            c.completeRead(v);
            return;
        }
        if (reg == kControl) writeControl(next);
        else second_ = next;
        c.completeWrite();
        return;
    }
    // anything else: no acknowledge
    c.termination = Termination::Berr;
}

void Pangola::writeControl(uint16_t value) {
    control_ = value;
    // bit 0 is the controller's reset
    wd_.setReset((value & kControllerReset) != 0);
}

// one quickdraw byte is 8 / depth controller bytes
bool Pangola::readFrameBuffer(Address offset, uint8_t& value) {
    const unsigned depth = bitsPerPixel();
    const unsigned pixels = 8u / depth;
    const uint8_t mask = uint8_t((1u << depth) - 1u);
    const uint32_t first = uint32_t(offset) * pixels;
    unsigned v = 0;
    for (unsigned i = 0; i < pixels; ++i) {
        uint8_t b = 0;
        if (!wd_.readMemory((first + i) & kControllerMemoryMask, b)) return false;
        v = (v << depth) | (b & mask);
    }
    value = uint8_t(v);
    return true;
}

void Pangola::writeFrameBuffer(Address offset, uint8_t value) {
    const unsigned depth = bitsPerPixel();
    const unsigned pixels = 8u / depth;
    const uint8_t mask = uint8_t((1u << depth) - 1u);
    const uint32_t first = uint32_t(offset) * pixels;
    for (unsigned i = 0; i < pixels; ++i) {
        const unsigned shift = 8u - depth * (i + 1u);
        wd_.writeMemory((first + i) & kControllerMemoryMask, uint8_t((value >> shift) & mask));
    }
}

}  // namespace happymac
