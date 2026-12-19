// new_age.cpp - new age, the nec uPD72070 in apple mode
// references: NEC uPD72070 Specification 1991; Apple NewAgeDrvr.a and NewAgeEqu.a

#include "happymac/devices/floppy/new_age.hpp"

#include <cstdio>

#include "happymac/media/gcr_codec.hpp"
#include "happymac/core/log.hpp"

namespace happymac {

namespace {

// apple-mode command bytes (spec ch. 4, NewAgeEqu.a)
enum class Command {
    ReadData, WriteData, ReadId, Recalibrate, Seek, SenseInterrupt, SenseDrive,
    Specify, Configure, Perpendicular, SelectDriveType, Enable, Motor, DriveMode,
    Eject, Format, FormatWrite, ReadTrack, RawDump, Dpll, NotInAppleMode, Unbuilt,
};

Command decode(uint8_t c) {
    if ((c & 0x1Fu) == 0x06u) return Command::ReadData;      // MT FM TB 0 0 1 1 0
    if ((c & 0x1Fu) == 0x05u) return Command::WriteData;     // MT FM TB 0 0 1 0 1
    if ((c & 0xBFu) == 0x0Au) return Command::ReadId;        // 0 FM 0 0 1 0 1 0
    if ((c & 0x7Fu) == 0x1Au) return Command::Motor;         // MO 0 0 1 1 0 1 0
    if ((c & 0x7Fu) == 0x1Bu) return Command::Enable;        // EN 0 0 1 1 0 1 1
    if ((c & 0xBFu) == 0x1Cu) return Command::DriveMode;     // 0 FM 0 1 1 1 0 0
    if ((c & 0x9Fu) == 0x0Du) return Command::Format;        // 0 FM TB 0 1 1 0 1
    if ((c & 0x9Fu) == 0x01u) return Command::FormatWrite;   // 0 FM TB 0 0 0 0 1
    if ((c & 0x9Fu) == 0x02u) return Command::ReadTrack;     // 0 FM TB 0 0 0 1 0
    if ((c & 0xBFu) == 0x1Eu) return Command::RawDump;       // 0 FM 0 1 1 1 1 0
    if ((c & 0x7Fu) == 0x0Bu) return Command::Dpll;          // DL 0 0 0 1 0 1 1
    // commands apple mode lacks (spec 1.4.1); revision unbuilt
    switch (c & 0x1Fu) {
    case 0x0C:                                               // Read Deleted Data
    case 0x11: case 0x19: case 0x1D:                         // the Scans
    case 0x16:                                               // Verify
        return Command::NotInAppleMode;
    default: break;
    }
    if ((c & 0x3Fu) == 0x09u) return Command::NotInAppleMode;  // Write Deleted Data
    if ((c & 0xBFu) == 0x8Fu) return Command::NotInAppleMode;  // Relative Seek
    if (c == 0x0E || c == 0x10) return Command::NotInAppleMode;  // Dumpreg, Version
    switch (c) {
    case 0x07: return Command::Recalibrate;
    case 0x0F: return Command::Seek;
    case 0x08: return Command::SenseInterrupt;
    case 0x04: return Command::SenseDrive;
    case 0x03: return Command::Specify;
    case 0x13: return Command::Configure;
    case 0x12: return Command::Perpendicular;
    case 0x32: return Command::SelectDriveType;
    case 0x52: return Command::Eject;
    default: return Command::Unbuilt;
    }
}

// command-phase length, command byte included
unsigned lengthOf(Command c) {
    switch (c) {
    case Command::ReadData:
    case Command::WriteData:
    case Command::ReadTrack: return 9;     // HD/DR, C, H, R, N, sectors, GSL, DTL
    case Command::RawDump: return 8;       // RDM/HD/DR, C, H, R, N, count MSB, LSB
    case Command::Format: return 6;        // HD/DR, N, SC, GAP3/sync groups, filler
    case Command::FormatWrite: return 5;   // the same without the filler byte
    case Command::Configure: return 4;
    case Command::Seek:
    case Command::Specify: return 3;
    case Command::ReadId:
    case Command::Recalibrate:
    case Command::SenseDrive:
    case Command::Perpendicular:
    case Command::SelectDriveType:
    case Command::Enable:
    case Command::Motor:
    case Command::DriveMode:
    case Command::Dpll:
    case Command::Eject: return 2;
    case Command::SenseInterrupt:
    case Command::NotInAppleMode:
    case Command::Unbuilt: return 1;
    }
    return 1;
}

constexpr unsigned kStrobeMicroseconds = 1;  // T2 1.0 us min (7.1)
// T3 72 us between steps (7.1)
constexpr unsigned kStepIntervalMicroseconds = 72;
// how often a /ready wait looks; not the chip's
constexpr unsigned kReadyLookMicroseconds = 100;

// gcr sync group, spec fig. 1.3.3
constexpr uint8_t kGcrSyncGroup[6] = {0xFF, 0x3F, 0xCF, 0xF3, 0xFC, 0xFF};

// mfm gaps, table 1.3.2.1 (1 and 2 mb rows)
constexpr unsigned kGap1Bytes = MfmDisk::kGapToFirstSectorBytes;
constexpr unsigned kGap2Bytes = MfmDisk::kIntraSectorGapBytes;
constexpr unsigned kGap4aBytes = MfmDisk::kGapToIndexBytes;

// cells the chip shifts out to the head
struct CellWriter {
    FloppyDrive& drive;
    uint64_t cells = 0;
    bool previous = false;     ///< MFM: the last data bit, for the next clock

    // eight cells, msb first
    void bits(uint8_t value) {
        for (unsigned k = 0; k < 8; ++k, ++cells) drive.writeCell(((value >> (7u - k)) & 1u) != 0);
    }
    // eight bits, then two blank self-sync cells
    void nibble(const GcrNibble& g) {
        for (unsigned k = 0; k < g.cells; ++k, ++cells)
            drive.writeCell(k < 8 && ((g.value >> (7u - k)) & 1u) != 0);
    }
    void syncGroup() { for (uint8_t b : kGcrSyncGroup) bits(b); }
    // mfm: clock between zeros; a mark drops one
    void mfm(uint8_t value, bool mark = false) {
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
            drive.writeCell(!bit && !previous && k != dropped);
            drive.writeCell(bit);
            previous = bit;
            cells += 2;
        }
    }
    void mfmRun(uint8_t value, unsigned count) { for (unsigned i = 0; i < count; ++i) mfm(value); }
};

}  // namespace

NewAge::NewAge(std::string name, Machine& machine)
    : name_(std::move(name)), machine_(machine) {
    softwareReset(true);
}

// --- the host side ------------------------------------------------------------

void NewAge::access(BusCycle& c, Address offset) {
    if (c.kind == AccessKind::InterruptAck) return;
    // any register access ends standby
    standby_ = false;
    const unsigned reg = unsigned(offset >> kRegisterShift) & 7u;
    const unsigned lane = c.size > 0 ? c.size - 1u : 0u;
    if (c.kind == AccessKind::Write) {
        const uint8_t v = uint8_t(c.data >> (8u * lane));
        if (reg == kStatus) writeRate(v);
        else if (reg == kData) writeData(v);
        else if (!(reportedUnbuilt_ & 1u)) {
            reportedUnbuilt_ |= 1u;
            Log::info("newage", "write to a register Apple mode does not have");
        }
        c.completeWrite();
        return;
    }
    uint8_t v = 0;
    if (reg == kStatus) v = status();
    else if (reg == kData) v = readData();
    else if (!(reportedUnbuilt_ & 2u)) {
        reportedUnbuilt_ |= 2u;
        Log::info("newage", "read of a register Apple mode does not have");
    }
    c.completeRead(BusData(v) << (8u * lane));
}

// STR (3.1.1); a byte is taken at once, so rqm stays high
uint8_t NewAge::status() const {
    uint8_t v = kRqm;
    switch (phase_) {
    case Phase::Command:
        if (!command_.empty()) v |= kCb;
        break;
    case Phase::Execution: {
        v |= kCb;
        // EXM and RQM while non-dma data waits
        const bool reading = op_ == Op::ReadData || op_ == Op::ReadTrack || op_ == Op::RawDump;
        if (nonDma_ && (reading || !fifo_.empty() || !heldResult_.empty())) {
            v = uint8_t(kCb | kExm | kDio);
            if (!fifo_.empty()) v |= kRqm;
        }
        break;
    }
    case Phase::Result: v |= kCb | kDio; break;
    }
    // DRVIN is low when a drive is fitted
    if (!line(0, FloppyDrive::kDrvinSelLow)) v |= kDrive0In;
    if (!line(1, FloppyDrive::kDrvinSelLow)) v |= kDrive1In;
    // DxB: a seek running or its interrupt pending
    for (unsigned n = 0; n < 2; ++n)
        if (seeking_[n] || (pending_[n].valid && pending_[n].pcn >= 0)) v |= uint8_t(1u << n);
    return v;
}

void NewAge::writeRate(uint8_t v) {
    if (v & kDrrReset) softwareReset();
    rate_ = v & 3u;
    precomp_ = (v >> 2) & 7u;
    // standby stops the drive polling until an access
    if (v & kDrrStandby) standby_ = true;
}

void NewAge::writeData(uint8_t v) {
    if (phase_ != Phase::Command) {
        if (!(reportedUnbuilt_ & 4u)) {
            reportedUnbuilt_ |= 4u;
            Log::info("newage", "data written outside the command phase; ignored");
        }
        return;
    }
    command_.push_back(v);
    if (command_.size() >= lengthOf(decode(command_[0]))) commandComplete();
}

uint8_t NewAge::readData() {
    if (phase_ == Phase::Execution && !fifo_.empty()) {
        // non-dma: the host empties the fifo (5.1.3)
        const uint8_t v = fifo_.front();
        fifo_.erase(fifo_.begin());
        if (fifo_.empty()) {
            interruptMaybeChanged();
            // the result phase follows the last byte
            if (!heldResult_.empty()) enterResult(std::move(heldResult_), true);
            heldResult_.clear();
        }
        return v;
    }
    if (phase_ != Phase::Result || resultAt_ >= result_.size()) return 0;
    const uint8_t v = result_[resultAt_++];
    // reading the result answers its interrupt
    if (resultInterrupt_) {
        resultInterrupt_ = false;
        interruptMaybeChanged();
    }
    if (resultAt_ >= result_.size()) {
        phase_ = Phase::Command;
        result_.clear();
        resultAt_ = 0;
    }
    return v;
}

void NewAge::softwareReset(bool pin) {
    ++generation_;
    phase_ = Phase::Command;
    command_.clear();
    result_.clear();
    resultAt_ = 0;
    resultInterrupt_ = false;
    pending_ = {};
    invalidPending_ = false;
    seeking_ = {};
    op_ = Op::None;
    fifo_.clear();
    heldResult_.clear();
    standby_ = false;
    // pin reset clears specify's ND; software reset keeps it
    if (pin) nonDma_ = false;
    rate_ = 0x02;                       // DRATE "10 ... Reset default"
    for (unsigned n = 0; n < 2; ++n) {
        // ENBL and the drive's mode latch survive a reset
        if (pin) {
            if (enabled_[n] && drive(n)) drive(n)->setEnabled(false);
            enabled_[n] = false;
            mfmMode_[n] = false;
        }
        cassetteSeen_[n] = false;  // a disk already in the drive is a change
        pcn_[n] = 0;
    }
    if (interruptChanged_) interruptChanged_();
    startPolling();
}

void NewAge::enterResult(std::vector<uint8_t> bytes, bool interrupt) {
    phase_ = Phase::Result;
    result_ = std::move(bytes);
    resultAt_ = 0;
    command_.clear();
    // results that carry status interrupt
    resultInterrupt_ = interrupt;
    interruptMaybeChanged();
}

void NewAge::queueStatus(unsigned n, uint8_t st0, int pcn) {
    pending_[n & 1u] = Pending{true, st0, pcn};
    interruptMaybeChanged();
}

void NewAge::interruptMaybeChanged() {
    if (interruptChanged_) interruptChanged_();
}

// --- the drive lines ------------------------------------------------------------

bool NewAge::line(unsigned n, unsigned registerAddress) const {
    const FloppyDrive* d = drive(n);
    if (d == nullptr) return true;
    return d->sense(registerAddress);
}

void NewAge::strobe(unsigned n, unsigned writeRegister, bool value) {
    FloppyDrive* d = drive(n);
    if (d == nullptr) return;
    d->advanceTo(machine_.scheduler().now(), masterRate());
    d->strobe(writeRegister, value, microseconds(kStrobeMicroseconds), masterRate());
}

// ST3 (3.1.12); its drive addresses are unsourced
uint8_t NewAge::senseDriveStatus(unsigned n) const {
    if (FloppyDrive* d = drive(n)) d->advanceTo(machine_.scheduler().now(), masterRate());
    uint8_t v = 0;
    auto put = [&](unsigned bit, bool level) { if (level) v = uint8_t(v | (1u << bit)); };
    put(7, line(n, FloppyDrive::kDrvin));            // twoMegAdr, SonyEqu.a
    put(6, line(n, FloppyDrive::kWrtprt));
    put(5, line(n, FloppyDrive::kReady));
    put(4, line(n, FloppyDrive::kTk0));
    put(3, line(n, kSuperDriveSense));               // mfmDrvAdr: "1=SuperDrive"
    // mode id, select media, /mfm mode: undriven, read 1
    put(2, true);
    put(1, true);
    put(0, true);
    return v;
}

uint8_t NewAge::st0Lines(unsigned n) const {
    uint8_t v = uint8_t(n & 1u);
    if (line(n, FloppyDrive::kReady)) v |= kSt0NotReady;
    if (line(n, FloppyDrive::kCstin)) v |= kSt0NoCassette;
    return v;
}

// --- commands -------------------------------------------------------------------

void NewAge::commandComplete() {
    const std::vector<uint8_t> cmd = command_;
    const Command which = decode(cmd[0]);
    const unsigned n = cmd.size() > 1 ? (cmd[1] & 1u) : 0u;
    switch (which) {
    case Command::SenseInterrupt: {
        // one byte after a change or invalid, else two
        if (invalidPending_) {
            invalidPending_ = false;
            enterResult({kIcInvalid}, false);
            break;
        }
        for (unsigned u = 0; u < 2; ++u) {
            if (!pending_[u].valid) continue;
            const Pending p = pending_[u];
            pending_[u] = {};
            if (p.pcn >= 0) enterResult({p.st0, uint8_t(p.pcn)}, false);
            else enterResult({p.st0}, false);
            return;
        }
        enterResult({kIcInvalid}, false);
        break;
    }
    case Command::SenseDrive:
        // no interrupt: the driver reads ST3 directly
        enterResult({senseDriveStatus(n)}, false);
        break;
    case Command::Specify:
        // ND set: data by interrupt, not dma
        nonDma_ = (cmd[2] & 1u) != 0;
        command_.clear();
        break;
    case Command::Configure:
    case Command::Perpendicular:
        command_.clear();
        break;
    case Command::SelectDriveType:
        // drvApple is 3; standard modes not built
        if ((cmd[1] & 3u) != 3u) Log::info("newage", "a standard drive interface asked for, not built");
        command_.clear();
        break;
    case Command::Enable: {
        // an interrupt at once; no drive status checked
        const bool on = (cmd[0] & 0x80u) != 0;
        enabled_[n] = on;
        if (FloppyDrive* d = drive(n)) {
            d->advanceTo(machine_.scheduler().now(), masterRate());
            d->setEnabled(on);
        }
        command_.clear();
        queueStatus(n, uint8_t(kIcNormal | (n & 1u)));
        break;
    }
    case Command::Motor: {
        // motor off reads /ready once, no wait
        const bool on = (cmd[0] & 0x80u) != 0;
        strobe(n, FloppyDrive::kWriteMotorOn, !on);
        command_.clear();
        if (!on) { queueStatus(n, uint8_t(kIcNormal | st0Lines(n))); break; }
        phase_ = Phase::Execution;
        unit_ = n;
        awaitReady(kMotorMilliseconds, [this](bool ok) {
            phase_ = Phase::Command;
            // /ready not within 1 s: abnormal, EC
            queueStatus(unit_, ok ? uint8_t(kIcNormal | st0Lines(unit_))
                                  : uint8_t(kIcAbnormal | kSt0EquipmentCheck | st0Lines(unit_)));
        });
        break;
    }
    case Command::DriveMode: {
        // mfm/gcr mode is drive register 101 (SonyEqu.a)
        const bool mfm = (cmd[0] & 0x40u) != 0;
        mfmMode_[n] = mfm;
        strobe(n, kModeLatch, !mfm);
        command_.clear();
        phase_ = Phase::Execution;
        unit_ = n;
        awaitReady(kDriveModeMilliseconds, [this](bool ok) {
            phase_ = Phase::Command;
            queueStatus(unit_, ok ? uint8_t(kIcNormal | st0Lines(unit_))
                                  : uint8_t(kIcAbnormal | kSt0EquipmentCheck | st0Lines(unit_)));
        });
        break;
    }
    case Command::Dpll:
        // no /dpll address is known, so nothing strobed
        command_.clear();
        queueStatus(n, uint8_t(kIcNormal | st0Lines(n)));
        break;
    case Command::ReadTrack:
        // read a track; GSL and DTL unused (marks frame)
        command_.clear();
        unit_ = n;
        head_ = (cmd[1] >> 2) & 1u;
        gcr_ = (cmd[0] & 0x40u) == 0;
        tags_ = (cmd[0] & 0x20u) != 0;
        multiTrack_ = false;
        op_ = Op::ReadTrack;
        c_ = cmd[2]; h_ = cmd[3]; s_ = cmd[4]; n_ = cmd[5];
        trackLeft_ = cmd[6];
        trackStarted_ = false;
        startTransfer();
        break;
    case Command::RawDump:
        // raw dump: RDM in bits 4-3, format byte fifth
        command_.clear();
        unit_ = n;
        head_ = (cmd[1] >> 2) & 1u;
        dumpFrom_ = DumpFrom((cmd[1] >> 3) & 3u);
        gcr_ = (cmd[0] & 0x40u) == 0;
        tags_ = false;
        multiTrack_ = false;
        op_ = Op::RawDump;
        c_ = cmd[2]; h_ = cmd[3]; s_ = cmd[4]; n_ = cmd[5];
        dumpLeft_ = (unsigned(cmd[6]) << 8) | cmd[7];
        sawIdForDump_ = false;
        startTransfer();
        break;
    case Command::NotInAppleMode:
        if (!(reportedUnbuilt_ & 8u)) {
            reportedUnbuilt_ |= 8u;
            char text[112];
            std::snprintf(text, sizeof text,
                          "command $%02X is not an Apple-mode command (spec 1.4.1); invalid",
                          unsigned(cmd[0]));
            Log::info("newage", text);
        }
        command_.clear();
        invalidPending_ = true;
        interruptMaybeChanged();
        break;
    case Command::Eject:
        // eject strobed, then an interrupt (fig. 5.2-10)
        strobe(n, FloppyDrive::kWriteEject, true);
        command_.clear();
        queueStatus(n, uint8_t(kIcNormal | st0Lines(n)));
        break;
    case Command::Seek:
        command_.clear();
        startSeek(n, cmd[2]);
        break;
    case Command::Recalibrate:
        command_.clear();
        startRecalibrate(n);
        break;
    case Command::ReadId:
    case Command::ReadData:
    case Command::WriteData:
        command_.clear();
        unit_ = n;
        head_ = (cmd[1] >> 2) & 1u;
        gcr_ = (cmd[0] & 0x40u) == 0;
        multiTrack_ = (cmd[0] & 0x80u) != 0 && which != Command::ReadId;
        tags_ = (cmd[0] & 0x20u) != 0 && which != Command::ReadId;
        if (which == Command::ReadId) {
            op_ = Op::ReadId;
        } else {
            op_ = which == Command::ReadData ? Op::ReadData : Op::WriteData;
            c_ = cmd[2]; h_ = cmd[3]; s_ = cmd[4]; n_ = cmd[5]; eot_ = cmd[6];
        }
        startTransfer();
        break;
    case Command::Format:
    case Command::FormatWrite:
        command_.clear();
        unit_ = n;
        head_ = (cmd[1] >> 2) & 1u;
        gcr_ = (cmd[0] & 0x40u) == 0;
        tags_ = (cmd[0] & 0x20u) != 0;
        multiTrack_ = false;
        op_ = which == Command::Format ? Op::Format : Op::FormatWrite;
        // last byte is the format byte as given
        n_ = cmd[2];
        formatSectors_ = cmd[3];
        formatGap_ = cmd[4];
        formatFiller_ = which == Command::Format ? cmd[5] : 0;
        c_ = h_ = s_ = 0;
        startFormat();
        break;
    case Command::Unbuilt: {
        char text[96];
        std::snprintf(text, sizeof text, "command $%02X not built, answered as invalid",
                      unsigned(cmd[0]));
        Log::info("newage", text);
        command_.clear();
        // invalid command: one ST0 by sense interrupt
        invalidPending_ = true;
        interruptMaybeChanged();
        break;
    }
    }
}

// --- scheduling -----------------------------------------------------------------

void NewAge::schedule(Tick delay, std::function<void()> f) {
    const unsigned generation = generation_;
    machine_.scheduler().scheduleAfter(delay, [this, generation, f = std::move(f)] {
        if (generation == generation_) f();
    }, "New Age");
}

void NewAge::awaitReady(unsigned ms, std::function<void(bool)> then) {
    lookForReady(machine_.scheduler().now() + milliseconds(ms), std::move(then));
}

// /ready until active or the deadline, inclusive
void NewAge::lookForReady(Tick deadline, std::function<void(bool)> then) {
    const Tick now = machine_.scheduler().now();
    if (FloppyDrive* d = drive(unit_)) d->advanceTo(now, masterRate());
    if (ready(unit_)) { then(true); return; }
    if (now >= deadline) { then(false); return; }
    const Tick next = microseconds(kReadyLookMicroseconds);
    schedule(now + next > deadline ? deadline - now : next,
             [this, deadline, then = std::move(then)]() mutable { lookForReady(deadline, std::move(then)); });
}

void NewAge::startPolling() {
    if (polling_) return;
    polling_ = true;
    machine_.scheduler().scheduleAfter(milliseconds(kPollMilliseconds), [this] { pollTick(); },
                                       "New Age poll");
}

void NewAge::pollTick() {
    poll();
    machine_.scheduler().scheduleAfter(milliseconds(kPollMilliseconds), [this] { pollTick(); },
                                       "New Age poll");
}

// poll each drive every 100 ms; /cstin change is IC 11
void NewAge::poll() {
    if (standby_) return;
    if (enabled_[0] || enabled_[1]) return;
    if (phase_ != Phase::Command || !command_.empty() || seeking_[0] || seeking_[1]) return;
    for (unsigned n = 0; n < 2; ++n) {
        if (FloppyDrive* d = drive(n)) d->advanceTo(machine_.scheduler().now(), masterRate());
        const bool present = !line(n, FloppyDrive::kCstin);
        if (present == cassetteSeen_[n]) continue;
        cassetteSeen_[n] = present;
        queueStatus(n, uint8_t(kIcCassette | st0Lines(n)));
    }
}

// --- seek and recalibrate ---------------------------------------------------------

// steps 72 us apart, 150 us, then /ready (table 4.4.1)
void NewAge::stepRun(unsigned n, bool inward, unsigned count, unsigned ms,
                     std::function<void(bool)> then) {
    // DIRTN 0 steps inward (IM Vol III)
    strobe(n, FloppyDrive::kWriteDirtn, !inward);
    stepNext(n, count, ms, std::move(then));
}

void NewAge::stepNext(unsigned n, unsigned left, unsigned ms, std::function<void(bool)> then) {
    if (left == 0) {
        unit_ = n;
        awaitReady(ms, std::move(then));
        return;
    }
    strobe(n, FloppyDrive::kWriteStep, false);
    --left;
    schedule(microseconds(left > 0 ? kStepIntervalMicroseconds : kStepSettleMicroseconds),
             [this, n, left, ms, then = std::move(then)]() mutable {
                 stepNext(n, left, ms, std::move(then));
             });
}

void NewAge::finishSeek(unsigned n, uint8_t st0) {
    seeking_[n] = false;
    // SE set and interrupt; sense gives ST0 and PCN
    queueStatus(n, uint8_t(st0 | kSt0SeekEnd | st0Lines(n)), int(pcn_[n]));
}

// apple-mode seek: step, then read /ready
void NewAge::startSeek(unsigned n, unsigned cylinder) {
    seeking_[n] = true;
    interruptMaybeChanged();
    const unsigned from = pcn_[n];
    if (cylinder == from) { finishSeek(n, kIcNormal); return; }
    const bool inward = cylinder > from;
    const unsigned count = inward ? cylinder - from : from - cylinder;
    const unsigned zones = (inward ? cylinder : from) / FloppyDrive::kTracksPerZone -
                           (inward ? from : cylinder) / FloppyDrive::kTracksPerZone;
    unsigned ms = kLongSeekMilliseconds;
    if (count == 1) ms = (zones != 0 && !mfmMode_[n]) ? kOneZoneMilliseconds : kOneTrackMilliseconds;
    stepRun(n, inward, count, ms, [this, n, cylinder](bool ok) {
        if (!ok) { finishSeek(n, uint8_t(kIcAbnormal | kSt0EquipmentCheck)); return; }
        pcn_[n] = cylinder;
        finishSeek(n, kIcNormal);
    });
}

// recalibrate: out 80 and /tk0, in, out once
void NewAge::startRecalibrate(unsigned n) {
    seeking_[n] = true;
    pcn_[n] = 0;
    interruptMaybeChanged();
    stepRun(n, false, kRecalibrateSteps, kLongSeekMilliseconds, [this, n](bool ok) {
        if (!ok || !atTrack0(n)) { recalibrateFailed(n); return; }
        recalibrateStepIn(n, 0);
    });
}

bool NewAge::atTrack0(unsigned n) const { return !line(n, FloppyDrive::kTk0); }

void NewAge::recalibrateFailed(unsigned n) {
    finishSeek(n, uint8_t(kIcAbnormal | kSt0EquipmentCheck));
}

// in until /tk0 clears, then one step out
void NewAge::recalibrateStepIn(unsigned n, unsigned taken) {
    if (taken >= kRecalibrateSteps) { recalibrateFailed(n); return; }
    stepRun(n, true, 1, kOneTrackMilliseconds, [this, n, taken](bool ok) {
        if (!ok) { recalibrateFailed(n); return; }
        if (atTrack0(n)) { recalibrateStepIn(n, taken + 1); return; }
        stepRun(n, false, 1, kOneTrackMilliseconds, [this, n](bool ok2) {
            if (!ok2 || !atTrack0(n)) { recalibrateFailed(n); return; }
            pcn_[n] = 0;
            finishSeek(n, kIcNormal);
        });
    });
}

// --- read and write ---------------------------------------------------------------

void NewAge::startTransfer() {
    phase_ = Phase::Execution;
    FloppyDrive* d = drive(unit_);
    if (d) {
        d->advanceTo(machine_.scheduler().now(), masterRate());
        d->setSide(head_);
    }
    st1_ = st2_ = 0;
    sawAddress_ = sawWrongCylinder_ = sawBadCylinder_ = false;
    sawAddressError_ = sawMissingDataMark_ = false;
    writePending_ = false;
    serialValid_ = false;
    // a drive not ready cannot be read
    if (d == nullptr || !ready(unit_)) {
        finishTransfer(uint8_t(kIcAbnormal), 0, 0);
        return;
    }
    // write protect: NW (ST1 bit 1)
    if (op_ == Op::WriteData && !line(unit_, FloppyDrive::kWrtprt)) {
        finishTransfer(uint8_t(kIcAbnormal), kSt1NotWritable, 0);
        return;
    }
    beginSearch();
    scheduleCatchUp();
}

// look for the next sector; passed bytes stay queued
void NewAge::beginSearch() {
    searchStarted_ = machine_.scheduler().now();
    field_ = Field::Hunt;
    // dump from index: mfm only, illegal in gcr
    if (op_ == Op::RawDump && dumpFrom_ == DumpFrom::IndexMark && !gcr_) field_ = Field::DumpHunt;
    window_ = {};
    marks_ = 0;
    header_.clear();
}

void NewAge::scheduleCatchUp() {
    // byte by byte for writes, dumps and non-dma
    const bool byByte = op_ == Op::WriteData || op_ == Op::RawDump || nonDma_;
    schedule(microseconds(byByte ? kWriteCatchUpMicroseconds : kCatchUpMicroseconds),
             [this] { catchUp(); });
}

Tick NewAge::revolutionTicks() const {
    const FloppyDrive* d = drive(unit_);
    const unsigned centiRpm = d ? d->centiRpm() : 0;
    if (centiRpm == 0) return milliseconds(1000);
    return Tick(uint64_t(masterRate()) * 60u * 100u / centiRpm);
}

// take every nibble or byte the head passed
void NewAge::catchUp() {
    if (op_ == Op::None || phase_ != Phase::Execution) return;
    FloppyDrive* d = drive(unit_);
    const Tick now = machine_.scheduler().now();
    d->advanceTo(now, masterRate());
    const uint64_t serial = d->nibbleSerial();
    if (!serialValid_ || serial < lastSerial_) {
        lastSerial_ = serial;
        serialValid_ = true;
    }
    uint64_t passed = serial - lastSerial_;
    lastSerial_ = serial;
    // only the chip's own encoding frames anything
    const bool decodable = (gcr_ ? d->medium() != nullptr : d->mfmMedium() != nullptr) &&
                           rate_ != kRate4Mb;
    if (field_ == Field::Dump) {
        // the dump reads cells; nibbles kept in step
        dumpUpToHead();
        if (op_ != Op::None && phase_ == Phase::Execution) scheduleCatchUp();
        return;
    }
    constexpr uint64_t kRevolutionBound = 16384;
    if (passed > kRevolutionBound) passed = kRevolutionBound;
    const unsigned generation = generation_;
    for (uint64_t back = passed; decodable && back-- > 0;) {
        back_ = size_t(back);
        if (gcr_) readGcr(d->gcrNibbleBefore(size_t(back)));
        else readMfm(d->mfmByteBefore(size_t(back)));
        if (op_ == Op::None || generation != generation_ || phase_ != Phase::Execution) return;
        if (writePending_ || field_ == Field::Dump) break;
    }
    if (writePending_) {
        writePending_ = false;
        writeField();
        return;
    }
    if (field_ == Field::Dump) {
        dumpUpToHead();
        if (op_ != Op::None && phase_ == Phase::Execution) scheduleCatchUp();
        return;
    }
    // two revolutions, then the search fails
    const Tick limit = gcr_ ? milliseconds(kGcrSearchMilliseconds)
                            : revolutionTicks() * kMfmSearchRevolutions;
    if (now - searchStarted_ >= limit) {
        // ND, MA if no mark at all, NC if wrong cylinder
        uint8_t st1 = kSt1NoData, st2 = 0;
        if (!sawAddress_) st1 |= kSt1MissingAddressMark;
        if (sawWrongCylinder_) st2 |= kSt2NoCylinder;
        if (sawBadCylinder_) st2 |= kSt2BadCylinder;
        if (sawAddressError_) st1 |= kSt1DataError;
        if (sawMissingDataMark_) st2 |= kSt2MissingDataMark;
        finishTransfer(kIcAbnormal, st1, st2);
        return;
    }
    scheduleCatchUp();
}

void NewAge::finishTransfer(uint8_t ic, uint8_t st1, uint8_t st2) {
    const Op op = op_;
    op_ = Op::None;
    const uint8_t st0 = uint8_t(ic | (head_ << 2) | st0Lines(unit_));
    // read a track reports sectors still to read
    const uint8_t third = op == Op::ReadTrack ? uint8_t(trackLeft_) : s_;
    std::vector<uint8_t> result{st0, uint8_t(st1_ | st1), uint8_t(st2_ | st2), c_, h_, third, n_};
    if (nonDma_ && !fifo_.empty()) {
        // non-dma: the fifo empties before the result
        heldResult_ = std::move(result);
        return;
    }
    enterResult(std::move(result), true);
}

// read a track: next field until the count
void NewAge::trackSectorDone() {
    if (trackLeft_ > 0) --trackLeft_;
    if (trackLeft_ == 0) {
        // count done: abnormal termination with EN
        finishTransfer(kIcAbnormal, kSt1EndOfCylinder, 0);
        return;
    }
    ++s_;
    beginSearch();
}

void NewAge::sectorDone() {
    if (op_ == Op::ReadTrack) { trackSectorDone(); return; }
    if (s_ == eot_) {
        if (multiTrack_ && head_ == 0) {
            head_ = 1;
            h_ = 1;
            s_ = gcr_ ? 0 : uint8_t(MfmDisk::kFirstSectorNumber);
            if (FloppyDrive* d = drive(unit_)) d->setSide(1);
            beginSearch();
            return;
        }
        // no terminal count: the transfer ends at EOT
        finishTransfer(kIcAbnormal, kSt1EndOfCylinder, 0);
        return;
    }
    ++s_;
    beginSearch();
}

void NewAge::deliver(uint8_t byte) {
    if (nonDma_) {
        // a full fifo is an overrun
        if (fifo_.size() < kFifoBytes) {
            fifo_.push_back(byte);
            if (fifo_.size() == 1) interruptMaybeChanged();
            return;
        }
        finishTransfer(kIcAbnormal, kSt1Overrun, 0);
        return;
    }
    if (toMemory_ && toMemory_(byte)) return;
    finishTransfer(kIcAbnormal, kSt1Overrun, 0);
}

// gcr sector layout, spec 1.3.1.1 and fig. 1.3.3
void NewAge::readGcr(uint8_t nibble) {
    using namespace gcr;
    window_[0] = window_[1];
    window_[1] = window_[2];
    window_[2] = nibble;
    const bool addressMark = window_[0] == kAddressMark[0] && window_[1] == kAddressMark[1] &&
                             window_[2] == kAddressMark[2];
    switch (field_) {
    case Field::DumpHunt:
        // the dump starts at and includes $D5
        if (nibble == kAddressMark[0]) startDump(drive(unit_)->gcrCellBefore(back_));
        return;
    case Field::Dump:
        return;
    case Field::DataHunt:
        if (window_[0] == kDataMark[0] && window_[1] == kDataMark[1] && window_[2] == kDataMark[2]) {
            // raw dump after the id: the next $D5
            if (op_ == Op::RawDump) { field_ = Field::DumpHunt; return; }
            field_ = Field::Data;
            header_.clear();
            fieldBytes_ = 0;
            sumA_ = sumB_ = sumC_ = 0;
            dataSector_ = true;
            return;
        }
        if (addressMark) {
            // read a track: no data mark is abnormal
            if (op_ == Op::ReadTrack && trackStarted_) {
                finishTransfer(kIcAbnormal, kSt1MissingAddressMark, kSt2MissingDataMark);
                return;
            }
            // another header first: missing data mark
            sawMissingDataMark_ = true;
            field_ = Field::Header;
            header_.clear();
        }
        return;
    case Field::Hunt:
        if (addressMark) { field_ = Field::Header; header_.clear(); }
        return;
    case Field::Header: {
        header_.push_back(nibble);
        if (header_.size() < 5) return;
        field_ = Field::Hunt;
        // read a track carries on past header errors
        const bool carryOn = op_ == Op::ReadTrack && trackStarted_;
        uint8_t h[5];
        for (unsigned i = 0; i < 5; ++i) {
            h[i] = sixAndTwoOf(header_[i]);
            if (h[i] == kNotData) {
                sawAddressError_ = true;
                if (carryOn) { st1_ |= kSt1DataError; field_ = Field::DataHunt; }
                return;
            }
        }
        // address checksum: xor of track, sector, side, format
        if (((h[0] ^ h[1] ^ h[2] ^ h[3]) & 0x3Fu) != h[4]) {
            sawAddressError_ = true;
            if (carryOn) { st1_ |= kSt1DataError; field_ = Field::DataHunt; }
            return;
        }
        sawAddress_ = true;
        // side in bit 11, track in bits 0-10
        const unsigned track = h[0] | ((h[2] & 0x1Fu) << 6);
        const unsigned side = (h[2] >> 5) & 1u;
        if (op_ == Op::ReadId) {
            c_ = uint8_t(track); h_ = uint8_t(side); s_ = h[1]; n_ = h[3];
            finishTransfer(kIcNormal, 0, 0);
            return;
        }
        if (carryOn) {
            // read a track takes sectors as found
            if (track != c_ || side != h_ || h[1] != s_) st1_ |= kSt1NoData;
            field_ = Field::DataHunt;
            return;
        }
        if (track != c_) { sawWrongCylinder_ = true; return; }
        if (side != h_ || h[1] != s_) return;
        if (op_ == Op::RawDump) {
            if (dumpFrom_ == DumpFrom::AfterId) field_ = Field::DumpHunt;
            else if (dumpFrom_ == DumpFrom::AfterDataMark) field_ = Field::DataHunt;
            return;
        }
        n_ = h[3];
        if (op_ == Op::ReadTrack) trackStarted_ = true;
        if (op_ == Op::WriteData) {
            // the bit-slip bytes pass, then the data field
            slipLeft_ = 2;
            field_ = Field::WriteGap;
            return;
        }
        field_ = Field::DataHunt;
        return;
    }
    case Field::WriteGap:
        if (--slipLeft_ == 0) writePending_ = true;
        return;
    case Field::Data: {
        if (dataSector_) {
            dataSector_ = false;
            if (op_ != Op::ReadTrack && sixAndTwoOf(nibble) != s_) {
                field_ = Field::Hunt;
                sawMissingDataMark_ = true;
            }
            return;
        }
        header_.push_back(nibble);
        const unsigned count = (kFieldBytes - fieldBytes_) < 3 ? (kFieldBytes - fieldBytes_) : 3;
        if (header_.size() < 1 + count) return;
        DataChecksum sum;
        sum.a = sumA_; sum.b = sumB_; sum.c = sumC_;
        const uint8_t top = sixAndTwoOf(header_[0]);
        uint8_t plain[3] = {}, masked[3] = {};
        bool good = top != kNotData;
        for (unsigned k = 0; k < count && good; ++k) {
            const uint8_t low = sixAndTwoOf(header_[1 + k]);
            if (low == kNotData) { good = false; break; }
            masked[k] = uint8_t(low | (((top >> (4u - 2u * k)) & 3u) << 6));
        }
        header_.clear();
        if (!good) {
            // an invalid nibble: the checksum cannot agree
            if (op_ != Op::ReadTrack) {
                finishTransfer(kIcAbnormal, kSt1DataError, kSt2DataFieldError);
                return;
            }
            // read a track marks it; bad nibbles read 0
            st1_ |= kSt1DataError;
            st2_ |= kSt2DataFieldError;
            for (unsigned k = 0; k < count; ++k) masked[k] = 0;
        }
        sum.group(plain, masked, count, false);
        sumA_ = sum.a; sumB_ = sum.b; sumC_ = sum.c;
        for (unsigned k = 0; k < count; ++k) {
            const unsigned index = fieldBytes_ + k;
            // TB: 524 bytes with tags, else 512
            if (index >= GcrDisk::kTagSize || tags_) {
                deliver(plain[k]);
                if (op_ == Op::None) return;
            }
        }
        fieldBytes_ += count;
        if (fieldBytes_ >= kFieldBytes) field_ = Field::DataChecksum;
        return;
    }
    case Field::DataChecksum: {
        header_.push_back(nibble);
        if (header_.size() < 4) return;
        const uint8_t top = sixAndTwoOf(header_[0]);
        const uint8_t a = sixAndTwoOf(header_[1]), b = sixAndTwoOf(header_[2]),
                      c = sixAndTwoOf(header_[3]);
        header_.clear();
        const bool good = top != kNotData && a != kNotData && b != kNotData && c != kNotData &&
                          sumA_ == (a | (((top >> 4) & 3u) << 6)) &&
                          sumB_ == (b | (((top >> 2) & 3u) << 6)) &&
                          sumC_ == (c | ((top & 3u) << 6));
        if (!good) {
            // DE with DD: data checksum error
            if (op_ != Op::ReadTrack) {
                finishTransfer(kIcAbnormal, kSt1DataError, kSt2DataFieldError);
                return;
            }
            st1_ |= kSt1DataError;
            st2_ |= kSt2DataFieldError;
        }
        sectorDone();
        return;
    }
    }
}

// mfm sector layout, spec fig. 1.3.2.1
void NewAge::readMfm(const MfmByte& byte) {
    const bool a1 = byte.mark && byte.value == MfmDisk::kMarkA1;
    switch (field_) {
    case Field::DumpHunt: {
        // an $A1 or $C2 mark run starts a dump
        const bool c2 = byte.mark && byte.value == MfmDisk::kMarkC2;
        const bool starts = dumpFrom_ == DumpFrom::IndexMark ? c2 : (a1 || c2);
        if (starts) startDump(drive(unit_)->mfmSlotBefore(back_));
        return;
    }
    case Field::Dump:
        return;
    case Field::Hunt:
    case Field::DataHunt: {
        if (a1) { ++marks_; return; }
        const bool led = marks_ >= 3;
        marks_ = 0;
        if (!led) return;
        if (byte.value == MfmDisk::kAddressMarkByte) {
            if (field_ == Field::DataHunt && op_ == Op::ReadTrack && trackStarted_) {
                finishTransfer(kIcAbnormal, kSt1MissingAddressMark, kSt2MissingDataMark);
                return;
            }
            if (field_ == Field::DataHunt) sawMissingDataMark_ = true;
            const uint8_t lead[4] = {MfmDisk::kMarkA1, MfmDisk::kMarkA1, MfmDisk::kMarkA1,
                                     MfmDisk::kAddressMarkByte};
            crc_ = MfmDisk::crc(lead, 4);
            field_ = Field::Header;
            header_.clear();
            return;
        }
        if (field_ == Field::DataHunt && byte.value == MfmDisk::kDataMarkByte) {
            // raw dump after the data mark: the next mark
            if (op_ == Op::RawDump) { field_ = Field::DumpHunt; return; }
            const uint8_t lead[4] = {MfmDisk::kMarkA1, MfmDisk::kMarkA1, MfmDisk::kMarkA1,
                                     MfmDisk::kDataMarkByte};
            crc_ = MfmDisk::crc(lead, 4);
            field_ = Field::Data;
            fieldBytes_ = 0;
        }
        return;
    }
    case Field::Header: {
        header_.push_back(byte.value);
        crc_ = MfmDisk::crc(&byte.value, 1, crc_);
        if (header_.size() < 6) return;
        field_ = Field::Hunt;
        const bool carryOn = op_ == Op::ReadTrack && trackStarted_;
        // DE: id crc not zero
        if (crc_ != 0) {
            sawAddressError_ = true;
            if (carryOn) { st1_ |= kSt1DataError; field_ = Field::DataHunt; }
            return;
        }
        sawAddress_ = true;
        const uint8_t c = header_[0], h = header_[1], r = header_[2], n = header_[3];
        if (op_ == Op::ReadId) {
            c_ = c; h_ = h; s_ = r; n_ = n;
            finishTransfer(kIcNormal, 0, 0);
            return;
        }
        if (carryOn) {
            if (c != c_ || h != h_ || r != s_) st1_ |= kSt1NoData;
            field_ = Field::DataHunt;
            return;
        }
        if (op_ == Op::RawDump) {
            // the fifth byte is the driver's format code
            if (c != c_) { sawWrongCylinder_ = true; return; }
            if (h != h_ || r != s_) return;
            if (dumpFrom_ == DumpFrom::AfterId) field_ = Field::DumpHunt;
            else if (dumpFrom_ == DumpFrom::AfterDataMark) field_ = Field::DataHunt;
            return;
        }
        if (c != c_) {
            // BC: id cylinder is $FF (3.1.11)
            if (c == 0xFF) sawBadCylinder_ = true;
            sawWrongCylinder_ = true;
            return;
        }
        if (h != h_ || r != s_ || n != n_) return;
        if (op_ == Op::ReadTrack) trackStarted_ = true;
        if (op_ == Op::WriteData) {
            // gap2 passes before the data is written
            slipLeft_ = MfmDisk::kIntraSectorGapBytes;
            field_ = Field::WriteGap;
            return;
        }
        field_ = Field::DataHunt;
        return;
    }
    case Field::WriteGap:
        if (--slipLeft_ == 0) writePending_ = true;
        return;
    case Field::Data: {
        crc_ = MfmDisk::crc(&byte.value, 1, crc_);
        const unsigned size = 128u << (n_ & 7u);
        if (fieldBytes_ < size) {
            ++fieldBytes_;
            deliver(byte.value);
            return;
        }
        if (++fieldBytes_ < size + 2) return;
        if (crc_ != 0) {
            if (op_ != Op::ReadTrack) {
                finishTransfer(kIcAbnormal, kSt1DataError, kSt2DataFieldError);
                return;
            }
            st1_ |= kSt1DataError;
            st2_ |= kSt2DataFieldError;
        }
        sectorDone();
        return;
    }
    case Field::DataChecksum:
        return;
    }
}

// write data from where the head is now
void NewAge::writeField() {
    FloppyDrive* d = drive(unit_);
    // the channel supplies every byte first, or underrun
    const unsigned dataBytes = gcr_ ? GcrDisk::kSectorSize : (128u << (n_ & 7u));
    std::vector<uint8_t> tag(GcrDisk::kTagSize, 0), data(dataBytes, 0);
    if (gcr_ && tags_) {
        for (auto& b : tag)
            if (!takeFromHost(b)) { finishTransfer(kIcAbnormal, kSt1Overrun, 0); return; }
    }
    for (auto& b : data)
        if (!takeFromHost(b)) { finishTransfer(kIcAbnormal, kSt1Overrun, 0); return; }

    CellWriter w{*d};
    d->setWriting(true);
    if (gcr_) {
        // six sync bytes, then data; no TB writes zero tags
        w.syncGroup();
        std::vector<GcrNibble> field;
        gcr::appendDataField(field, s_, tag.data(), data.data());
        for (const GcrNibble& g : field) w.nibble(g);
    } else {
        // sync, three A1 marks, FB, data, crc, gap
        w.mfmRun(0x00, MfmDisk::kSyncBytes);
        std::vector<uint8_t> crcBytes = {MfmDisk::kMarkA1, MfmDisk::kMarkA1, MfmDisk::kMarkA1,
                                         MfmDisk::kDataMarkByte};
        for (unsigned i = 0; i < 3; ++i) w.mfm(MfmDisk::kMarkA1, true);
        w.mfm(MfmDisk::kDataMarkByte);
        crcBytes.insert(crcBytes.end(), data.begin(), data.end());
        for (uint8_t b : data) w.mfm(b);
        const uint16_t crc = MfmDisk::crc(crcBytes.data(), crcBytes.size());
        w.mfm(uint8_t(crc >> 8));
        w.mfm(uint8_t(crc));
        w.mfm(MfmDisk::kGapByte);
    }
    d->setWriting(false);
    // done when the last cell has passed
    const uint64_t ring = ringCells();
    const Tick passes = ring ? Tick(revolutionTicks() * w.cells / ring) : 0;
    field_ = Field::Hunt;
    schedule(passes, [this] {
        if (op_ == Op::None) return;
        serialValid_ = false;
        sectorDone();
        if (op_ != Op::None) scheduleCatchUp();
    });
}

// cells or half-cell slots per revolution of the medium
uint32_t NewAge::ringCells() {
    FloppyDrive* d = drive(unit_);
    if (d == nullptr) return 0;
    if (d->medium()) return d->medium()->surface(d->track(), d->currentSide()).cells;
    if (d->mfmMedium()) return d->mfmMedium()->surface(d->track(), d->currentSide()).slotCount;
    return 0;
}

// the dump starts at a mark's first cell
void NewAge::startDump(uint32_t firstCell) {
    field_ = Field::Dump;
    dumpCell_ = firstCell;
    // gcr: the frame starts at the first 1 cell
    if (gcr_) {
        FloppyDrive* d = drive(unit_);
        if (d->medium()) {
            const GcrTrack& surface = d->medium()->surface(d->track(), d->currentSide());
            for (unsigned k = 0; k < 8 && !surface.cell(dumpCell_); ++k)
                dumpCell_ = surface.cells ? (dumpCell_ + 1) % surface.cells : 0;
        }
    }
    // mfm: the data bit before the mark
    if (!gcr_) {
        if (const MfmTrack* surface = drive(unit_)->mfmSurface()) {
            const uint32_t ring = surface->slotCount;
            dumpPrevious_ = ring != 0 && surface->cell((firstCell + ring - 1) % ring);
        }
    }
    if (dumpLeft_ == 0) finishTransfer(kIcAbnormal, kSt1EndOfCylinder, 0);
}

// dump every byte the head has passed, data and clock
// clock bit 0 precedes data msb (driver's Clock0, Clock1; fig. 4.18.4 disagrees)
void NewAge::dumpUpToHead() {
    FloppyDrive* d = drive(unit_);
    d->advanceTo(machine_.scheduler().now(), masterRate());
    const uint32_t ring = ringCells();
    if (ring == 0) return;
    const unsigned per = gcr_ ? 8u : 16u;
    uint32_t passed = (d->headCell() % ring + ring - dumpCell_ % ring) % ring;
    const GcrTrack* gcrSurface =
        gcr_ && d->medium() ? &d->medium()->surface(d->track(), d->currentSide()) : nullptr;
    const MfmTrack* mfmSurface = gcr_ ? nullptr : d->mfmSurface();
    if ((gcr_ && !gcrSurface) || (!gcr_ && !mfmSurface)) return;
    while (passed >= per && dumpLeft_ > 0) {
        uint8_t data = 0, clock = 0;
        if (gcr_) {
            for (unsigned k = 0; k < 8; ++k)
                data = uint8_t((data << 1) | (gcrSurface->cell(dumpCell_ + k) ? 1u : 0u));
            clock = data;
        } else {
            for (unsigned k = 0; k < 8; ++k) {
                if (mfmSurface->cell(dumpCell_ + 2 * k)) clock = uint8_t(clock | (1u << k));
                data = uint8_t((data << 1) | (mfmSurface->cell(dumpCell_ + 2 * k + 1) ? 1u : 0u));
            }
            dumpPrevious_ = (data & 1u) != 0;
        }
        dumpCell_ = (dumpCell_ + per) % ring;
        passed -= per;
        --dumpLeft_;
        deliver(data);
        if (op_ != Op::RawDump) return;
        deliver(clock);
        if (op_ != Op::RawDump) return;
    }
    if (dumpLeft_ == 0) {
        // count reached: EN and AT, as a read ends
        finishTransfer(kIcAbnormal, kSt1EndOfCylinder, 0);
    }
}

// written bytes come from the psc channel; non-dma writes unbuilt
bool NewAge::takeFromHost(uint8_t& b) {
    if (nonDma_) {
        if (!(reportedUnbuilt_ & 16u)) {
            reportedUnbuilt_ |= 16u;
            Log::info("newage", "a non-DMA write or format, not built; taken as an underrun");
        }
        return false;
    }
    return fromMemory_ && fromMemory_(b);
}

// format: ready, write protect, then the track
void NewAge::startFormat() {
    phase_ = Phase::Execution;
    st1_ = st2_ = 0;
    FloppyDrive* d = drive(unit_);
    if (d) {
        d->advanceTo(machine_.scheduler().now(), masterRate());
        d->setSide(head_);
    }
    // not ready: abnormal with ST0's lines
    if (d == nullptr || !ready(unit_)) { finishTransfer(kIcAbnormal, 0, 0); return; }
    if (!line(unit_, FloppyDrive::kWrtprt)) { finishTransfer(kIcAbnormal, kSt1NotWritable, 0); return; }
    // mfm starts at the index; gcr anywhere
    if (gcr_) { formatTrack(); return; }
    const uint32_t ring = ringCells();
    if (ring == 0) { formatTrack(); return; }
    const uint32_t at = d->headCell() % ring;
    const Tick toIndex = Tick(revolutionTicks() * uint64_t(ring - at) / ring);
    schedule(toIndex, [this] {
        if (op_ != Op::Format && op_ != Op::FormatWrite) return;
        formatTrack();
    });
}

// the whole track from where the head is
// four ids per sector, then tags with TB (order unsourced)
void NewAge::formatTrack() {
    FloppyDrive* d = drive(unit_);
    d->advanceTo(machine_.scheduler().now(), masterRate());
    const uint32_t ring = ringCells();
    const bool withData = op_ == Op::FormatWrite;
    const unsigned dataBytes = gcr_ ? GcrDisk::kSectorSize : (128u << (n_ & 7u));
    bool underrun = false;
    auto take = [&](uint8_t& b) {
        if (takeFromHost(b)) return true;
        underrun = true;
        return false;
    };

    CellWriter w{*d};
    d->setWriting(true);
    if (!gcr_) {
        // mfm preamble: gap4a, sync, index mark, gap1
        w.mfmRun(MfmDisk::kGapByte, kGap4aBytes);
        w.mfmRun(0x00, MfmDisk::kSyncBytes);
        for (unsigned i = 0; i < 3; ++i) w.mfm(MfmDisk::kMarkC2, true);
        w.mfm(MfmDisk::kIndexMarkByte);
        w.mfmRun(MfmDisk::kGapByte, kGap1Bytes);
    }
    std::vector<uint8_t> tag(GcrDisk::kTagSize, 0), data(dataBytes, formatFiller_);
    for (unsigned sector = 0; sector < formatSectors_; ++sector) {
        uint8_t id[4] = {};
        for (uint8_t& b : id)
            if (!take(b)) break;
        if (underrun) break;
        c_ = id[0]; h_ = id[1]; s_ = id[2];
        if (gcr_ && tags_)
            for (uint8_t& b : tag)
                if (!take(b)) break;
        if (withData)
            for (uint8_t& b : data)
                if (!take(b)) break;
        if (underrun) break;
        if (gcr_) {
            // gcr sector: sync groups, header, sync, data
            for (unsigned g = 0; g < formatGap_; ++g) w.syncGroup();
            std::vector<GcrNibble> field;
            gcr::appendAddressField(field, id[0], id[2], id[1], id[3]);
            for (const GcrNibble& g : field) w.nibble(g);
            w.syncGroup();
            field.clear();
            gcr::appendDataField(field, id[2], tag.data(), data.data());
            for (const GcrNibble& g : field) w.nibble(g);
        } else {
            // mfm sector: id field, gap2, data field
            w.mfmRun(0x00, MfmDisk::kSyncBytes);
            for (unsigned i = 0; i < 3; ++i) w.mfm(MfmDisk::kMarkA1, true);
            w.mfm(MfmDisk::kAddressMarkByte);
            std::vector<uint8_t> sum = {MfmDisk::kMarkA1, MfmDisk::kMarkA1, MfmDisk::kMarkA1,
                                        MfmDisk::kAddressMarkByte, id[0], id[1], id[2], id[3]};
            for (unsigned i = 0; i < 4; ++i) w.mfm(id[i]);
            uint16_t crc = MfmDisk::crc(sum.data(), sum.size());
            w.mfm(uint8_t(crc >> 8));
            w.mfm(uint8_t(crc));
            w.mfmRun(MfmDisk::kGapByte, kGap2Bytes);
            w.mfmRun(0x00, MfmDisk::kSyncBytes);
            for (unsigned i = 0; i < 3; ++i) w.mfm(MfmDisk::kMarkA1, true);
            w.mfm(MfmDisk::kDataMarkByte);
            sum = {MfmDisk::kMarkA1, MfmDisk::kMarkA1, MfmDisk::kMarkA1, MfmDisk::kDataMarkByte};
            sum.insert(sum.end(), data.begin(), data.end());
            for (uint8_t b : data) w.mfm(b);
            crc = MfmDisk::crc(sum.data(), sum.size());
            w.mfm(uint8_t(crc >> 8));
            w.mfm(uint8_t(crc));
            // gap3 only between sectors
            if (sector + 1 < formatSectors_) w.mfmRun(MfmDisk::kGapByte, formatGap_);
        }
    }
    // mfm: gap4 to the index
    if (!gcr_ && !underrun) {
        do w.mfm(MfmDisk::kGapByte);
        while (ring != 0 && w.cells + MfmDisk::kSlotsPerByte <= ring);
    }
    d->setWriting(false);
    const Tick passes = ring ? Tick(revolutionTicks() * w.cells / ring) : 0;
    schedule(passes, [this, underrun] {
        if (op_ != Op::Format && op_ != Op::FormatWrite) return;
        // underrun sets OR; then /cstin and ready checked
        const bool lost = !ready(unit_) || line(unit_, FloppyDrive::kCstin);
        finishTransfer(underrun || lost ? kIcAbnormal : kIcNormal, underrun ? kSt1Overrun : 0, 0);
    });
}

std::string NewAge::describe() const {
    char text[160];
    std::snprintf(text, sizeof text,
                  "New Age: STR $%02X, phase %d, op %d, PCN %u/%u, pending %d/%d, ENBL %d/%d",
                  unsigned(status()), int(phase_), int(op_), pcn_[0], pcn_[1],
                  int(pending_[0].valid), int(pending_[1].valid), int(enabled_[0]),
                  int(enabled_[1]));
    return text;
}

}  // namespace happymac
