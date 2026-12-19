// swim.hpp - the swim floppy controller of the fdhd macs
// references: SWIM Chip User's Reference rev 1.5; SWIM2 ERS rev 3.1; IOP SWIM Driver ERS; GMFH ch. 9

#pragma once

#include <cstdint>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/floppy/iwm.hpp"
#include "happymac/media/mfm_disk.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

class Swim : public Device {
public:
    bool isIo() const override { return true; }
    // ism registers, in page 26's address order
    enum Register : unsigned {
        kWriteData      = 0,
        kWriteMark      = 1,
        kWriteCrc       = 2,  // iwm configuration when action is clear
        kWriteParameter = 3,
        kWritePhase     = 4,
        kWriteSetup     = 5,
        kWriteModeZeroes= 6,
        kWriteModeOnes  = 7,
        kReadData       = 8,  // correction register when action is clear
        kReadMark       = 9,
        // page 26 strikes "read crc"; it is the error register
        kReadError      = 10,
        kReadParameter  = 11,
        kReadPhase      = 12,
        kReadSetup      = 13,
        kReadStatus     = 14,
        kReadHandshake  = 15,
    };

    // mode register: a clear address and a set address
    static constexpr uint8_t kModeClearFifo    = 1u << 0;
    static constexpr uint8_t kModeEnableDrive1 = 1u << 1;
    static constexpr uint8_t kModeEnableDrive2 = 1u << 2;
    static constexpr uint8_t kModeAction       = 1u << 3;
    static constexpr uint8_t kModeWrite        = 1u << 4;
    static constexpr uint8_t kModeHdSel        = 1u << 5;
    static constexpr uint8_t kModeIsm          = 1u << 6;
    static constexpr uint8_t kModeMotorOn      = 1u << 7;

    // setup register (page 22)
    static constexpr uint8_t kSetupHdSelOutput = 1u << 0;  // q3*/hdsel
    static constexpr uint8_t kSetup35Sel       = 1u << 1;
    static constexpr uint8_t kSetupGcr         = 1u << 2;
    static constexpr uint8_t kSetupFclkHalf    = 1u << 3;
    static constexpr uint8_t kSetupErrorMachine= 1u << 4;
    static constexpr uint8_t kSetupPulses      = 1u << 5;
    static constexpr uint8_t kSetupBypassTrans = 1u << 6;
    static constexpr uint8_t kSetupMotorTimer  = 1u << 7;

    // error register (page 24)
    static constexpr uint8_t kErrorUnderrun     = 1u << 0;
    static constexpr uint8_t kErrorMarkInData   = 1u << 1;
    static constexpr uint8_t kErrorOverrun      = 1u << 2;
    static constexpr uint8_t kErrorCorrection   = 1u << 3;
    static constexpr uint8_t kErrorTooNarrow    = 1u << 4;
    static constexpr uint8_t kErrorTooWide      = 1u << 5;
    static constexpr uint8_t kErrorUnresolved   = 1u << 6;

    // handshake register (page 25)
    static constexpr uint8_t kHandshakeMark     = 1u << 0;
    static constexpr uint8_t kHandshakeCrcError = 1u << 1;
    static constexpr uint8_t kHandshakeRdData   = 1u << 2;
    static constexpr uint8_t kHandshakeSense    = 1u << 3;
    static constexpr uint8_t kHandshakeMotorOn  = 1u << 4;
    static constexpr uint8_t kHandshakeError    = 1u << 5;
    static constexpr uint8_t kHandshakeTwoBytes = 1u << 6;
    static constexpr uint8_t kHandshakeOneByte  = 1u << 7;

    // phase register: high nibble direction, low levels
    static constexpr uint8_t kPhaseReset = 0xF0;

    // 16 bytes behind an auto-increment counter
    static constexpr unsigned kParameterBytes = 16;
    // the swim ii has four (SWIM2 ERS page 6)
    static constexpr unsigned kSwim2ParameterBytes = 4;

    // 2-byte fifo (page 13)
    static constexpr unsigned kFifoBytes = 2;

    // unlock: four mode writes, bit 6 = 1, 0, 1, 1
    static constexpr unsigned kUnlockLength = 4;
    static bool unlockBit(unsigned step) {
        return step != 1;  // 1, 0, 1, 1
    }

    // the swim ii: the ism alone, no iwm or unlock
    enum class Generation { Swim, Swim2 };

    Swim(std::string name, Machine& machine, unsigned registerSelectShift,
         FloppyDrive& internalDrive, FloppyDrive& externalDrive,
         Generation generation = Generation::Swim);

    const std::string& name() const override { return name_; }
    void access(BusCycle& cycle, Address deviceAddress) override;
    void reset(bool asserted) override;

    // the iwm half, until unlocked
    Iwm& iwm() { return iwm_; }
    const Iwm& iwm() const { return iwm_; }

    void attachSelect(Signal& line) { select_ = &line; iwm_.attachSelect(line); }
    void setInternalDrive(FloppyDrive& drive) {
        internal_ = &drive;
        iwm_.setInternalDrive(drive);
    }

    bool ismSelected() const { return ism_; }
    unsigned unlockProgress() const { return unlock_; }
    unsigned long long unlocks() const { return unlocks_; }

    // --- ism state ---

    uint8_t modeRegister() const { return mode_; }
    uint8_t setupRegister() const { return setup_; }
    uint8_t phaseRegister() const { return phase_; }
    uint8_t errorRegister() const { return error_; }
    uint8_t parameter(unsigned i) const {
        return i < kParameterBytes ? parameters_[i] : 0u;
    }
    unsigned fifoDepth() const { return fifoCount_; }
    // bytes delivered, and bytes missed
    unsigned long long bytesDelivered() const { return delivered_; }
    unsigned long long bytesMissed() const { return missed_; }
    // mfm bytes taken, and overruns
    unsigned long long mfmBytesTaken() const { return mfmTaken_; }
    unsigned long long mfmOverruns() const { return mfmOverruns_; }

    // dma request for the iifx's iop (IOP SWIM Driver ERS)
    bool dmaRequest();

    // SEL from the hdsel pin, as on the iifx
    void selFromHdsel(bool on) { selFromHdsel_ = on; }

private:
    void accessIsm(BusCycle& cycle, unsigned which);
    // catch up and take what has passed
    void advance();
    FloppyDrive& currentDrive();
    void applyEnables();
    unsigned driveRegisterAddress() const;
    void writeMode(uint8_t value, bool ones);
    void selectIsm(bool ism);
    void clearFifo();
    unsigned parameterCount() const {
        return swim2_ ? kSwim2ParameterBytes : kParameterBytes;
    }
    // the swim ii has its own gcr write bit
    bool gcrWrites() const {
        return swim2_ ? (setup_ & kSetupBypassTrans) != 0 : (setup_ & kSetupGcr) != 0;
    }
    void raiseError(uint8_t bit);
    uint8_t handshakeRegister();
    uint8_t takeByte(bool fromMark);

    std::string name_;
    Machine& machine_;
    unsigned registerShift_;
    FloppyDrive* internal_;
    FloppyDrive* external_;
    Signal* select_ = nullptr;
    Iwm iwm_;
    bool swim2_ = false;

    bool ism_ = false;
    bool selFromHdsel_ = false;
    unsigned unlock_ = 0;
    unsigned long long unlocks_ = 0;

    uint8_t mode_ = 0;
    uint8_t setup_ = 0;
    uint8_t phase_ = kPhaseReset;
    uint8_t error_ = 0;
    uint8_t iwmConfig_ = 0;
    uint8_t parameters_[kParameterBytes] = {};
    unsigned parameterAt_ = 0;

    // each entry keeps the crc after it (page 25)
    struct Entry {
        uint8_t value = 0;
        bool mark = false;
        uint16_t crc = 0xFFFF;
    };
    Entry fifo_[kFifoBytes];
    unsigned fifoCount_ = 0;
    uint16_t crc_ = 0xFFFF;
    // a run of marks restarts the crc once
    bool lastWrittenWasMark_ = false;

    bool hunting_ = true;
    // the byte grid once a mark is found
    uint64_t nextByteSlot_ = 0;
    bool previousBit_ = false;
    bool inMarks_ = false;
    void readOnGrid(FloppyDrive& drive);
    uint64_t serial_ = 0;
    bool serialValid_ = false;

    // 2-byte write fifo (page 13)
    struct WriteEntry {
        uint8_t value = 0;
        bool mark = false;
        // a crc request, filled when it reaches the head
        bool crc = false;
    };
    WriteEntry writeFifo_[kFifoBytes];
    unsigned writeCount_ = 0;
    Tick nextByteTick_ = 0;
    bool writing_ = false;

    // the last data bit, for the next clock
    bool writePrevBit_ = false;
    // the second crc byte waits here
    uint8_t pendingCrcLow_ = 0;
    bool crcPending_ = false;

    unsigned long long delivered_ = 0;
    unsigned long long missed_ = 0;
    unsigned long long mfmTaken_ = 0;
    unsigned long long mfmOverruns_ = 0;
    // lstrb rise time, for drive writes
    Tick strobeRaisedAt_ = 0;
    bool strobeHigh_ = false;
};

}  // namespace happymac
