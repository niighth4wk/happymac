// mesh.cpp - apple's mesh scsi controller
// references: MESH SCSI Controller rev 5.3 (Apple, 29 September 1995); MESH Users Guide rev 2.1 (21 February 1996);
//             PowerPC Microprocessor CHRP I/O Device Reference 1.0 ch. 12

#include "happymac/devices/scsi/mesh.hpp"

#include <algorithm>
#include <cstdio>

namespace happymac {

namespace {

// arbitration: the bus free this long, then the ids settle (rev 5.3, "Arbitrate")
constexpr double kBusFreeSeconds = 1200e-9, kArbitrationSeconds = 2400e-9;
constexpr double kTimeoutCountSeconds = 10e-3;  // "Each count represents 10 milliseconds"
constexpr unsigned kQuietCommandClocks = 3;
// "about 12MB/s on reads and 8 MB/s on writes", at the least sync period, 2 (Users Guide 6)
constexpr double kReadByteSeconds = 1.0 / 12e6, kWriteByteSeconds = 1.0 / 8e6;
constexpr unsigned kLeastPeriod = 2;

// MSG, C/D, I/O of each phase command, from 3 (table 1)
constexpr uint8_t kPhaseOf[] = {2, 3, 0, 1, 6, 7};

}  // namespace

Mesh::Mesh(std::string name, ScsiBus& bus, unsigned registerShift, Hertz clock)
    : name_(std::move(name)), bus_(bus), registerShift_(registerShift), clockSeconds_(1.0 / double(clock)) {
    bus_.watch([this] { busChanged(); });
}

void Mesh::attachClock(Scheduler& scheduler, const MasterClock& clock) {
    scheduler_ = &scheduler;
    clock_ = &clock;
}

void Mesh::after(double seconds, std::function<void()> what, const char* label) {
    if (!scheduler_) {
        what();
        return;
    }
    scheduler_->scheduleAfter(std::max<Tick>(1, Tick(seconds * double(clock_->masterRate()))), std::move(what), label);
}

void Mesh::reset(bool asserted) {
    if (!asserted) return;
    bus_.driveRst(false);
    resetChip();
}

// the count, the ids, the sync parameters and the time-out stay
void Mesh::resetChip() {
    ++generation_;
    releaseBus();
    fifo_.clear();
    sequence_ = exception_ = error_ = mask_ = 0;
    step_ = Step::Idle;
    connected_ = receivedByDma_ = wholeCount_ = selectable_ = false;
    releaseTarget();
    burst_ = 0;
    done_ = quiet_ = true;
    if (lines_) lines_();
}

void Mesh::releaseBus() {
    ackHeld_ = ackWaits_ = false;
    bus_.driveSel(false);
    bus_.driveBsy(false);
    bus_.driveAtn(false);
    bus_.driveAck(false);
    bus_.driveData(0, false);
}

// --- registers ---

void Mesh::access(BusCycle& c, Address deviceAddress) {
    if (c.kind == AccessKind::InterruptAck) return;
    const unsigned reg = unsigned(deviceAddress >> registerShift_) & 0xFu;
    if (c.kind == AccessKind::Write) {
        writeRegister(reg, uint8_t(c.data));
        c.completeWrite();
        if (lines_) lines_();
        return;
    }
    c.completeRead(BusData(readRegister(reg)));
    // only the fifo moves when read
    c.steady = reg != kFifo;
    if (reg == kFifo && lines_) lines_();
}

uint8_t Mesh::interruptBits() const {
    return uint8_t((error_ ? kIntError : 0) | (exception_ ? kIntException : 0) | (done_ ? kIntCommandDone : 0));
}

uint8_t Mesh::readRegister(unsigned reg) {
    switch (reg) {
        case kCount0: return uint8_t(count_);
        case kCount1: return uint8_t(count_ >> 8);
        case kFifo: {
            // "If this bit is enabled, FIFO accesses are disabled", while the transfer runs
            if (transferring() && (sequence_ & kDma)) return 0;
            const uint8_t v = pop();
            advance();
            return v;
        }
        case kSequence: return sequence_;
        case kBusStatus0:
            return uint8_t((bus_.req() ? kReq : 0) | (bus_.ack() ? kAck : 0) | (bus_.atn() ? kAtnLine : 0) |
                           (bus_.cd() ? kCd : 0) | (bus_.msg() ? kMsg : 0) | (bus_.io() ? kIo : 0));
        case kBusStatus1:
            return uint8_t((bus_.rst() ? kRst : 0) | (bus_.bsy() ? kBsy : 0) | (bus_.sel() ? kSel : 0));
        case kFifoCount: return uint8_t(fifo_.size());
        case kException: return exception_;
        case kError: return error_;
        case kInterruptMask: return mask_;
        case kInterrupt: return interruptBits();
        case kSourceId: return sourceId_;
        case kDestinationId: return destinationId_;
        case kSyncParms: return syncParms_;
        case kMeshId: return kStandaloneId;
        default: return selectionTimeout_;
    }
}

void Mesh::writeRegister(unsigned reg, uint8_t v) {
    switch (reg) {
        case kCount0: count_ = uint16_t((count_ & 0xFF00) | v); break;
        case kCount1: count_ = uint16_t((count_ & 0x00FF) | v << 8); break;
        case kFifo:
            if (transferring() && (sequence_ & kDma)) break;
            push(v);
            advance();
            break;
        case kSequence: command(v); break;
        case kBusStatus0:
            // "can only be written when the Exception register is clear"
            if (exception_) break;
            manual_ = v & (kReq | kMsg | kCd | kIo);
            driveTarget();
            bus_.driveAtn(v & kAtnLine);
            bus_.driveAck(v & kAck);
            break;
        case kBusStatus1:
            if (exception_) break;
            bus_.driveBsy(v & kBsy);
            bus_.driveSel(v & kSel);
            if (bool(v & kRst) != bus_.rst()) bus_.driveRst(v & kRst);
            break;
        case kException: exception_ &= uint8_t(~v); break;
        case kError: error_ &= uint8_t(~v); break;
        case kInterruptMask: mask_ = v & 7; break;
        case kInterrupt:
            if (v & kIntError) error_ = 0;
            if (v & kIntException) exception_ = 0;
            if (v & kIntCommandDone) done_ = false;
            break;
        case kSourceId: sourceId_ = v & 7; break;
        case kDestinationId: destinationId_ = v & 7; break;
        case kSyncParms: syncParms_ = v; break;
        case kSelectionTimeout: selectionTimeout_ = v; break;
        default: break;  // the fifo count and the id are read only
    }
}

// --- the fifo: "it will ALWAYS count down whenever a byte is put into the FIFO" ---

void Mesh::push(uint8_t v) {
    if (fifo_.size() >= kFifoDepth) return;
    fifo_.push_back(v);
    --count_;
    wholeCount_ = false;
}

uint8_t Mesh::pop() {
    if (fifo_.empty()) return 0;
    const uint8_t v = fifo_.front();
    fifo_.pop_front();
    return v;
}

// --- dma ---

unsigned Mesh::dmaBytes() const {
    const bool more = count_ != 0 || wholeCount_;
    if (sending()) {
        if (!(sequence_ & kDma) || !more) return 0;
        const unsigned want = count_ == 1 ? 1 : 2;
        return kFifoDepth - fifo_.size() >= want ? want : 0;
    }
    if (!receivedByDma_) return 0;
    if (fifo_.size() >= 2) return 2;
    return fifo_.size() == 1 && !more ? 1 : 0;
}

bool Mesh::dmaRequest() const { return dmaBytes() != 0; }

uint8_t Mesh::dmaRead() {
    const uint8_t v = pop();
    advance();
    return v;
}

void Mesh::dmaWrite(uint8_t v) {
    push(v);
    advance();
}

// --- commands ---

void Mesh::command(uint8_t v) {
    const unsigned code = v & 0xF;
    // a command over a pending exception or error is an error itself; a reset clears both
    if ((exception_ || error_) && code != kResetMesh) {
        error_ |= kSequenceError;
        return;
    }
    sequence_ = v;
    ++commands_;
    ++generation_;
    done_ = quiet_ = false;
    receivedByDma_ = false;
    if ((v & kTargetMode) && code == kSelect) {
        notBuilt("reselection");
        return;
    }
    if ((v & kTargetMode) && code >= kCommandPhase && code <= kBusFree) {
        targetCommand(code);
        return;
    }
    const uint64_t mine = generation_;
    switch (code) {
        case 0: step_ = Step::Idle; return;
        case kArbitrate:
            step_ = Step::WaitFree;
            break;
        case kSelect: {
            // its own BSY is still up: it looks for the target's once that is released
            step_ = Step::Idle;
            bus_.driveAtn(v & kAtn);
            bus_.driveData(uint8_t(1u << sourceId_ | 1u << destinationId_), true);
            after(selectionTimeout_ * kTimeoutCountSeconds, [this, mine] {
                if (mine != generation_ || step_ != Step::Selecting) return;
                releaseBus();
                finish(kSelectionTimedOut);
                if (lines_) lines_();
            }, "MESH selection time-out");
            bus_.driveBsy(false);
            step_ = Step::Selecting;
            break;
        }
        case kCommandPhase: case kStatusPhase: case kDataOut: case kDataIn: case kMessageOut: case kMessageIn:
            phase_ = kPhaseOf[code - kCommandPhase];
            if ((phase_ & ~1u) == 0 && (syncParms_ >> 4)) {
                notBuilt("a synchronous transfer");
                return;
            }
            // 0 is 64k; with bytes already in the fifo it is just those (rev 5.3, "Transfer Count", "FIFO Count")
            wholeCount_ = count_ == 0 && fifo_.empty();
            receivedByDma_ = (v & kDma) && (phase_ & 1);
            // the last command's ACK goes before a request already up can be taken
            step_ = Step::Idle;
            bus_.driveAtn(v & kAtn);
            release();
            step_ = Step::Transfer;
            break;
        case kBusFree:
            step_ = Step::FreeWait;
            release();
            break;
        case kResetMesh: resetChip(); return;
        default: {
            // parity is always good here and no target reselects
            step_ = Step::Idle;
            if (v & kTargetMode) {
                if (code == kEnableReselect) selectable_ = true;
                if (code == kDisableReselect) selectable_ = false;
            }
            if (code == kFlushFifo) fifo_.clear();
            after(kQuietCommandClocks * clockSeconds_, [this, mine] {
                if (mine != generation_) return;
                done_ = quiet_ = true;
                if (lines_) lines_();
            }, "MESH command");
            answerSelection();
            return;
        }
    }
    advance();
}

// --- as a target: apple's scsi disk mode code (rom 276EC1F1, $21420-$21C9E) shows what rev 5.3 leaves out ---

// "MESH will set the Msg, CD, and IO signal to the appropriate state and begin the Req/Ack activity"
void Mesh::targetCommand(unsigned code) {
    if (code == kBusFree) {
        releaseTarget();
        finish();
        if (lines_) lines_();
        return;
    }
    phase_ = targetPhase_ = kPhaseOf[code - kCommandPhase];
    wholeCount_ = count_ == 0 && fifo_.empty();
    receivedByDma_ = (sequence_ & kDma) && !(phase_ & 1);
    reqUp_ = ackSeen_ = false;
    bus_.targetDriveData(0, false);
    step_ = Step::TargetTransfer;
    driveTarget();
    advance();
}

// the chip answers with BSY by itself: apple's code only waits for SEL to go
void Mesh::answerSelection() {
    if (!selectable_ || selected_ || bus_.rst() || !bus_.sel() || bus_.bsy() || bus_.io() ||
        !(bus_.data() >> sourceId_ & 1))
        return;
    selectable_ = false;
    selected_ = true;
    targetPhase_ = 0;
    const bool atn = bus_.atn();
    // "the FIFO will contain the image of the selection phase data"
    push(bus_.data());
    exception_ |= atn ? kSelectedWithAtn : kSelected;
    driveTarget();
    bus_.targetDriveBsy(true);
}

void Mesh::driveTarget() {
    const unsigned phase = (selected_ ? targetPhase_ : 0u) | (manual_ & kMsg ? 4u : 0u) | (manual_ & kCd ? 2u : 0u) |
                           (manual_ & kIo ? 1u : 0u);
    bus_.targetDrivePhase(phase & 4, phase & 2, phase & 1);
    bus_.targetDriveReq(reqUp_ || (manual_ & kReq));
}

void Mesh::releaseTarget() {
    selected_ = reqUp_ = ackSeen_ = false;
    targetPhase_ = manual_ = 0;
    bus_.targetDriveData(0, false);
    driveTarget();
    bus_.targetDriveBsy(false);
}

// one edge of a byte's REQ and ACK; false when it must wait
bool Mesh::targetStep() {
    const bool output = phase_ & 1, more = count_ != 0 || wholeCount_;
    if (reqUp_) {
        if (!bus_.ack()) return false;
        if (!output) push(bus_.data());
        ++bytes_;
        reqUp_ = false;
        ackSeen_ = true;
        driveTarget();
        return true;
    }
    if (ackSeen_) {
        if (bus_.ack()) return false;
        ackSeen_ = false;
        bus_.targetDriveData(0, false);
        // ATN is compared "on the trailing edge of the Ack signal", with the last byte's too
        if (bus_.atn() != bool(sequence_ & kAtn)) {
            finish(kPhaseMismatch);
            return false;
        }
        return true;
    }
    // done with the count out and the fifo empty; without dma the bytes in are there to read
    if (!more && (fifo_.empty() || (!output && !(sequence_ & kDma)))) {
        finish();
        return false;
    }
    if (bus_.ack() || (output ? fifo_.empty() : !more || fifo_.size() >= kFifoDepth)) return false;
    if (!paced()) return false;
    if (output) bus_.targetDriveData(pop(), true);
    reqUp_ = true;
    driveTarget();
    return true;
}

// "the Ack signal is left asserted until a subsequent command implies that it be negated"
void Mesh::release() {
    if (!ackHeld_) return;
    ackHeld_ = false;
    bus_.driveAck(false);
    bus_.driveData(0, false);
}

// CmdDone "is always set regardless of the success or failure" (Grand Central ERS 12.1.1)
void Mesh::finish(uint8_t exceptions) {
    step_ = Step::Idle;
    exception_ |= exceptions;
    done_ = true;
    quiet_ = false;
}

// --- the sequencer ---

void Mesh::busChanged() {
    if (bus_.rst() && !wasReset_) {
        wasReset_ = true;
        ++generation_;
        const bool busy = step_ != Step::Idle;
        connected_ = selectable_ = false;
        releaseBus();
        releaseTarget();
        error_ |= kScsiReset;
        if (busy) finish();
        if (lines_) lines_();
        return;
    }
    wasReset_ = bus_.rst();
    if (selectable_ && bus_.sel()) {
        answerSelection();
        if (selected_ && lines_) lines_();
    }
    if (step_ != Step::Idle || connected_ || ackWaits_) advance();
}

void Mesh::advance() {
    if (advancing_) {
        again_ = true;
        return;
    }
    advancing_ = true;
    do {
        again_ = false;
        while (step()) {}
    } while (again_);
    advancing_ = false;
    if (lines_) lines_();
}

bool Mesh::step() {
    if (connected_ && !bus_.bsy()) {
        connected_ = false;
        releaseBus();
        if (step_ == Step::FreeWait) {
            finish();
        } else {
            // "released the Bsy signal somewhere between successful Selection, and ... BusFree"
            error_ |= kUnexpectedDisconnect;
            if (step_ != Step::Idle) finish();
        }
        return false;
    }
    if (ackWaits_) {
        if (bus_.req()) return false;
        ackWaits_ = false;
        bus_.driveAck(false);
        bus_.driveData(0, false);
        return true;
    }
    const uint64_t mine = generation_;
    switch (step_) {
        case Step::WaitFree:
            if (!bus_.free()) return false;
            step_ = Step::Arbitrating;
            after(kBusFreeSeconds, [this, mine] {
                if (mine != generation_ || step_ != Step::Arbitrating) return;
                if (!bus_.free()) {
                    step_ = Step::WaitFree;
                    advance();
                    return;
                }
                bus_.driveData(uint8_t(1u << sourceId_), true);
                bus_.driveBsy(true);
                after(kArbitrationSeconds, [this, mine] {
                    if (mine != generation_ || step_ != Step::Arbitrating) return;
                    // a higher id, or another's SEL, wins
                    if (bus_.sel() || (bus_.data() >> sourceId_) > 1) {
                        releaseBus();
                        finish(kArbitrationLost);
                    } else {
                        bus_.driveSel(true);
                        finish();
                    }
                    if (lines_) lines_();
                }, "MESH arbitration");
            }, "MESH bus free");
            return false;
        case Step::Selecting:
            if (!bus_.bsy()) return false;
            connected_ = true;
            finish();
            bus_.driveSel(false);
            bus_.driveData(0, false);
            return false;
        case Step::Transfer: return transferStep();
        case Step::TargetTransfer: return targetStep();
        case Step::FreeWait:
            if (!connected_) {
                if (!bus_.bsy()) finish();
                return false;
            }
            if (bus_.req()) finish(kPhaseMismatch);
            return false;
        default: return false;
    }
}

// one byte of the phase; false when it must wait
bool Mesh::transferStep() {
    if (!connected_) {
        // no target: nothing will ever ask
        return false;
    }
    const bool input = phase_ & 1, more = count_ != 0 || wholeCount_;
    // the last byte in waits for the dma to take it
    if (input && !more) {
        if (fifo_.empty()) finish();
        return false;
    }
    if (!bus_.req()) return false;
    if (busPhase() != phase_) {
        finish(kPhaseMismatch);
        return false;
    }
    if (input ? fifo_.size() >= kFifoDepth : fifo_.empty()) return false;
    if (!paced()) return false;
    ++bytes_;
    bool last;
    if (input) {
        const uint8_t v = bus_.data();
        push(v);
        last = count_ == 0;
    } else {
        bus_.driveData(pop(), true);
        last = fifo_.empty() && !more;
    }
    if (last) {
        // the count is out: ACK hangs; without dma the byte in is there to read (Users Guide 2, 8)
        ackHeld_ = true;
        if (!input || !(sequence_ & kDma)) finish();
        bus_.driveAck(true);
        return true;
    }
    ackWaits_ = true;
    bus_.driveAck(true);
    return true;
}

// the chip's own rate
bool Mesh::paced() {
    if (!scheduler_) return true;
    const Tick now = scheduler_->now();
    if (now < busyUntil_) {
        if (!wakeSet_) {
            wakeSet_ = true;
            scheduler_->scheduleAfter(busyUntil_ - now, [this] {
                wakeSet_ = false;
                burst_ = 0;
                advance();
            }, "MESH transfer");
        }
        return false;
    }
    const unsigned period = std::max<unsigned>(syncParms_ & 0xF, kLeastPeriod) - kLeastPeriod;
    const double byte = ((phase_ & 1) ? kReadByteSeconds : kWriteByteSeconds) + period * clockSeconds_;
    if (++burst_ == kFifoDepth) {
        burst_ = 0;
        busyUntil_ = now + Tick(byte * kFifoDepth * double(clock_->masterRate()));
    }
    return true;
}

// --- instruments ---

std::string Mesh::describe() const {
    static const char* const kSteps[] = {"idle", "waiting for the bus", "arbitrating", "selecting", "transferring",
                                         "waiting for bus free", "transferring as a target"};
    char text[320];
    std::snprintf(text, sizeof text,
                  "%s: %s, sequence $%02X, count %u, fifo %u, exception $%02X, error $%02X, done %d, mask $%02X, "
                  "sync $%02X, ids %u to %u; %llu command(s), %llu byte(s); bus%s%s%s%s%s phase %u",
                  name_.c_str(), kSteps[unsigned(step_)], unsigned(sequence_), unsigned(count_), unsigned(fifo_.size()),
                  unsigned(exception_), unsigned(error_), int(done_), unsigned(mask_), unsigned(syncParms_),
                  unsigned(sourceId_), unsigned(destinationId_), commands_, bytes_, bus_.bsy() ? " BSY" : "",
                  bus_.sel() ? " SEL" : "", bus_.req() ? " REQ" : "", bus_.ack() ? " ACK" : "", bus_.atn() ? " ATN" : "",
                  busPhase());
    return text;
}

}  // namespace happymac
