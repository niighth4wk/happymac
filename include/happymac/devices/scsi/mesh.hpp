// mesh.hpp - apple's mesh scsi controller
// references: MESH SCSI Controller rev 5.3 (Apple, 29 September 1995); MESH Users Guide rev 2.1 (21 February 1996);
//             PowerPC Microprocessor CHRP I/O Device Reference 1.0 ch. 12

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"

namespace happymac {

// a host told which phase to expect next; it runs that phase and stops
// or a target, for scsi disk mode, that drives the phases itself
// not modelled: reselection, synchronous transfers, parity
class Mesh : public Device {
public:
    // --- registers, by address A3-A0 ---
    enum Reg : unsigned {
        kCount0 = 0x0, kCount1 = 0x1, kFifo = 0x2, kSequence = 0x3, kBusStatus0 = 0x4, kBusStatus1 = 0x5,
        kFifoCount = 0x6, kException = 0x7, kError = 0x8, kInterruptMask = 0x9, kInterrupt = 0xA, kSourceId = 0xB,
        kDestinationId = 0xC, kSyncParms = 0xD, kMeshId = 0xE, kSelectionTimeout = 0xF,
    };
    // --- the sequence register ---
    static constexpr uint8_t kDma = 1u << 7, kTargetMode = 1u << 6, kAtn = 1u << 5, kActiveNegation = 1u << 4;
    enum Command : uint8_t {
        kArbitrate = 0x1, kSelect = 0x2, kCommandPhase = 0x3, kStatusPhase = 0x4, kDataOut = 0x5, kDataIn = 0x6,
        kMessageOut = 0x7, kMessageIn = 0x8, kBusFree = 0x9, kEnableParity = 0xA, kDisableParity = 0xB,
        kEnableReselect = 0xC, kDisableReselect = 0xD, kResetMesh = 0xE, kFlushFifo = 0xF,
    };
    static constexpr uint8_t kReq = 1u << 5, kAck = 1u << 4, kAtnLine = 1u << 3, kMsg = 1u << 2, kCd = 1u << 1,
                             kIo = 1u << 0;  // bus status 0 (CHRP table 292; rev 5.3 draws MSG and CD the other way)
    static constexpr uint8_t kRst = 1u << 7, kBsy = 1u << 6, kSel = 1u << 5;     // bus status 1
    static constexpr uint8_t kArbitrationLost = 1u << 2, kPhaseMismatch = 1u << 1, kSelectionTimedOut = 1u << 0;
    static constexpr uint8_t kSelectedWithAtn = 1u << 5, kSelected = 1u << 4;
    static constexpr uint8_t kUnexpectedDisconnect = 1u << 6, kScsiReset = 1u << 5, kSequenceError = 1u << 4;
    static constexpr uint8_t kIntError = 1u << 2, kIntException = 1u << 1, kIntCommandDone = 1u << 0;
    static constexpr unsigned kFifoDepth = 16;
    static constexpr Hertz kClock = 50'000'000;
    static constexpr uint8_t kStandaloneId = 0xE2;  // Users Guide 4

    Mesh(std::string name, ScsiBus& bus, unsigned registerShift, Hertz clock = kClock);

    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }
    void reset(bool asserted) override;
    void access(BusCycle& cycle, Address deviceAddress) override;

    void attachClock(Scheduler& scheduler, const MasterClock& clock);
    void onNotBuilt(std::function<void(const std::string&)> f) { notBuilt_ = std::move(f); }
    // Int, CmdDone, Exception, Error or DReq may have moved
    void onLines(std::function<void()> f) { lines_ = std::move(f); }

    // --- the pins, true when asserted ---
    bool interruptRequest() const { return interruptPin() != 0; }
    // its three pins as dma status bits, low when asserted (Heathrow ERS table 50)
    // done is s5 (Grand Central ERS 12.1.1's text, not its table; rhapsody's driver agrees)
    static constexpr uint8_t kChannelBits = 0xE0;
    uint8_t channelStatus() const {
        return uint8_t((commandDone() ? 0 : 1u << 5) | (exception() ? 0 : 1u << 6) | (error() ? 0 : 1u << 7));
    }
    bool commandDone() const { return done_; }
    bool exception() const { return exception_ != 0; }
    bool error() const { return error_ != 0; }
    bool dmaRequest() const;

    // --- under DAck, 16 bits wide; a last odd byte goes alone ---
    unsigned dmaBytes() const;
    uint8_t dmaRead();
    void dmaWrite(uint8_t value);

    std::string describe() const;

private:
    enum class Step : uint8_t { Idle, WaitFree, Arbitrating, Selecting, Transfer, FreeWait, TargetTransfer };

    uint8_t interruptBits() const;
    uint8_t interruptPin() const { return uint8_t(interruptBits() & mask_ & ~(quiet_ ? kIntCommandDone : 0)); }
    void writeRegister(unsigned reg, uint8_t v);
    uint8_t readRegister(unsigned reg);
    void command(uint8_t v);
    void resetChip();
    void releaseBus();
    void release();                    // the held ACK
    void push(uint8_t v);
    uint8_t pop();
    void finish(uint8_t exceptions = 0);
    void busChanged();
    void advance();
    bool step();
    bool transferStep();
    bool targetStep();
    void targetCommand(unsigned code);
    void answerSelection();
    void driveTarget();
    void releaseTarget();
    bool paced();
    void after(double seconds, std::function<void()> what, const char* label);
    unsigned busPhase() const { return (bus_.msg() ? 4u : 0u) | (bus_.cd() ? 2u : 0u) | (bus_.io() ? 1u : 0u); }
    bool transferring() const { return step_ == Step::Transfer || step_ == Step::TargetTransfer; }
    // I/O is the target's direction: a host's input is a target's output
    bool sending() const { return transferring() && bool(phase_ & 1) == (step_ == Step::TargetTransfer); }
    void notBuilt(const char* what) {
        if (notBuilt_) notBuilt_(name_ + ": " + what);
    }

    std::string name_;
    ScsiBus& bus_;
    unsigned registerShift_;
    double clockSeconds_;
    Scheduler* scheduler_ = nullptr;
    const MasterClock* clock_ = nullptr;
    std::function<void(const std::string&)> notBuilt_;
    std::function<void()> lines_;

    // --- registers ---
    uint16_t count_ = 0;
    std::deque<uint8_t> fifo_;
    uint8_t sequence_ = 0, exception_ = 0, error_ = 0, mask_ = 0, sourceId_ = 0, destinationId_ = 0, syncParms_ = 0,
            selectionTimeout_ = 0;
    bool done_ = true;   // set after a reset
    bool quiet_ = true;  // done, by a command that makes no interrupt

    // --- the sequencer ---
    Step step_ = Step::Idle;
    unsigned phase_ = 0;
    bool wholeCount_ = false;  // a count of 0 is 64k until its first byte
    bool connected_ = false;
    bool ackHeld_ = false;     // the last byte's, until the next command
    bool ackWaits_ = false;    // ACK up until REQ falls
    bool receivedByDma_ = false;
    bool wasReset_ = false;
    // --- as a target ---
    bool selectable_ = false;     // enabled, until it is selected
    bool selected_ = false;       // holds BSY for a host
    bool reqUp_ = false, ackSeen_ = false;
    uint8_t targetPhase_ = 0;     // the last target command's
    uint8_t manual_ = 0;          // REQ and the phase driven through bus status 0
    uint64_t generation_ = 0;
    // a fifo's worth goes at once, then the time it takes passes
    Tick busyUntil_ = 0;
    unsigned burst_ = 0;
    bool wakeSet_ = false;
    bool advancing_ = false, again_ = false;
    unsigned long long commands_ = 0, bytes_ = 0;
};

}  // namespace happymac
