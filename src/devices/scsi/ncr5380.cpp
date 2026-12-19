// ncr5380.cpp - the ncr 5380 scsi interface chip
// references: NCR 5380/53C80 SCSI Interface Chip Design Manual SP-1051 (March 1986, May 1985)

#include "happymac/devices/scsi/ncr5380.hpp"

namespace happymac {

Ncr5380::Ncr5380(std::string name, ScsiBus& bus, unsigned registerSelectShift,
                 unsigned dackAddressBit)
    : name_(std::move(name)),
      bus_(bus),
      registerShift_(registerSelectShift),
      dackBit_(dackAddressBit) {
    bus_.watch([this] { busSettled(); });
}

// phase mismatch interrupt on REQ's rise in dma mode (8.5)
void Ncr5380::busSettled() {
    // data drivers follow I/O and the phase
    updateDataDrivers();

    // scsi bus reset interrupts (8.3); from elsewhere, a chip reset
    const bool rst = bus_.rst();
    if (rst && !lastRst_ && !(initiatorCommand_ & kIcAssertRst)) {
        lastRst_ = true;
        busResetReceived();
        return;
    }
    lastRst_ = rst;

    // selection interrupt on the condition's arrival (8.1)
    const bool selected = bus_.sel() && !bus_.bsy() && (bus_.data() & selectEnable_) != 0;
    if (selected && !lastSelected_) {
        interruptLatched_ = true;
        updateIrq();
    }
    lastSelected_ = selected;

    const bool req = bus_.req();
    const bool rising = req && !lastReq_;
    lastReq_ = req;

    // a held ACK drops once REQ has
    if (ackHeld_ && !req) {
        ackHeld_ = false;
        bus_.driveAck(false);
    }

    // dma initiator receive: the chip acknowledges itself (11.6)
    // so it runs one byte ahead of the program
    if (dmaInitiatorReceive_ && (mode_ & kModeDma) != 0 && req &&
        !inputLatched_ && !bus_.ack() && phaseMatches()) {
        inputData_ = bus_.data();
        inputLatched_ = true;
        bus_.driveAck(true);
        return;
    }

    if (!rising) return;
    if ((mode_ & kModeDma) == 0) return;
    if (phaseMatches()) return;
    interruptLatched_ = true;
    updateIrq();
}

void Ncr5380::attachInterrupt(Signal& line) {
    irq_ = &line;
    irqDriver_ = line.addDriver();
    updateIrq();
}

void Ncr5380::reset(bool asserted) {
    if (!asserted) return;
    // external reset clears the chip, not the bus (9)
    outputData_ = initiatorCommand_ = mode_ = targetCommand_ = 0;
    selectEnable_ = inputData_ = 0;
    arbitrationLost_ = arbitrationInProgress_ = false;
    interruptLatched_ = endOfDma_ = false;
    dmaInitiatorReceive_ = inputLatched_ = ackHeld_ = false;
    bus_.driveSel(false);
    bus_.driveBsy(false);
    bus_.driveAtn(false);
    bus_.driveAck(false);
    updateDataDrivers();
    updateIrq();
}

// rst from another device: chip reset, irq (9.2)
void Ncr5380::busResetReceived() {
    outputData_ = mode_ = targetCommand_ = selectEnable_ = 0;
    initiatorCommand_ = static_cast<uint8_t>(initiatorCommand_ & kIcAssertRst);
    inputData_ = 0;
    arbitrationLost_ = arbitrationInProgress_ = false;
    endOfDma_ = false;
    dmaInitiatorReceive_ = inputLatched_ = ackHeld_ = false;
    lastSelected_ = false;
    interruptLatched_ = true;
    bus_.driveSel(false);
    bus_.driveBsy(false);
    bus_.driveAtn(false);
    bus_.driveAck(false);
    updateDataDrivers();
    updateIrq();
}

// what the chip drives on DB0-DB7 (6.2, 6.3)
void Ncr5380::updateDataDrivers() {
    bool enabled = arbitrationInProgress_;
    if (!enabled && (initiatorCommand_ & kIcAssertDataBus) && !(initiatorCommand_ & kIcAssertRst))
        enabled = !(mode_ & kModeTargetMode) && !bus_.io() && phaseMatches();
    const uint8_t value = enabled ? outputData_ : 0;
    if (enabled == dataDriven_ && value == dataDrivenValue_) return;
    dataDriven_ = enabled;
    dataDrivenValue_ = value;
    bus_.driveData(value, enabled);
}

// --- bus access ---

void Ncr5380::access(BusCycle& cycle, Address deviceAddress) {
    if (cycle.kind == AccessKind::InterruptAck) return;

    // $580drn: d asserts DACK, n the register (IM IV)
    const bool dack = (deviceAddress & (Address(1) << dackBit_)) != 0;

    // a DACK cycle selects the data register, not by address
    unsigned reg = (deviceAddress >> registerShift_) & 0x7u;
    if (dack) reg = (cycle.kind == AccessKind::Write) ? kCurrentData : kInputData;

    // the board holds the cpu until DRQ, at its handshake address
    const bool handshake = handshakeBit_ < 0 ||
                           (deviceAddress & (Address(1) << handshakeBit_)) != 0;
    if (dack && handshake && pseudoDmaHoldoff_ && !dmaRequest()) {
        ++heldCycles_;
        cycle.termination = Termination::Pending;
        return;
    }

    if (cycle.kind == AccessKind::Write) {
        write(reg, static_cast<uint8_t>(cycle.data), dack);
        cycle.completeWrite();
        return;
    }
    cycle.completeRead(static_cast<BusData>(read(reg, dack)));
}

// --- registers ---

uint8_t Ncr5380::currentStatus() const {
    uint8_t v = 0;
    if (bus_.rst()) v |= kStatusRst;
    if (bus_.bsy()) v |= kStatusBsy;
    if (bus_.req()) v |= kStatusReq;
    if (bus_.msg()) v |= kStatusMsg;
    if (bus_.cd()) v |= kStatusCd;
    if (bus_.io()) v |= kStatusIo;
    if (bus_.sel()) v |= kStatusSel;
    // parity is always good here
    return v;
}

bool Ncr5380::phaseMatches() const {
    // phase match is live, not latched
    const uint8_t live = static_cast<uint8_t>((bus_.msg() ? kTcAssertMsg : 0) |
                                              (bus_.cd() ? kTcAssertCd : 0) |
                                              (bus_.io() ? kTcAssertIo : 0));
    return live == (targetCommand_ & kTcPhaseMask);
}

bool Ncr5380::dmaRequest() const {
    if ((mode_ & kModeDma) == 0) return false;
    // initiator receive: DRQ offers the latched byte (T7)
    if (dmaInitiatorReceive_) return inputLatched_;
    // sending: the next byte's request
    return bus_.req() && !ackHeld_;
}

// ACK drops after DACK and REQ false (11.6, T8)
void Ncr5380::holdAckUntilReqFalls() {
    ackHeld_ = true;
    if (!bus_.req()) {
        ackHeld_ = false;
        bus_.driveAck(false);
    }
}

uint8_t Ncr5380::busAndStatus() const {
    uint8_t v = 0;
    if (endOfDma_) v |= kBsEndOfDma;
    // DMA REQUEST is the DRQ pin (6.7)
    if (dmaRequest()) v |= kBsDmaRequest;
    if (interruptLatched_) v |= kBsInterruptActive;
    if (phaseMatches()) v |= kBsPhaseMatch;
    if (bus_.atn()) v |= kBsAtn;
    if (bus_.ack()) v |= kBsAck;
    return v;
}

uint8_t Ncr5380::read(unsigned reg, bool dack) {
    switch (reg) {
        case kCurrentData:
            // the live scsi data bus
            return bus_.data();

        case kInitiatorCommand: {
            // AIP and LA replace bits 6-5 on read
            uint8_t v = static_cast<uint8_t>(initiatorCommand_ & 0x9Fu);
            if (arbitrationInProgress_) v |= kIcAip;
            if (arbitrationLost_) v |= kIcLostArbitration;
            return v;
        }

        case kMode: return mode_;
        case kTargetCommand: return targetCommand_;
        case kCurrentStatus: return currentStatus();
        case kBusAndStatus: return busAndStatus();

        case kInputData:
            // latched data; under DACK the pseudo-dma path
            if (dack && dmaInitiatorReceive_) {
                // DACK takes the latched byte and releases ACK
                // nothing latched: the register's old byte
                const uint8_t v = inputData_;
                inputLatched_ = false;
                holdAckUntilReqFalls();
                return v;
            }
            if (dack) {
                const uint8_t v = bus_.data();
                // dma mode: the chip drives ACK
                ackHeld_ = true;
                bus_.driveAck(true);
                if (ackHeld_) holdAckUntilReqFalls();
                return v;
            }
            return inputData_;

        case kResetParityInterrupt:
            // reading port 7 clears parity, irq, busy error (6.9)
            interruptLatched_ = false;
            endOfDma_ = false;
            updateIrq();
            return 0;

        default: return 0;
    }
}

void Ncr5380::write(unsigned reg, uint8_t value, bool dack) {
    switch (reg) {
        case kCurrentData:
            outputData_ = value;
            // phase mismatch: a DACK write goes nowhere (8.5)
            if (dack && (mode_ & kModeDma) && !phaseMatches()) break;
            // whether this reaches the cable
            updateDataDrivers();
            if (dack && (mode_ & kModeDma)) {
                ackHeld_ = true;
                bus_.driveAck(true);
                if (ackHeld_) holdAckUntilReqFalls();
            }
            break;

        case kInitiatorCommand:
            applyInitiatorCommand(value);
            break;

        case kMode: {
            const uint8_t previous = mode_;
            mode_ = value;
            // clearing dma mode halts it (10.5.3)
            if ((previous & kModeDma) && !(value & kModeDma)) {
                dmaInitiatorReceive_ = false;
                inputLatched_ = false;
                ackHeld_ = false;
                bus_.driveAck(false);
            }
            // arbitration waits for bus free
            if ((value & kModeArbitrate) && !(previous & kModeArbitrate)) {
                arbitrationLost_ = false;
                arbitrationInProgress_ = false;
                if (bus_.free()) {
                    // AIP: BSY and the id asserted
                    arbitrationInProgress_ = true;
                    updateDataDrivers();
                    bus_.driveBsy(true);
                }
            }
            if (!(value & kModeArbitrate)) {
                // AIP stays until ARBITRATE is reset
                arbitrationInProgress_ = false;
                arbitrationLost_ = false;
            }
            updateDataDrivers();
            break;
        }

        case kTargetCommand:
            targetCommand_ = static_cast<uint8_t>(value & 0x0Fu);
            updateDataDrivers();
            break;

        case kCurrentStatus:
            // select enable mask (6.6)
            selectEnable_ = value;
            lastSelected_ = false;
            bus_.settle();
            break;

        case kBusAndStatus:      // Start DMA Send
        case kInputData:         // Start DMA Target Receive
            // dma mode must be set first; the bus paces it
            endOfDma_ = false;
            dmaInitiatorReceive_ = false;
            break;

        case kResetParityInterrupt:  // Start DMA Initiator Receive
            endOfDma_ = false;
            dmaInitiatorReceive_ = true;
            // the strobe keeps the latched byte and DRQ (6.7)
            // settle now: the target may already be asking
            bus_.settle();
            break;

        default: break;
    }
}

void Ncr5380::applyInitiatorCommand(uint8_t value) {
    const uint8_t previous = initiatorCommand_;
    initiatorCommand_ = value;

    // ASSERT RST resets the chip too
    if ((value & kIcAssertRst) && !(previous & kIcAssertRst)) {
        bus_.driveRst(true);
        interruptLatched_ = true;
        outputData_ = mode_ = targetCommand_ = selectEnable_ = 0;
        inputData_ = 0;
        arbitrationInProgress_ = arbitrationLost_ = false;
        ackHeld_ = false;
        initiatorCommand_ = kIcAssertRst;
        bus_.driveSel(false);
        bus_.driveBsy(false);
        bus_.driveAtn(false);
        bus_.driveAck(false);
        updateDataDrivers();
        updateIrq();
        return;
    }
    if (!(value & kIcAssertRst) && (previous & kIcAssertRst))
        bus_.driveRst(false);

    // SEL and ATN together from one write
    updateDataDrivers();
    bus_.driveBsy((value & kIcAssertBsy) != 0);
    bus_.driveAtn((value & kIcAssertAtn) != 0);
    // dma mode owns ACK; otherwise this bit is the handshake
    if (!dmaInitiatorReceive_ && !ackHeld_) bus_.driveAck((value & kIcAssertAck) != 0);
    bus_.driveSel((value & kIcAssertSel) != 0);
}

void Ncr5380::updateIrq() {
    if (irq_) irq_->drive(irqDriver_, interruptLatched_);
}

}  // namespace happymac
