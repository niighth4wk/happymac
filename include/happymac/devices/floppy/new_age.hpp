// new_age.hpp - new age, the nec uPD72070 floppy controller of the 840av and 660av
// references: NEC uPD72070 Specification 1991; Apple NewAgeDrvr.a and NewAgeEqu.a
// apple mode only: STR, DTR and DRR (spec 1.4.1); data by psc channel 3

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/core/device.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

class NewAge : public Device {
public:
    // registers as A2-A0 select them (spec 3.1)
    static constexpr unsigned kRegisterShift = 6;  // A0 on address line 6
    static constexpr unsigned kStatus = 4;  // STR read, DRR write
    static constexpr unsigned kData = 5;  // DTR

    // STR in apple mode (3.1.1)
    static constexpr uint8_t kRqm = 0x80, kDio = 0x40, kExm = 0x20, kCb = 0x10,
                             kDrive1In = 0x08, kDrive0In = 0x04;
    // DRR (3.1.3)
    static constexpr uint8_t kDrrReset = 0x80, kDrrStandby = 0x40;

    // ST0 (3.1.9)
    static constexpr uint8_t kIcNormal = 0x00, kIcAbnormal = 0x40, kIcInvalid = 0x80,
                             kIcCassette = 0xC0;
    static constexpr uint8_t kSt0SeekEnd = 0x20, kSt0EquipmentCheck = 0x10,
                             kSt0NotReady = 0x08, kSt0Head = 0x04, kSt0NoCassette = 0x02;
    // ST1 (3.1.10)
    static constexpr uint8_t kSt1EndOfCylinder = 0x80, kSt1DataError = 0x20,
                             kSt1Overrun = 0x10, kSt1NoData = 0x04, kSt1NotWritable = 0x02,
                             kSt1MissingAddressMark = 0x01;
    // ST2 (3.1.11)
    static constexpr uint8_t kSt2DataFieldError = 0x20, kSt2NoCylinder = 0x10,
                             kSt2BadCylinder = 0x02, kSt2MissingDataMark = 0x01;

    // superdrive sense and mode latch addresses (SonyEqu.a)
    static constexpr unsigned kSuperDriveSense = 0b1010;
    static constexpr unsigned kModeLatch = 0b101;

    // drive poll interval (chapter 6)
    static constexpr unsigned kPollMilliseconds = 100;
    // settle after the last step (7.1, T1)
    static constexpr unsigned kStepSettleMicroseconds = 150;
    // /ready limits after a step (table 4.4.1)
    static constexpr unsigned kOneTrackMilliseconds = 18;
    static constexpr unsigned kOneZoneMilliseconds = 250;
    static constexpr unsigned kLongSeekMilliseconds = 800;
    // /ready limits for drive mode and motor commands
    static constexpr unsigned kDriveModeMilliseconds = 500;
    static constexpr unsigned kMotorMilliseconds = 1000;
    // gcr id search limit; mfm: two index pulses
    static constexpr unsigned kGcrSearchMilliseconds = 400;
    static constexpr unsigned kMfmSearchRevolutions = 2;
    // recalibrate steps outward 80 times
    static constexpr unsigned kRecalibrateSteps = 80;
    // how often the model catches up while executing
    static constexpr unsigned kCatchUpMicroseconds = 128;
    static constexpr unsigned kWriteCatchUpMicroseconds = 16;
    // 16-byte data fifo (1.4.2)
    static constexpr size_t kFifoBytes = 16;
    // DRATE codes for apple mode (table 3.1.8.3)
    static constexpr uint8_t kRate4Mb = 3;

    // psc channel 3: bytes to and from memory
    using ToMemory = std::function<bool(uint8_t)>;
    using FromMemory = std::function<bool(uint8_t&)>;

    NewAge(std::string name, Machine& machine);

    // null: no drive, every line reads 1
    void attachDrive(unsigned n, FloppyDrive* drive) { drives_[n & 1u] = drive; }
    void attachDma(ToMemory toMemory, FromMemory fromMemory) {
        toMemory_ = std::move(toMemory);
        fromMemory_ = std::move(fromMemory);
    }
    void onInterruptChange(std::function<void()> f) { interruptChanged_ = std::move(f); }

    // INT: a result unread or a status pending
    bool interruptRequest() const {
        return resultInterrupt_ || invalidPending_ || pending_[0].valid || pending_[1].valid ||
               hostDataWaiting();
    }

    const std::string& name() const override { return name_; }
    void access(BusCycle& c, Address offset) override;
    void reset(bool asserted) override {
        if (asserted) softwareReset(true);
    }
    bool isIo() const override { return true; }

    std::string describe() const;

private:
    enum class Phase { Command, Execution, Result };
    enum class Op { None, ReadId, ReadData, WriteData, Format, FormatWrite, ReadTrack, RawDump };
    enum class Field { Hunt, Header, DataHunt, Data, DataChecksum, WriteGap, DumpHunt, Dump };
    // raw dump's RDM bits
    enum class DumpFrom { IndexMark = 0, AfterId = 1, AfterDataMark = 2, Undefined = 3 };
    struct Pending {
        bool valid = false;
        uint8_t st0 = 0;
        int pcn = -1;  // after a seek or recalibrate
    };

    uint8_t status() const;
    void writeData(uint8_t v);
    uint8_t readData();
    void writeRate(uint8_t v);
    // pin reset also drops the drive outputs
    void softwareReset(bool pin = false);
    void commandComplete();
    void enterResult(std::vector<uint8_t> bytes, bool interrupt);
    void queueStatus(unsigned n, uint8_t st0, int pcn = -1);
    void interruptMaybeChanged();

    FloppyDrive* drive(unsigned n) const { return drives_[n & 1u]; }
    bool line(unsigned n, unsigned registerAddress) const;
    void strobe(unsigned n, unsigned writeRegister, bool value);
    uint8_t senseDriveStatus(unsigned n) const;
    bool ready(unsigned n) const { return !line(n, FloppyDrive::kReady); }
    uint8_t st0Lines(unsigned n) const;

    void schedule(Tick delay, std::function<void()> f);
    void awaitReady(unsigned milliseconds, std::function<void(bool)> then);
    void lookForReady(Tick deadline, std::function<void(bool)> then);
    void startPolling();
    void pollTick();
    void poll();
    void stepRun(unsigned n, bool inward, unsigned count, unsigned ms,
                 std::function<void(bool)> then);
    void stepNext(unsigned n, unsigned left, unsigned ms, std::function<void(bool)> then);
    void finishSeek(unsigned n, uint8_t st0);
    void startSeek(unsigned n, unsigned cylinder);
    void startRecalibrate(unsigned n);
    bool atTrack0(unsigned n) const;
    void recalibrateFailed(unsigned n);
    void recalibrateStepIn(unsigned n, unsigned taken);

    void startTransfer();
    void beginSearch();
    void scheduleCatchUp();
    Tick revolutionTicks() const;
    void catchUp();
    void readGcr(uint8_t nibble);
    void readMfm(const MfmByte& byte);
    void deliver(uint8_t byte);
    void sectorDone();
    void finishTransfer(uint8_t ic, uint8_t st1, uint8_t st2);
    void writeField();
    void startFormat();
    void formatTrack();
    uint32_t ringCells();
    void trackSectorDone();
    void startDump(uint32_t firstCell);
    void dumpUpToHead();
    // non-dma read data waiting (5.1.3)
    bool hostDataWaiting() const { return nonDma_ && !fifo_.empty(); }
    bool takeFromHost(uint8_t& b);

    // read on use; boards set clocks late
    Hertz masterRate() const { return machine_.clock().masterRate(); }
    Tick microseconds(unsigned us) const { return Tick(uint64_t(masterRate()) * us / 1'000'000u); }
    Tick milliseconds(unsigned ms) const { return Tick(uint64_t(masterRate()) * ms / 1000u); }

    std::string name_;
    Machine& machine_;
    std::array<FloppyDrive*, 2> drives_{};
    ToMemory toMemory_;
    FromMemory fromMemory_;
    std::function<void()> interruptChanged_;
    // a reset invalidates earlier events
    unsigned generation_ = 0;

    Phase phase_ = Phase::Command;
    std::vector<uint8_t> command_;
    std::vector<uint8_t> result_;
    size_t resultAt_ = 0;
    bool resultInterrupt_ = false;
    std::array<Pending, 2> pending_{};
    bool invalidPending_ = false;
    uint8_t rate_ = 0x02;  // DRATE reset default (3.1.3)
    uint8_t precomp_ = 0;
    std::array<unsigned, 2> pcn_{};
    std::array<bool, 2> seeking_{};  // a seek running
    std::array<bool, 2> enabled_{};
    std::array<bool, 2> mfmMode_{};
    std::array<bool, 2> cassetteSeen_{};
    bool polling_ = false;

    Op op_ = Op::None;
    unsigned unit_ = 0;
    unsigned head_ = 0;
    bool gcr_ = false;
    bool multiTrack_ = false;
    bool tags_ = false;
    uint8_t c_ = 0, h_ = 0, s_ = 0, n_ = 0, eot_ = 0;
    uint8_t st1_ = 0, st2_ = 0;
    Tick searchStarted_ = 0;
    uint64_t lastSerial_ = 0;
    bool serialValid_ = false;
    bool sawAddress_ = false;
    bool sawWrongCylinder_ = false;
    bool sawBadCylinder_ = false;
    bool sawAddressError_ = false;
    bool sawMissingDataMark_ = false;
    Field field_ = Field::Hunt;
    std::array<uint8_t, 3> window_{};
    unsigned marks_ = 0;
    std::vector<uint8_t> header_;
    unsigned fieldBytes_ = 0;
    unsigned sumA_ = 0, sumB_ = 0, sumC_ = 0;
    bool dataSector_ = false;
    uint16_t crc_ = 0;
    unsigned slipLeft_ = 0;
    bool writePending_ = false;
    // format parameters (chapter 4)
    unsigned formatSectors_ = 0;  // sectors per track
    unsigned formatGap_ = 0;  // gap3 (mfm) or sync groups (gcr)
    uint8_t formatFiller_ = 0;  // filler byte, format a track only
    // read a track: sectors left
    unsigned trackLeft_ = 0;
    bool trackStarted_ = false;  // the sector asked for has been found
    // raw dump
    DumpFrom dumpFrom_ = DumpFrom::IndexMark;
    unsigned dumpLeft_ = 0;  // bytes left
    uint32_t dumpCell_ = 0;  // next byte's first cell or slot
    bool dumpPrevious_ = false;  // mfm: last data bit, for the clocks
    bool sawIdForDump_ = false;  // the id asked for has passed
    size_t back_ = 0;  // byte being handed over, counted back
    // non-dma (specify's ND)
    bool nonDma_ = false;
    std::vector<uint8_t> fifo_;
    std::vector<uint8_t> heldResult_;  // a result waiting for the fifo to empty
    bool standby_ = false;
    unsigned reportedUnbuilt_ = 0;
};

}  // namespace happymac
