// iwm.hpp - the iwm floppy disk controller
// references: IWM Design Spec 343-0041-B; Inside Macintosh Vol III "The Disk Interface"; GMFH ch. 4

#pragma once

#include <cstdint>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

class Iwm : public Device {
public:
    bool isIo() const override { return true; }
    // soft switches, in register-spacing units (IM III)
    enum Switch : unsigned {
        kPh0L = 0,  kPh0H = 1,  // CA0 off / on
        kPh1L = 2,  kPh1H = 3,  // CA1 off / on
        kPh2L = 4,  kPh2H = 5,  // CA2 off / on
        kPh3L = 6,  kPh3H = 7,  // LSTRB off / on
        kMotorOff = 8, kMotorOn = 9,  // ENABLE off / on
        kIntDrive = 10, kExtDrive = 11,  // SELECT off / on
        kQ6L = 12, kQ6H = 13,
        kQ7L = 14, kQ7H = 15,
    };

    // the eight state bits, in spec order
    enum Line : unsigned {
        kLineCa0 = 0,
        kLineCa1 = 1,
        kLineCa2 = 2,
        kLineLstrb = 3,
        kLineEnable = 4,  // motor-on
        kLineSelect = 5,  // drive-sel: /enbl2 rather than /enbl1
        kLineQ6 = 6,
        kLineQ7 = 7,
        kLineCount = 8,
    };

    // address line of the low switch bit (9 on a mac)
    Iwm(std::string name, Machine& machine, unsigned registerSelectShift,
        FloppyDrive& internalDrive, FloppyDrive& externalDrive);

    const std::string& name() const override { return name_; }
    // nibbles overwritten before a driver read them
    unsigned long long nibblesMissed() const { return nibblesMissed_; }
    unsigned long long dataRegisterReads() const { return dataReads_; }
    void clearReadCounters() { nibblesMissed_ = 0; dataReads_ = 0; }
    // nibbles read twice before the register cleared
    unsigned long long nibblesReadTwice() const { return nibblesReadTwice_; }
    ~Iwm() override;

    void access(BusCycle& cycle, Address deviceAddress) override;
    void reset(bool asserted) override;

    // status register (sheet 11)
    static constexpr uint8_t kStatusSense = 1u << 7;
    static constexpr uint8_t kStatusMz = 1u << 6;
    static constexpr uint8_t kStatusEnable = 1u << 5;

    // mode register (sheet 10); bits 0-4 read back
    static constexpr uint8_t kModeMask = 0x1Fu;
    static constexpr uint8_t kModeLatch = 1u << 0;
    static constexpr uint8_t kModeAsynchronous = 1u << 1;
    static constexpr uint8_t kModeTimerDisable = 1u << 2;
    static constexpr uint8_t kModeFast = 1u << 3;
    static constexpr uint8_t kMode8Mhz = 1u << 4;

    // write-handshake register (sheet 11)
    static constexpr uint8_t kHandshakeReserved = 0x3Fu;
    static constexpr uint8_t kHandshakeWriteState = 1u << 6;
    static constexpr uint8_t kHandshakeReady = 1u << 7;

    // bit cell in fclk periods (sheets 4 and 6)
    static unsigned bitCellFclkPeriods(uint8_t mode) {
        const bool fast = (mode & kModeFast) != 0;
        const bool eight = (mode & kMode8Mhz) != 0;
        if (fast) return eight ? 16u : 14u;
        return eight ? 32u : 28u;
    }

    // the read windows: clk is fclk, halved in slow mode (sheet 6)
    // the medium's cell is 16 periods of the drive's 7.8336 mhz
    GcrSeparator readSeparator() const {
        const uint64_t clk = (mode_ & kModeFast) ? fclk_ : fclk_ / 2u;
        GcrSeparator s;
        s.clksPerCell = static_cast<uint8_t>(
            (uint64_t(FloppyDrive::kCellFclkPeriods) * clk + FloppyDrive::kFclk / 2u) /
            FloppyDrive::kFclk);
        s.eightMhz = (mode_ & kMode8Mhz) != 0;
        return s;
    }

    // first write load, in clk periods (sheet 4)
    static constexpr unsigned kWriteStartClks = 7;

    // cap on catch-up so a stuck write cannot stall
    static constexpr unsigned kMaxWriteBitsPerAdvance = 200000;

    // c16m: fclk on boards that write mode $17
    static constexpr Hertz kC16mFclk = 15'667'200;
    void setFclk(Hertz fclk) { fclk_ = fclk; }
    Hertz fclk() const { return fclk_; }

    // data register clears 14 fclk after a read
    static constexpr unsigned kDataClearFclkPeriods = 14;

    uint8_t modeRegister() const { return mode_; }

    // --- write path ---

    // L7 starts a write only with motor-on high
    bool writeState() const { return writeState_; }
    bool writeBufferFull() const { return writeBufferFull_; }
    bool underrun() const { return underrun_; }
    uint8_t handshake() { return handshakeRegister(); }

    unsigned long long writeStateEntries() const { return writeStateEntries_; }
    unsigned long long nibblesAccepted() const { return nibblesAccepted_; }
    unsigned long long cellsWritten() const { return cellsWritten_; }
    unsigned long long underruns() const { return underruns_; }

    // SEL comes from the via
    void attachSelect(Signal& line) { select_ = &line; }

    // --- state ---

    bool line(Line which) const { return lines_[which]; }
    bool ca0() const { return lines_[kLineCa0]; }
    bool ca1() const { return lines_[kLineCa1]; }
    bool ca2() const { return lines_[kLineCa2]; }
    bool strobeHigh() const { return lines_[kLineLstrb]; }
    bool enabled() const { return lines_[kLineEnable]; }
    // on selects the external drive
    bool externalDriveSelected() const { return lines_[kLineSelect]; }
    FloppyDrive& selectedDrive() {
        return externalDriveSelected() ? *external_ : *internal_;
    }

    // what /enbl1 reaches; the se's glu steers it
    void setInternalDrive(FloppyDrive& drive) { internal_ = &drive; }

    // CA2 CA1 CA0 SEL, as the drive indexes it
    unsigned driveRegisterAddress() const {
        return (unsigned(lines_[kLineCa2]) << 3) |
               (unsigned(lines_[kLineCa1]) << 2) |
               (unsigned(lines_[kLineCa0]) << 1) |
               unsigned(selectLevel());
    }

    bool selectLevel() const { return select_ ? select_->level() : false; }

private:
    void setLine(unsigned which, bool level);
    FloppyDrive& currentDrive();
    void advanceMechanisms();
    uint8_t readDataRegister();
    uint8_t statusRegister();
    uint8_t handshakeRegister() const;
    // shift out each due cell where the head is
    void advanceWrite(Tick now, Hertz master);
    void loadWriteShift();
    void setWriteState(bool active);
    Tick bitCellTicks(Hertz master) const;

    std::string name_;
    Machine& machine_;
    unsigned registerShift_;
    FloppyDrive* internal_;
    FloppyDrive* external_;
    Signal* select_ = nullptr;
    bool lines_[kLineCount] = {};
    uint8_t mode_ = 0;
    // lstrb rise time, to measure the strobe
    Tick strobeRaisedAt_ = 0;

    uint8_t data_ = 0;
    uint64_t latchedSerial_ = 0;
    unsigned long long nibblesMissed_ = 0;
    unsigned long long dataReads_ = 0;
    unsigned long long validReads_ = 0;
    unsigned long long nibblesReadTwice_ = 0;
    Hertz fclk_ = FloppyDrive::kFclk;
    bool clearPending_ = false;
    Tick clearAt_ = 0;

    // write buffer and shift register (sheet 4)
    uint8_t writeBuffer_ = 0;
    bool writeBufferFull_ = false;
    uint8_t writeShift_ = 0;
    unsigned writeBitsLeft_ = 0;
    bool underrun_ = false;
    bool writeState_ = false;
    unsigned long long writeStateEntries_ = 0;
    unsigned long long nibblesAccepted_ = 0;
    unsigned long long cellsWritten_ = 0;
    unsigned long long underruns_ = 0;
    // the write clock comes from fclk, not the disk
    Tick nextBitTick_ = 0;
};

}  // namespace happymac
