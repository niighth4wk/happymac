// ohare_ide.hpp - an ide channel of o'hare: the drive's registers, their timing and its dma
// references: ROM 6F5724C0's Open Firmware "ATA" node for the map; Heathrow ERS 0.3 8.5 for the timing register;
//             Power Macintosh 6500 schematic 051-0577

#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/controllers/dbdma.hpp"
#include "happymac/devices/ide/ata_disk.hpp"

namespace happymac {

// $00-$70 the command block, a register every 16 bytes; $160 device control; $200 the timing register
class OHareIde : public Device {
public:
    static constexpr unsigned kStride = 0x10, kDeviceControl = 0x160, kTiming = 0x200;
    // every timer at its longest, the extra wait state on (ERS 8.5.1)
    static constexpr uint32_t kTimingDefault = 1u << 10;

    explicit OHareIde(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }

    void attachDrive(AtaDisk* drive) { drive_ = disk_ = drive; }
    // a drive without dma: an atapi one
    void attachDrive(AtaDevice* drive) {
        drive_ = drive;
        disk_ = nullptr;
    }
    // feature control's enable: off, the channel's pins float
    void enable(bool on) { enabled_ = on; }
    void reset(bool asserted) override {
        if (asserted) timing_ = kTimingDefault;
    }
    uint32_t timing() const { return timing_; }

    // pci clocks a register cycle takes: access, recovery and the extra state; a timer of 0 is 32
    unsigned pioClocks() const {
        return timer(0) + timer(5) + (timing_ >> 10 & 1u);
    }
    // and a dma word's
    unsigned dmaClocks() const { return timer(11) + timer(16); }

    // the data is little endian here, as the pci bus has it
    void access(BusCycle& c, Address a) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const bool write = c.kind == AccessKind::Write;
        const unsigned reg = unsigned(a) & 0xFFC, lane = unsigned(a) & 3;
        if (reg == kTiming) {
            const unsigned size = std::min(c.size, 4u), shift = 8 * lane;
            const uint32_t lanes = size == 4 ? ~0u : (1u << (8 * size)) - 1;
            if (write) {
                timing_ = (timing_ & ~(lanes << shift)) | ((uint32_t(c.data) & lanes) << shift);
                c.completeWrite();
            } else {
                c.completeRead(BusData(timing_ >> shift & lanes));
            }
            return;
        }
        const bool control = reg == kDeviceControl, block = reg < 8 * kStride && reg % kStride == 0;
        const unsigned da = control ? unsigned(AtaDisk::kAlternateStatus) : reg / kStride;
        AtaDevice* drive = enabled_ && lane < 2 && (control || block) ? drive_ : nullptr;
        const bool data = block && da == AtaDisk::kData && lane == 0 && c.size >= 2;
        if (write) {
            if (drive && data) {
                for (unsigned i = 0; i < c.size / 2; ++i) drive->writeData(uint16_t(c.data >> (16 * i)));
            } else if (drive && lane == 0) {
                drive->writeRegister(control, da, uint8_t(c.data));
            }
            c.completeWrite();
            return;
        }
        // no pull-ups on DD15-DD0 (schematic 051-0577 sheet 10): undriven they rest low, so an
        // empty channel is not busy, which the 6500's Open Firmware waits for without end
        uint32_t v = 0;
        if (drive && data) {
            v = 0;
            for (unsigned i = 0; i < c.size / 2; ++i) {
                uint16_t w = 0xFFFF;
                drive->readData(w);
                v |= uint32_t(w) << (16 * i);
            }
        } else if (drive && lane == 0) {
            uint8_t b = 0xFF;
            if (drive->readRegister(control, da, b)) v = b;
        }
        if (c.size < 4) v &= (1u << (8 * c.size)) - 1;
        c.completeRead(BusData(v));
    }

    // one word by dma, either way; false when the drive or the channel has none to move.
    // a list may split a word: its second byte waits in the channel for the next command
    bool moveWord(DbdmaChannel& channel) {
        if (!disk_ || !enabled_) return false;
        std::optional<uint8_t>& held = channel.held();
        if (channel.receives() && held) {
            const uint8_t b = *held;
            held.reset();
            return channel.put(&b, 1);
        }
        if (!disk_->dmaRequest()) return false;
        uint8_t b[2] = {};
        if (channel.sends()) {
            if (held) {
                b[0] = *held;
                if (!channel.take(b + 1, 1)) return false;
                held.reset();
            } else if (channel.left() == 1 && !channel.lastOfRecord()) {
                if (!channel.take(b, 1)) return false;
                held = b[0];
                return true;
            } else if (!channel.take(b, std::min(channel.left(), 2u))) {
                return false;
            }
            disk_->writeData(uint16_t(b[0] | b[1] << 8));
            return true;
        }
        if (!channel.receives()) return false;
        uint16_t w = 0;
        if (!disk_->readData(w)) return false;
        b[0] = uint8_t(w);
        b[1] = uint8_t(w >> 8);
        const unsigned n = std::min(channel.left(), 2u);
        if (n == 1 && !channel.lastOfRecord()) held = b[1];
        return channel.put(b, n);
    }

private:
    unsigned timer(unsigned shift) const {
        const unsigned v = timing_ >> shift & 0x1F;
        return v ? v : 32;
    }

    std::string name_;
    AtaDevice* drive_ = nullptr;
    AtaDisk* disk_ = nullptr;  // the same drive, where it has dma
    bool enabled_ = false;
    uint32_t timing_ = kTimingDefault;
};

}  // namespace happymac
