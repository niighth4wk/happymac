// swim.cpp - the swim floppy controller: an iwm, an ism, and the switch
// references: SWIM Chip User's Reference rev 1.5; SWIM2 ERS rev 3.1

#include "happymac/devices/floppy/swim.hpp"

namespace happymac {

namespace {

// 16 slots per mfm byte, 128-bit math
Tick byteTicks(Hertz master) {
    return Tick(master) * MfmDisk::kSlotsPerByte / 1'000'000u;
}

}  // namespace

Swim::Swim(std::string name, Machine& machine, unsigned registerSelectShift,
           FloppyDrive& internalDrive, FloppyDrive& externalDrive,
           Generation generation)
    : name_(std::move(name)),
      machine_(machine),
      registerShift_(registerSelectShift),
      internal_(&internalDrive),
      external_(&externalDrive),
      iwm_(name_ + " (IWM)", machine, registerSelectShift, internalDrive,
           externalDrive),
      swim2_(generation == Generation::Swim2) {
    iwm_.setFclk(Iwm::kC16mFclk);
    if (swim2_) { ism_ = true; mode_ = kModeIsm; }
}

void Swim::reset(bool asserted) {
    iwm_.reset(asserted);
    if (!asserted) return;
    // registers reset to zero, phase to $F0 (pages 12, 21-23)
    ism_ = false;
    unlock_ = 0;
    mode_ = 0;
    if (swim2_) {
        // a swim ii resets into the ism, bit 6 set
        ism_ = true;
        mode_ = kModeIsm;
    }
    setup_ = 0;
    phase_ = kPhaseReset;
    error_ = 0;
    iwmConfig_ = 0;
    for (unsigned i = 0; i < kParameterBytes; ++i) parameters_[i] = 0;
    parameterAt_ = 0;
    clearFifo();
    writeCount_ = 0;
    crcPending_ = false;
    pendingCrcLow_ = 0;
    writePrevBit_ = false;
    writing_ = false;
    nextByteTick_ = 0;
    strobeHigh_ = false;
    strobeRaisedAt_ = 0;
    serialValid_ = false;
}

FloppyDrive& Swim::currentDrive() {
    // mode bits 1, 2 and 7 enable the drives (page 23)
    const bool second = (mode_ & kModeEnableDrive2) != 0;
    return second ? *external_ : *internal_;
}

void Swim::applyEnables() {
    const bool motor = (mode_ & kModeMotorOn) != 0;
    const bool one = motor && (mode_ & kModeEnableDrive1) != 0;
    const bool two = motor && (mode_ & kModeEnableDrive2) != 0;
    internal_->setEnabled(one);
    external_->setEnabled(two);
}

unsigned Swim::driveRegisterAddress() const {
    // SEL from setup bit 0 and mode bit 5, else the via
    const bool sel = (swim2_ || (setup_ & kSetupHdSelOutput) || selFromHdsel_)
                         ? ((mode_ & kModeHdSel) != 0)
                         : (select_ ? select_->level() : false);
    return (unsigned((phase_ >> 2) & 1u) << 3) |
           (unsigned((phase_ >> 1) & 1u) << 2) |
           (unsigned(phase_ & 1u) << 1) | unsigned(sel);
}

void Swim::clearFifo() {
    fifoCount_ = 0;
    // one fifo serves reads and writes
    writeCount_ = 0;
    crcPending_ = false;
    // clearing the fifo sets the crc to ones (pages 9, 23)
    crc_ = 0xFFFF;
    lastWrittenWasMark_ = false;
    hunting_ = true;
    serialValid_ = false;
    delivered_ = 0;
}

void Swim::raiseError(uint8_t bit) {
    // the first error bit locks the register
    if (error_ != 0) return;
    error_ = bit;
    // an error clears action only in write mode
    if (mode_ & kModeWrite) mode_ = static_cast<uint8_t>(mode_ & ~kModeAction);
}

void Swim::selectIsm(bool ism) {
    if (ism_ == ism) return;
    ism_ = ism;
    if (ism) {
        ++unlocks_;
        // phase levels carry over from the iwm (page 21)
        const uint8_t levels = static_cast<uint8_t>(
            (iwm_.line(Iwm::kLineCa0) ? 1u : 0u) |
            (iwm_.line(Iwm::kLineCa1) ? 2u : 0u) |
            (iwm_.line(Iwm::kLineCa2) ? 4u : 0u) |
            (iwm_.line(Iwm::kLineLstrb) ? 8u : 0u));
        phase_ = static_cast<uint8_t>(kPhaseReset | levels);
        strobeHigh_ = iwm_.line(Iwm::kLineLstrb);
        mode_ = kModeIsm;
        setup_ = 0;
        error_ = 0;
        parameterAt_ = 0;
        clearFifo();
        applyEnables();
    }
    unlock_ = 0;
}

bool Swim::dmaRequest() {
    if (!ism_) return false;
    advance();
    if (!(mode_ & kModeAction)) return false;
    if (mode_ & kModeWrite) return writeCount_ < kFifoBytes;
    return fifoCount_ != 0;
}

void Swim::advance() {
    const Tick now = machine_.scheduler().now();
    const Hertz master = machine_.clock().masterRate();

    const unsigned side = (driveRegisterAddress() & 1u) ? 1u : 0u;
    internal_->setSide(side);
    external_->setSide(side);

    FloppyDrive& drive = currentDrive();

    // --- write side ---

    const bool wantWrite = (mode_ & kModeAction) && (mode_ & kModeWrite);
    if (wantWrite && !writing_) {
        drive.setWriting(true);
        writing_ = true;
        writePrevBit_ = false;
        nextByteTick_ = now;
    } else if (!wantWrite && writing_) {
        drive.setWriting(false);
        writing_ = false;
    }
    if (writing_) {
        const Tick per = byteTicks(master);
        // cap the catch-up, as the iwm does
        unsigned guard = MfmDisk::kSectorsDoubleDensity * 700u;
        while (per != 0 && now >= nextByteTick_ && guard-- != 0) {
            // the crc's second byte goes out next
            WriteEntry entry;
            if (crcPending_) {
                entry = WriteEntry{pendingCrcLow_, false, false};
                crcPending_ = false;
            } else {
                if (writeCount_ == 0) {
                    // an empty buffer is an underrun
                    raiseError(kErrorUnderrun);
                    drive.setWriting(false);
                    writing_ = false;
                    break;
                }
                entry = writeFifo_[0];
                for (unsigned i = 1; i < writeCount_; ++i)
                    writeFifo_[i - 1] = writeFifo_[i];
                --writeCount_;
            }

            uint8_t value = entry.value;
            if (gcrWrites()) {
                // gcr nibbles go out raw, msb first
                for (unsigned k = 0; k < 8; ++k)
                    drive.writeCell(((value >> (7u - k)) & 1u) != 0);
                nextByteTick_ += per;
                continue;
            }
            const bool mark = entry.mark;
            if (entry.crc) {
                // crc bytes are taken as the entry is reached
                value = static_cast<uint8_t>(crc_ >> 8);
                pendingCrcLow_ = static_cast<uint8_t>(crc_);
                crcPending_ = true;
            }
            // mfm: data pulse for 1, clock between zeros
            unsigned dropped = 8;
            if (mark) {
                for (unsigned i = 0; i + 3 < 8; ++i) {
                    bool zeros = true;
                    for (unsigned j = 0; j < 4; ++j)
                        if ((value >> (7u - (i + j))) & 1u) { zeros = false; break; }
                    if (zeros) { dropped = i + 2; break; }
                }
            }
            for (unsigned k = 0; k < 8; ++k) {
                const bool bit = ((value >> (7u - k)) & 1u) != 0;
                drive.writeCell(!bit && !writePrevBit_ && k != dropped);
                drive.writeCell(bit);
                writePrevBit_ = bit;
            }
            // a mark restarts the crc, by inference
            if (mark && !lastWrittenWasMark_) crc_ = 0xFFFF;
            lastWrittenWasMark_ = mark;
            crc_ = MfmDisk::crc(&value, 1, crc_);
            nextByteTick_ += per;
        }
    }

    // --- mechanisms ---

    internal_->advanceTo(now, master);
    external_->advanceTo(now, master);

    // --- read side ---

    if (!(mode_ & kModeAction) || (mode_ & kModeWrite)) return;
    // the ism decodes only the setup register's encoding
    const bool gcr = (setup_ & kSetupGcr) != 0;
    if (!drive.spinning()) return;
    if (gcr ? drive.medium() == nullptr : drive.mfmMedium() == nullptr) return;
    if (!gcr && !hunting_) { readOnGrid(drive); return; }

    const uint64_t serial = drive.nibbleSerial();
    if (!serialValid_) { serial_ = serial; serialValid_ = true; return; }
    if (serial == serial_) return;

    // every byte that passed goes into the fifo
    const uint64_t passed = serial - serial_;
    serial_ = serial;
    // a revolution is about 12,500 bytes
    constexpr uint64_t kRevolutionBound = 16384;
    const uint64_t oldest = (passed > kRevolutionBound ? kRevolutionBound : passed) - 1;
    for (uint64_t back = oldest + 1; back-- > 0;) {
        if (gcr) {
            // gcr: every nibble goes in, no marks or crc
            if (fifoCount_ >= kFifoBytes) {
                ++missed_;
                raiseError(kErrorOverrun);
                continue;
            }
            fifo_[fifoCount_].value = drive.gcrNibbleBefore(size_t(back));
            fifo_[fifoCount_].mark = false;
            fifo_[fifoCount_].crc = 0;
            ++fifoCount_;
            continue;
        }
        const MfmByte byte = drive.mfmByteBefore(size_t(back));
        // a read starts at a mark (page 8)
        if (!byte.mark) continue;
        // found: keep the chip's own byte grid from here
        hunting_ = false;
        const MfmTrack* surface = drive.mfmSurface();
        if (surface == nullptr || surface->slotCount == 0) return;
        const uint32_t at = drive.mfmSlotBefore(size_t(back));
        const uint32_t ago =
            (drive.headSlot() + surface->slotCount - at % surface->slotCount) %
            surface->slotCount;
        nextByteSlot_ = drive.mfmSlotSerial() - ago;
        previousBit_ = false;
        inMarks_ = true;
        readOnGrid(drive);
        return;
    }
}

void Swim::readOnGrid(FloppyDrive& drive) {
    const MfmTrack* surface = drive.mfmSurface();
    if (surface == nullptr || surface->slotCount == 0) return;
    const uint32_t ring = surface->slotCount;
    const uint64_t now = drive.mfmSlotSerial();
    // over a revolution behind is an overrun
    if (now > nextByteSlot_ + ring) {
        const uint64_t lost = (now - nextByteSlot_ - ring) / MfmDisk::kSlotsPerByte + 1;
        nextByteSlot_ += lost * MfmDisk::kSlotsPerByte;
        missed_ += lost;
        mfmOverruns_ += lost;
        raiseError(kErrorOverrun);
    }
    const uint32_t head = drive.headSlot();
    while (nextByteSlot_ + MfmDisk::kSlotsPerByte <= now) {
        const uint32_t behind = static_cast<uint32_t>((now - nextByteSlot_) % ring);
        MfmByte byte = surface->byteAt((head + ring - behind) % ring, previousBit_);
        nextByteSlot_ += MfmDisk::kSlotsPerByte;
        previousBit_ = (byte.value & 1u) != 0;
        // a mark counts only in the sync's run
        if (!(inMarks_ && byte.mark)) { byte.mark = false; inMarks_ = false; }
        if (fifoCount_ >= kFifoBytes) {
            // a full fifo is an overrun (bit 2)
            ++missed_;
            ++mfmOverruns_;
            raiseError(kErrorOverrun);
            continue;
        }
        crc_ = MfmDisk::crc(&byte.value, 1, crc_);
        fifo_[fifoCount_].value = byte.value;
        fifo_[fifoCount_].mark = byte.mark;
        fifo_[fifoCount_].crc = crc_;
        ++fifoCount_;
    }
}

uint8_t Swim::takeByte(bool fromMark) {
    if (fifoCount_ == 0) {
        // reading an empty fifo is an overrun
        raiseError(kErrorOverrun);
        return 0;
    }
    const Entry entry = fifo_[0];
    for (unsigned i = 1; i < fifoCount_; ++i) fifo_[i - 1] = fifo_[i];
    --fifoCount_;
    ++delivered_;
    ++mfmTaken_;
    // a mark read from the data register is an error
    if (entry.mark && !fromMark) raiseError(kErrorMarkInData);
    return entry.value;
}

uint8_t Swim::handshakeRegister() {
    uint8_t v = 0;
    if (fifoCount_ != 0 && fifo_[0].mark) v |= kHandshakeMark;
    // crc bit: crc so far is non-zero (page 25)
    if (fifoCount_ == 0 || fifo_[0].crc != 0) v |= kHandshakeCrcError;
    // rd and sense are one wire (GMFH figs 9-13, 9-14)
    const bool rd = currentDrive().senseValue(driveRegisterAddress());
    if (rd) v |= kHandshakeRdData;
    if (rd) v |= kHandshakeSense;
    // handshake bit 4 on the swim only
    if (!swim2_ && (mode_ & kModeMotorOn)) v |= kHandshakeMotorOn;
    if (error_ != 0) v |= kHandshakeError;
    // in write mode the counts are room left
    const unsigned available = (mode_ & kModeWrite)
                                   ? (kFifoBytes - writeCount_)
                                   : fifoCount_;
    if (available >= 2) v |= kHandshakeTwoBytes;
    if (available >= 1) v |= kHandshakeOneByte;
    return v;
}

void Swim::writeMode(uint8_t value, bool ones) {
    const uint8_t before = mode_;
    if (ones) mode_ = static_cast<uint8_t>(mode_ | value);
    else mode_ = static_cast<uint8_t>(mode_ & ~value);
    // a swim ii keeps mode bit 6 set
    if (swim2_) mode_ = static_cast<uint8_t>(mode_ | kModeIsm);

    // any mode access resets the parameter counter
    if (!ones) parameterAt_ = 0;

    // clear fifo acts on the falling toggle
    if ((before & kModeClearFifo) && !(mode_ & kModeClearFifo)) clearFifo();
    // a new operation empties the fifo
    if (!(before & kModeAction) && (mode_ & kModeAction)) {
        fifoCount_ = 0;
        hunting_ = true;
        serialValid_ = false;
    }
    applyEnables();
    if (!(mode_ & kModeIsm)) selectIsm(false);
}

void Swim::accessIsm(BusCycle& cycle, unsigned which) {
    advance();

    if (cycle.kind == AccessKind::Write) {
        const uint8_t value = static_cast<uint8_t>(cycle.data);
        switch (which) {
            case kWriteData:
            case kWriteMark:
                if (writeCount_ < kFifoBytes) {
                    writeFifo_[writeCount_] =
                        WriteEntry{value, which == kWriteMark, false};
                    ++writeCount_;
                } else {
                    // writing too fast is an overrun (page 24)
                    raiseError(kErrorOverrun);
                }
                break;
            case kWriteCrc:
                if (mode_ & kModeAction) {
                    // a crc write queues two crc bytes
                    if (writeCount_ < kFifoBytes) {
                        writeFifo_[writeCount_] = WriteEntry{0, false, true};
                        ++writeCount_;
                    } else {
                        raiseError(kErrorOverrun);
                    }
                } else {
                    iwmConfig_ = value;
                }
                break;
            case kWriteParameter:
                parameters_[parameterAt_] = value;
                parameterAt_ = (parameterAt_ + 1u) % parameterCount();
                break;
            case kWritePhase: {
                const bool wasHigh = strobeHigh_;
                phase_ = value;
                // phase 3 is lstrb; keep when it rose
                const bool high = (phase_ & 8u) != 0 && (phase_ & 0x80u) != 0;
                const Tick now = machine_.scheduler().now();
                if (high && !wasHigh) strobeRaisedAt_ = now;
                if (!high && wasHigh) {
                    // the write address is SEL, CA1 and CA0
                    const unsigned sel = driveRegisterAddress() & 1u;
                    const unsigned reg = (sel << 2) |
                                         (((phase_ >> 1) & 1u) << 1) |
                                         (phase_ & 1u);
                    currentDrive().strobe(reg, (phase_ & 4u) != 0,
                                          now - strobeRaisedAt_,
                                          machine_.clock().masterRate());
                }
                strobeHigh_ = high;
                break;
            }
            case kWriteSetup:
                setup_ = value;
                break;
            case kWriteModeZeroes:
                writeMode(value, false);
                break;
            case kWriteModeOnes:
                writeMode(value, true);
                break;
            default:
                // 8-15 are read-only
                break;
        }
        cycle.completeWrite();
        return;
    }

    uint8_t value = 0;
    switch (which) {
        case kReadData:
            // swim ii reads zeros with action clear
            value = (swim2_ && !(mode_ & kModeAction)) ? 0 : takeByte(false);
            break;
        case kReadMark:
            value = takeByte(true);
            break;
        case kReadError:
            // reading the error register clears it
            value = error_;
            error_ = 0;
            break;
        case kReadParameter:
            value = parameters_[parameterAt_];
            parameterAt_ = (parameterAt_ + 1u) % parameterCount();
            break;
        case kReadPhase:
            value = phase_;
            break;
        case kReadSetup:
            value = setup_;
            break;
        case kReadStatus:
            // status reads back the mode register
            value = mode_;
            break;
        case kReadHandshake:
            value = handshakeRegister();
            break;
        default:
            // 0-7 are write-only; bus undriven
            cycle.termination = Termination::Dtack;
            return;
    }
    cycle.completeRead(static_cast<BusData>(value));
}

void Swim::access(BusCycle& cycle, Address deviceAddress) {
    if (cycle.kind == AccessKind::InterruptAck) return;
    const unsigned which = (deviceAddress >> registerShift_) & 0xFu;

    if (ism_) { accessIsm(cycle, which); return; }

    // iwm mode: watch for the unlock sequence
    const bool a0 = (which & 1u) != 0;
    bool q6 = iwm_.line(Iwm::kLineQ6);
    bool q7 = iwm_.line(Iwm::kLineQ7);
    bool motor = iwm_.line(Iwm::kLineEnable);
    switch (which >> 1) {
        case Iwm::kLineQ6: q6 = a0; break;
        case Iwm::kLineQ7: q7 = a0; break;
        case Iwm::kLineEnable: motor = a0; break;
        default: break;
    }
    const bool modeWrite = cycle.kind == AccessKind::Write && a0 && q6 && q7 &&
                           !motor;
    const uint8_t written = static_cast<uint8_t>(cycle.data);

    iwm_.access(cycle, deviceAddress);

    if (!modeWrite) return;
    // unlock: bit 6 written 1, 0, 1, 1 (page 12)
    const bool bit = (written & kModeIsm) != 0;
    if (bit == unlockBit(unlock_)) {
        ++unlock_;
        if (unlock_ == kUnlockLength) selectIsm(true);
    } else {
        // a write matching step one restarts the sequence
        unlock_ = (bit == unlockBit(0)) ? 1u : 0u;
    }
}

}  // namespace happymac
