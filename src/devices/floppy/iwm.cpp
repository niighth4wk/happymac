// iwm.cpp - the iwm floppy disk controller
// references: IWM Design Spec 343-0041-B; Inside Macintosh Vol III "The Disk Interface"

#include "happymac/core/developer.hpp"
#include "happymac/devices/floppy/iwm.hpp"

namespace happymac {

Iwm::Iwm(std::string name, Machine& machine, unsigned registerSelectShift,
         FloppyDrive& internalDrive, FloppyDrive& externalDrive)
    : name_(std::move(name)),
      machine_(machine),
      registerShift_(registerSelectShift),
      internal_(&internalDrive),
      external_(&externalDrive) {}

void Iwm::reset(bool asserted) {
    if (!asserted) return;
    // /reset clears all state and mode bits
    for (unsigned i = 0; i < kLineCount; ++i) lines_[i] = false;
    mode_ = 0;
    strobeRaisedAt_ = 0;
    data_ = 0;
    latchedSerial_ = 0;
    clearPending_ = false;
    clearAt_ = 0;
    writeBuffer_ = 0;
    writeBufferFull_ = false;
    writeShift_ = 0;
    writeBitsLeft_ = 0;
    underrun_ = false;
    writeState_ = false;
    nextBitTick_ = 0;
    internal_->setEnabled(false);
    external_->setEnabled(false);
    internal_->setWriting(false);
    external_->setWriting(false);
}

FloppyDrive& Iwm::currentDrive() {
    // one enable at a time; drive-sel picks it
    const bool enable = lines_[kLineEnable];
    const bool external = lines_[kLineSelect];
    internal_->setEnabled(enable && !external);
    external_->setEnabled(enable && external);
    return external ? *external_ : *internal_;
}

void Iwm::advanceMechanisms() {
    // catch the drives up before anything changes
    const Tick now = machine_.scheduler().now();
    const Hertz master = machine_.clock().masterRate();
    const unsigned side = selectLevel() ? 1u : 0u;
    internal_->setSide(side);
    external_->setSide(side);
    // the mode in force until now chose the read windows
    const GcrSeparator windows = readSeparator();
    internal_->setReadSeparator(windows);
    external_->setReadSeparator(windows);
    // lay down what the head wrote meanwhile
    advanceWrite(now, master);
    internal_->advanceTo(now, master);
    external_->advanceTo(now, master);
}

void Iwm::access(BusCycle& cycle, Address deviceAddress) {
    // not a register access
    if (cycle.kind == AccessKind::InterruptAck) return;

    const unsigned which = (deviceAddress >> registerShift_) & 0xFu;

    advanceMechanisms();

    // any byte access throws the switch (IM III)
    const bool a0 = (which & 1u) != 0;
    setLine(which >> 1, a0);

    currentDrive();

    if (cycle.kind == AccessKind::Write) {
        // L6 and L7 set with A0 high writes (sheet 10)
        if (a0 && lines_[kLineQ6] && lines_[kLineQ7]) {
            if (!lines_[kLineEnable]) {
                mode_ = static_cast<uint8_t>(cycle.data) & kModeMask;
            } else {
                // a later write replaces an untaken one
                writeBuffer_ = static_cast<uint8_t>(cycle.data);
                writeBufferFull_ = true;
                ++nibblesAccepted_;
            }
        }
        cycle.completeWrite();
        return;
    }

    // A0 low reads; a read with A0 high is undriven
    if (a0) {
        cycle.termination = Termination::Dtack;
        return;
    }

    const bool q6 = lines_[kLineQ6];
    const bool q7 = lines_[kLineQ7];

    // the spec's register select table
    if (!q7 && !q6) {
        if (!lines_[kLineEnable]) {
            // 000 reads all ones
            cycle.completeRead(BusData(0xFFu));
            return;
        }
        cycle.completeRead(static_cast<BusData>(readDataRegister()));
        return;
    }
    if (!q7 && q6) {
        cycle.completeRead(static_cast<BusData>(statusRegister()));
        return;
    }
    if (q7 && !q6) {
        cycle.completeRead(static_cast<BusData>(handshakeRegister()));
        return;
    }

    // L7 and L6 set: a write state, bus undriven (GMFH ch.3)
    cycle.termination = Termination::Dtack;
}

uint8_t Iwm::readDataRegister() {
    // latch each nibble the drive completes
    const Tick now = machine_.scheduler().now();
    FloppyDrive& drive = selectedDrive();

    if (clearPending_ && now >= clearAt_) {
        data_ = 0;
        clearPending_ = false;
    }
    ++dataReads_;
    const uint64_t serial = drive.nibbleSerial();
    if (serial != latchedSerial_) {
        if (serial > latchedSerial_ + 1)
            nibblesMissed_ += serial - latchedSerial_ - 1;
        latchedSerial_ = serial;
        data_ = drive.completedNibble();
        clearPending_ = false;
    }

    const uint8_t value = data_;
    // a valid read clears the register 14 fclk later
    if (value & 0x80u) {
        ++validReads_;
        if (clearPending_) ++nibblesReadTwice_;
    }
    if ((value & 0x80u) && !clearPending_) {
        clearPending_ = true;
        // counted in the chip's own fclk
        clearAt_ = now + Tick(machine_.clock().masterRate()) *
                             kDataClearFclkPeriods / fclk_;
    }
    return value;
}

uint8_t Iwm::statusRegister() {
    uint8_t status = 0;
    // bit 7 is the drive's sense line
    if (selectedDrive().sense(driveRegisterAddress())) status |= kStatusSense;
    // bit 6 always 0; bit 5 a drive enabled
    if (lines_[kLineEnable]) status |= kStatusEnable;
    // bits 0-4 echo the mode register
    status |= static_cast<uint8_t>(mode_ & kModeMask);
    return status;
}

uint8_t Iwm::handshakeRegister() const {
    // bits 0-5 read as ones (sheet 11)
    uint8_t value = kHandshakeReserved;
    if (writeState_ && !underrun_) value |= kHandshakeWriteState;
    // bit 7 set while the buffer is empty
    if (!writeBufferFull_) value |= kHandshakeReady;
    return value;
}

Tick Iwm::bitCellTicks(Hertz master) const {
    const unsigned periods = bitCellFclkPeriods(mode_);
    return Tick(master) * periods / fclk_;
}

void Iwm::setWriteState(bool active) {
    writeState_ = active;
    if (active) {
        // first load 7 clk after the write starts (sheet 4)
        const Hertz master = machine_.clock().masterRate();
        const unsigned clkDivisor = (mode_ & kModeFast) ? 1u : 2u;
        const Tick offset = Tick(master) * kWriteStartClks * clkDivisor / fclk_;
        nextBitTick_ = machine_.scheduler().now() + offset;
        writeBitsLeft_ = 0;
        writeShift_ = 0;
        ++writeStateEntries_;
        // underrun cleared on entering the write state
        underrun_ = false;
    }
    internal_->setWriting(active);
    external_->setWriting(active);
}

void Iwm::loadWriteShift() {
    if (writeBufferFull_) {
        writeShift_ = writeBuffer_;
        writeBufferFull_ = false;
    } else {
        // an underrun shifts out zeros
        underrun_ = true;
        ++underruns_;
        writeShift_ = 0;
    }
    writeBitsLeft_ = 8;
}

void Iwm::advanceWrite(Tick now, Hertz master) {
    if (!writeState_) return;
    const Tick period = bitCellTicks(master);
    if (period == 0 || now < nextBitTick_) return;

    // long gaps only overwrite, so skip ahead
    const Tick behind = now - nextBitTick_;
    if (behind / period > kMaxWriteBitsPerAdvance)
        nextBitTick_ = now - period * kMaxWriteBitsPerAdvance;

    FloppyDrive& drive = selectedDrive();
    while (nextBitTick_ <= now) {
        drive.advanceTo(nextBitTick_, master);
        if (writeBitsLeft_ == 0) loadWriteShift();
        // msb first; a 1 is a transition
        const bool one = (writeShift_ & 0x80u) != 0;
        writeShift_ = static_cast<uint8_t>(writeShift_ << 1);
        --writeBitsLeft_;
        drive.writeCell(one);
        ++cellsWritten_;
        nextBitTick_ += period;
    }
}

void Iwm::setLine(unsigned which, bool level) {
    const bool previous = lines_[which];
    lines_[which] = level;
    if (previous == level) return;

    // a twiggy's stepper phases are these lines
    if (which <= kLineLstrb)
        selectedDrive().stateLinesChanged(
            lines_[kLineCa0], lines_[kLineCa1], lines_[kLineCa2],
            lines_[kLineLstrb], machine_.scheduler().now());

    // L7 rising with motor-on starts a write (sheet 4)
    if (which == kLineQ7) {
        if (level && lines_[kLineEnable]) setWriteState(true);
        else if (!level && writeState_) setWriteState(false);
        return;
    }
    // motor-on falling ends a write
    if (which == kLineEnable && !level && writeState_) setWriteState(false);

    if (which == kLineLstrb) {
        if (level) {
            strobeRaisedAt_ = machine_.scheduler().now();
            return;
        }
        // lstrb fell; its width tells write from eject
        const Tick held = machine_.scheduler().now() - strobeRaisedAt_;
        // the write address is SEL, CA1 and CA0
        const unsigned writeRegister =
            (unsigned(selectLevel()) << 2) |
            (unsigned(lines_[kLineCa1]) << 1) | unsigned(lines_[kLineCa0]);
        selectedDrive().strobe(writeRegister, lines_[kLineCa2], held,
                               machine_.clock().masterRate());
        return;
    }
}

Iwm::~Iwm() {
    if (developerSetting("HAPPYMAC_IWM_STATS") && validReads_ != 0)
        std::fprintf(stderr,
                     "[iwm] %llu data register read(s), %llu returned a nibble, "
                     "%llu of them again before it cleared, %llu nibble(s) missed\n",
                     dataReads_, validReads_, nibblesReadTwice_, nibblesMissed_);
}

}  // namespace happymac
