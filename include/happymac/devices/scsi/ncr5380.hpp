// ncr5380.hpp - the ncr 5380 scsi interface chip
// references: NCR 5380/53C80 SCSI Interface Chip Design Manual SP-1051 (March 1986, May 1985)

#pragma once

#include <cstdint>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// the 5380 interprets nothing; it drives a ScsiBus
// every phase decision belongs to the target
class Ncr5380 : public Device {
public:
    bool isIo() const override { return true; }  // Device::isIo
    // register addresses (section 6)
    enum Reg : unsigned {
        kCurrentData = 0,      ///< read; write is Output Data
        kInitiatorCommand = 1,
        kMode = 2,
        kTargetCommand = 3,
        kCurrentStatus = 4,    ///< read; write is Select Enable
        kBusAndStatus = 5,     ///< read; write is Start DMA Send
        kInputData = 6,        ///< read; write is Start DMA Target Receive
        kResetParityInterrupt = 7,  ///< read; write is Start DMA Initiator Receive
    };

    // initiator command, port 1; reads AIP and LA in bits 6-5
    enum InitiatorCommand : uint8_t {
        kIcAssertRst = 1u << 7,
        kIcTestMode = 1u << 6,
        kIcDiffEnable = 1u << 5,   ///< 5381 only; "not used in the NCR 5380"
        kIcAssertAck = 1u << 4,
        kIcAssertBsy = 1u << 3,
        kIcAssertSel = 1u << 2,
        kIcAssertAtn = 1u << 1,
        kIcAssertDataBus = 1u << 0,
        kIcAip = 1u << 6,          ///< read only
        kIcLostArbitration = 1u << 5,  ///< read only
    };

    // mode, port 2
    enum Mode : uint8_t {
        kModeBlockDma = 1u << 7,
        kModeTargetMode = 1u << 6,
        kModeParityCheck = 1u << 5,
        kModeParityInterrupt = 1u << 4,
        kModeEopInterrupt = 1u << 3,
        kModeMonitorBusy = 1u << 2,
        kModeDma = 1u << 1,
        kModeArbitrate = 1u << 0,
    };

    // target command, port 3; low three bits the phase
    enum TargetCommand : uint8_t {
        kTcAssertReq = 1u << 3,
        kTcAssertMsg = 1u << 2,
        kTcAssertCd = 1u << 1,
        kTcAssertIo = 1u << 0,
        kTcPhaseMask = 0x07u,
    };

    // current scsi bus status, port 4
    // RST BSY REQ MSG C/D I/O SEL DBP (label row, 8.4)
    enum Status : uint8_t {
        kStatusRst = 1u << 7,
        kStatusBsy = 1u << 6,
        kStatusReq = 1u << 5,   ///< confirmed in text
        kStatusMsg = 1u << 4,
        kStatusCd = 1u << 3,
        kStatusIo = 1u << 2,
        kStatusSel = 1u << 1,
        kStatusDbp = 1u << 0,   ///< the surviving label in the figure
    };

    // bus and status, port 5
    enum BusStatus : uint8_t {
        kBsEndOfDma = 1u << 7,
        kBsDmaRequest = 1u << 6,
        kBsParityError = 1u << 5,
        kBsInterruptActive = 1u << 4,
        kBsPhaseMatch = 1u << 3,
        kBsBusyError = 1u << 2,
        kBsAtn = 1u << 1,
        kBsAck = 1u << 0,
    };

    Ncr5380(std::string name, ScsiBus& bus, unsigned registerSelectShift,
            unsigned dackAddressBit);

    const std::string& name() const override { return name_; }
    void access(BusCycle& cycle, Address deviceAddress) override;

    // the DRQ pin: in dma mode it tracks REQ
    bool dmaRequest() const;

    // board holds the cpu until DRQ (GMFH ch. 3)
    // the se's bbu does; the plus's pals do not
    void setPseudoDmaHoldoff(bool holdoff) { pseudoDmaHoldoff_ = holdoff; }
    bool pseudoDmaHoldoff() const { return pseudoDmaHoldoff_; }
    // a board with a separate handshake window holds off only there
    // its plain pseudo-dma window never waits (GMFH figure 3-7)
    void setHandshakeAddressBit(unsigned bit) { handshakeBit_ = int(bit); }
    // cycles held, counted not logged
    unsigned long long heldCycles() const { return heldCycles_; }

    void reset(bool asserted) override;

    // IRQ; the plus wires nothing to it
    Signal& interruptRequest() { return *irq_; }
    void attachInterrupt(Signal& line);

    // --- inspection ---
    uint8_t initiatorCommand() const { return initiatorCommand_; }
    uint8_t modeRegister() const { return mode_; }
    uint8_t targetCommand() const { return targetCommand_; }
    uint8_t currentStatus() const;
    uint8_t busAndStatus() const;
    ScsiBus& bus() { return bus_; }

private:
    uint8_t read(unsigned reg, bool dack);
    void write(unsigned reg, uint8_t value, bool dack);
    void applyInitiatorCommand(uint8_t value);
    bool phaseMatches() const;
    void updateIrq();
    void updateDataDrivers();
    void holdAckUntilReqFalls();
    void busResetReceived();

    std::string name_;
    ScsiBus& bus_;
    unsigned registerShift_;
    unsigned dackBit_;
    bool pseudoDmaHoldoff_ = false;
    int handshakeBit_ = -1;   // -1: every dack address holds off
    unsigned long long heldCycles_ = 0;
    Signal* irq_ = nullptr;
    int irqDriver_ = 0;

    uint8_t outputData_ = 0;
    uint8_t initiatorCommand_ = 0;
    uint8_t mode_ = 0;
    uint8_t targetCommand_ = 0;
    uint8_t selectEnable_ = 0;
    uint8_t inputData_ = 0;
    bool arbitrationLost_ = false;
    bool arbitrationInProgress_ = false;
    bool interruptLatched_ = false;
    bool endOfDma_ = false;
    // REQ when the bus last settled (8.5 is an edge)
    bool lastReq_ = false;
    // port 7 write: the chip runs the receive handshake
    bool dmaInitiatorReceive_ = false;
    // a byte waits in the input data register
    bool inputLatched_ = false;
    // ACK held until the target drops REQ (11.6, T8)
    bool ackHeld_ = false;
    bool dataDriven_ = false;
    uint8_t dataDrivenValue_ = 0;
    // selection and RST last time: edges interrupt (8.1, 8.3)
    bool lastSelected_ = false;
    bool lastRst_ = false;
    void busSettled();
};

}  // namespace happymac
