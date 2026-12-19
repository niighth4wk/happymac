// sonic.cpp - sonic, the dp83932 ethernet controller
// references: National Semiconductor DP83932B data sheet (LAN Databook 1992)

#include "happymac/devices/network/sonic.hpp"

#include <cmath>
#include <cstdio>

namespace happymac {

namespace {

// wire timing and fcs are ethernet's
using ethernet::kBitSeconds;
using ethernet::kPreambleBytes;
using ethernet::kInterframeBits;
using ethernet::kMinimumFrame;
using ethernet::kCablePollSeconds;
uint32_t crc32(const std::vector<uint8_t>& data) { return ethernet::fcs(data); }

}  // namespace

// --- reset ---

void Sonic::reset(bool asserted) {
    if (!asserted) return;
    // hardware reset, register by register (4.3)
    regs_[kCr] = kCrRst | kCrStp | kCrRxDis;
    regs_[kDcr] &= uint16_t(~((1u << 15) | (1u << 13)));
    regs_[kRcr] &= uint16_t(~(kRcrRnt | kRcrBrd | (3u << kRcrLbShift)));
    regs_[kTcr] = kTcrNcrs | kTcrBcm;
    regs_[kImr] = 0;
    regs_[kIsr] = 0;
    regs_[kDcr2] = 0;
    regs_[kEobc] = 0x02F8;
    regs_[kRsc] = 0;
    regs_[kCe] = 0;
    // reset halts the timer without clearing it
    freezeTimer();
    ++transmitGeneration_;
    transmitting_ = false;
    receiveEol_ = false;
    rbaExhausted_ = false;
    updateInterrupt();
}

// software reset bits (4.3)
void Sonic::softwareReset() {
    regs_[kCr] = uint16_t((regs_[kCr] & ~(kCrLcam | kCrRrra | kCrTxp | kCrHtx)) |
                          kCrRst | kCrRxDis);
    freezeTimer();
    ++transmitGeneration_;
    transmitting_ = false;
}

// --- registers ---

void Sonic::access(BusCycle& c, Address offset) {
    if (c.kind == AccessKind::InterruptAck) return;
    const unsigned r = (unsigned(offset) >> 2) & 0x3Fu;
    // D15-D0 are the low half of the long
    if (c.kind == AccessKind::Write) {
        const uint16_t v = uint16_t(c.data);
        if (hook_) hook_(r, true, v);
        writeRegister(r, v);
        c.termination = Termination::Dtack;
        return;
    }
    const uint16_t v = readRegister(r);
    if (hook_) hook_(r, false, v);
    c.completeRead(static_cast<BusData>(v));
}

void Sonic::writeRegister(unsigned r, uint16_t v) {
    switch (r) {
        case kCr: command(v); return;
        // DCR, DCR2 and CE write only in reset
        case kDcr: case kDcr2: case kCe:
            if (inReset()) regs_[r] = v;
            return;
        // writing 1 clears an ISR bit
        case kIsr: {
            const bool rbeCleared = (regs_[kIsr] & kIsrRbe) && (v & kIsrRbe);
            regs_[kIsr] &= uint16_t(~v);
            updateInterrupt();
            // clearing RBE reads the next resource
            if (rbeCleared && rbaExhausted_ && regs_[kRrp] != regs_[kRwp] && !inReset()) {
                rbaExhausted_ = false;
                readResource();
            }
            return;
        }
        // tally writes are inverted
        case kCrct: case kFaet: case kMpt: regs_[r] = uint16_t(~v); return;
        // TPS reads back inverted
        case kTps: regs_[r] = uint16_t(~v); return;
        // the lsb reads 0
        case kRsa: case kRea: case kRrp: case kRwp: case kCdp:
            regs_[r] = uint16_t(v & 0xFFFEu);
            return;
        case kCdc: regs_[r] = uint16_t(v & 0x1Fu); return;
        case kCep: regs_[r] = uint16_t(v & 0x0Fu); return;
        case kSr: case kCap0: case kCap1: case kCap2: return;   // read only
        case kWt0: case kWt1: {
            const bool running = timerRunning_;
            freezeTimer();
            regs_[r] = v;
            if (running) runTimer();
            return;
        }
        default:
            regs_[r] = v;
            return;
    }
}

uint16_t Sonic::readRegister(unsigned r) {
    switch (r) {
        case kTps: return uint16_t(~regs_[r]);
        case kWt0: return uint16_t(timerValue());
        case kWt1: return uint16_t(timerValue() >> 16);
        // CAP2-CAP0 read only in reset
        case kCap0: return uint16_t(cam_[regs_[kCep] & 15u]);
        case kCap1: return uint16_t(cam_[regs_[kCep] & 15u] >> 16);
        case kCap2: return uint16_t(cam_[regs_[kCep] & 15u] >> 32);
        default: return regs_[r];
    }
}

// --- commands ---

void Sonic::command(uint16_t v) {
    // with AST set, a command needs two writes
    if (v & kCrRst) {
        if (!inReset()) softwareReset();
        return;
    }
    if (inReset()) {
        regs_[kCr] &= uint16_t(~kCrRst);
        // clearing RST starts it; the timer resumes
        if (regs_[kCr] & kCrSt) runTimer();
        return;
    }
    // timer start and stop
    if (v & kCrStp) {
        freezeTimer();
        regs_[kCr] = uint16_t((regs_[kCr] & ~kCrSt) | kCrStp);
    } else if (v & kCrSt) {
        regs_[kCr] = uint16_t((regs_[kCr] & ~kCrStp) | kCrSt);
        runTimer();
    }
    // RXEN and RXDIS clear each other
    if (v & kCrRxDis) regs_[kCr] = uint16_t((regs_[kCr] & ~kCrRxEn) | kCrRxDis);
    else if (v & kCrRxEn) regs_[kCr] = uint16_t((regs_[kCr] & ~kCrRxDis) | kCrRxEn);
    if (v & kCrHtx) regs_[kCr] |= kCrHtx;
    if (v & kCrRrra) {
        regs_[kCr] |= kCrRrra;
        readResource();
        regs_[kCr] &= uint16_t(~kCrRrra);   // "When the command has completed, the RRRA bit ... is reset"
    }
    if (v & kCrLcam) {
        regs_[kCr] |= kCrLcam;
        loadCam();
    }
    if (v & kCrTxp) {
        // transmit while transmitting does nothing
        regs_[kCr] |= kCrTxp;
        if (!transmitting_) startTransmit();
    }
}

uint16_t Sonic::readField(uint32_t address) {
    if (!readMemory_) return 0;
    // 32-bit: the field is the low half
    return wide() ? uint16_t(readMemory_(address, 4)) : uint16_t(readMemory_(address, 2));
}

void Sonic::writeField(uint32_t address, uint16_t value) {
    if (!writeMemory_) return;
    // 32-bit: write only the field's half
    writeMemory_(wide() ? address + 2u : address, 2, value);
}

// load cam from the descriptors (4.1.1)
void Sonic::loadCam() {
    const unsigned f = fieldBytes();
    uint32_t at = upper(kUrra) | regs_[kCdp];
    unsigned count = regs_[kCdc] & 0x1Fu;
    while (count-- > 0) {
        const unsigned entry = readField(at) & 15u;
        const uint64_t cap0 = readField(at + f);
        const uint64_t cap1 = readField(at + 2 * f);
        const uint64_t cap2 = readField(at + 3 * f);
        cam_[entry] = cap0 | (cap1 << 16) | (cap2 << 32);
        regs_[kCep] = uint16_t(entry);
        at += 4 * f;
    }
    regs_[kCe] = readField(at);
    at += f;
    regs_[kCdp] = uint16_t(at & 0xFFFEu);
    regs_[kCdc] = 0;
    regs_[kCr] &= uint16_t(~kCrLcam);
    raise(kIsrLcd);
}

// read a resource descriptor; ABE at the last
void Sonic::readResource() {
    const unsigned f = fieldBytes();
    const uint32_t at = upper(kUrra) | regs_[kRrp];
    regs_[kCrba0] = readField(at);
    regs_[kCrba1] = readField(at + f);
    regs_[kRbwc0] = readField(at + 2 * f);
    regs_[kRbwc1] = readField(at + 3 * f);
    uint16_t next = uint16_t(regs_[kRrp] + 4 * f);
    if (next == regs_[kRea]) next = regs_[kRsa];
    regs_[kRrp] = next;
    if (regs_[kRrp] == regs_[kRwp]) {
        rbaExhausted_ = true;
        raise(kIsrRbe);
    }
}

// --- transmitter ---

void Sonic::startTransmit() {
    transmitting_ = true;
    transmitNext();
}

// fetch, gather and send a descriptor (3.5.3.1)
void Sonic::transmitNext() {
    const unsigned f = fieldBytes();
    descriptor_ = upper(kUtda) | (regs_[kCtda] & 0xFFFEu);
    const uint16_t config = readField(descriptor_ + f);
    const uint16_t size = readField(descriptor_ + 2 * f);
    fragments_ = readField(descriptor_ + 3 * f);
    // TCR takes TXpkt.config
    regs_[kTcr] = uint16_t((regs_[kTcr] & 0x0FFFu) | (config & 0xF000u));
    regs_[kTps] = size;
    regs_[kTfc] = uint16_t(fragments_);
    // PINTR interrupts on fetch
    if (config & kTcrPintr) raise(kIsrPint);
    // TCR bits cleared and set per transmission
    regs_[kTcr] = uint16_t((regs_[kTcr] & ~(kTcrExd | kTcrCrsl | kTcrExc | kTcrBcm |
                                            kTcrPtx | kTcrFu | kTcrPmb)) | kTcrNcrs);
    frame_.clear();
    unsigned total = 0;
    for (unsigned i = 0; i < fragments_; ++i) {
        const uint32_t field = descriptor_ + (4 + 3 * i) * f;
        const uint32_t pointer = uint32_t(readField(field)) | (uint32_t(readField(field + f)) << 16);
        const unsigned bytes = readField(field + 2 * f);
        regs_[kTsa0] = uint16_t(pointer);
        regs_[kTsa1] = uint16_t(pointer >> 16);
        regs_[kTfs] = uint16_t(bytes);
        for (unsigned k = 0; k < bytes && readMemory_; ++k)
            frame_.push_back(uint8_t(readMemory_(pointer + k, 1)));
        total += bytes;
    }
    // BCM: sizes disagree, aborted
    if (total != size) {
        regs_[kTcr] = uint16_t(regs_[kTcr] | kTcrBcm);
        transmissionEnded(transmitGeneration_);
        return;
    }
    // CRCI: no fcs
    if (!(regs_[kTcr] & kTcrCrci)) {
        const uint32_t fcs = crc32(frame_);
        for (int k = 0; k < 4; ++k) frame_.push_back(uint8_t(fcs >> (8 * k)));
    }
    const double seconds = double((kPreambleBytes + frame_.size()) * 8u + kInterframeBits) * kBitSeconds;
    const uint64_t g = ++transmitGeneration_;
    if (scheduler_ && clock_)
        scheduler_->scheduleAfter(Tick(std::llround(seconds * double(clock_->masterRate()))),
                                  [this, g] { transmissionEnded(g); }, "SONIC frame");
    else
        transmissionEnded(g);
}

void Sonic::transmissionEnded(uint64_t generation) {
    if (generation != transmitGeneration_ || !transmitting_) return;
    const unsigned f = fieldBytes();
    const unsigned lb = (regs_[kRcr] >> kRcrLbShift) & 3u;
    const bool aborted = (regs_[kTcr] & kTcrBcm) != 0;
    if (!aborted) {
        ++framesSent_;
        // carrier only from endec loopback or a transceiver
        const bool carrier = lb == 2u || (transceiver_ && lb != 1u);
        if (!carrier) regs_[kTcr] |= uint16_t(kTcrCrsl);
        else regs_[kTcr] &= uint16_t(~(kTcrNcrs | kTcrCrsl));
        // PTX
        regs_[kTcr] |= kTcrPtx;
        // HBL without a transceiver's heartbeat
        if ((lb == 0u || lb == 3u) && !transceiver_) raise(kIsrHbl);
    }
    // TCR status into TXpkt.status
    writeField(descriptor_, uint16_t(regs_[kTcr] & 0x07FFu));
    // then DEF and OWC clear
    regs_[kTcr] &= uint16_t(~(kTcrDef | kTcrOwc));
    // loopback modes return the frame
    if (!aborted && (lb == 1u || lb == 2u || (lb == 3u && transceiver_)))
        receive(frame_, true);
    // normal operation: onto the cable
    if (!aborted && lb == 0u && transceiver_ && cable_) cable_->send(frame_);
    if (aborted) {
        // abort ends the command; CTDA stays
        transmitting_ = false;
        regs_[kCr] &= uint16_t(~(kCrTxp | kCrHtx));
        raise(kIsrTxEr | kIsrTxDn);
        return;
    }
    // then the link field's EOL
    const uint16_t link = readField(descriptor_ + (4 + 3 * fragments_) * f);
    regs_[kCtda] = link;
    if ((link & 1u) || (regs_[kCr] & kCrHtx)) {
        // EOL: transmission done, TXP clear
        transmitting_ = false;
        regs_[kCr] &= uint16_t(~(kCrTxp | kCrHtx));
        raise(kIsrTxDn);
        return;
    }
    transmitNext();
}

// --- receiver ---

// cam match (RJCM inverts) or rcr filters
bool Sonic::accepts(const std::vector<uint8_t>& frame, uint16_t& status) const {
    if (frame.size() < 6) return false;
    uint64_t dest = 0;
    for (int k = 5; k >= 0; --k) dest = (dest << 8) | frame[size_t(k)];
    const bool broadcast = dest == 0xFFFFFFFFFFFFull;
    const bool multicast = (frame[0] & 1u) != 0;
    const uint16_t rcr = regs_[kRcr];
    if (broadcast) status |= kRcrBc;
    else if (multicast) status |= kRcrMc;
    // the first wire byte is CAP0's low byte
    bool camMatch = false;
    for (unsigned i = 0; i < 16; ++i)
        if ((regs_[kCe] >> i) & 1u)
            if (cam_[i] == dest) camMatch = true;
    if (regs_[kDcr2] & kDcr2Rjcm) camMatch = !camMatch;
    if (camMatch) return true;
    if (broadcast && (rcr & (kRcrBrd | kRcrAmc))) return true;
    if (multicast && !broadcast && (rcr & kRcrAmc)) return true;
    if (!multicast && (rcr & kRcrPro)) return true;
    return false;
}

// buffer a frame and post its descriptor (3.4.5-3.4.7)
void Sonic::receive(const std::vector<uint8_t>& frame, bool loopback) {
    if (!(regs_[kCr] & kCrRxEn) || inReset()) {
        // MPT: a valid frame, receiver disabled
        if (regs_[kMpt]++ == 0xFFFFu) raise(kIsrMp);
        return;
    }
    uint16_t status = 0;
    if (!accepts(frame, status)) return;
    // runts only with RNT
    if (frame.size() < kMinimumFrame && !(regs_[kRcr] & kRcrRnt)) return;
    const unsigned f = fieldBytes();
    // EOL stored: re-read the link, else stop
    if (receiveEol_) {
        const uint16_t link = readField(upper(kUrda) | regs_[kLlfa]);
        if (link & 1u) {
            if (regs_[kMpt]++ == 0xFFFFu) raise(kIsrMp);
            return;
        }
        receiveEol_ = false;
        writeField((upper(kUrda) | regs_[kLlfa]) + f, 0);
        regs_[kCrda] = link;
    }
    if (rbaExhausted_ && (uint32_t(regs_[kRbwc1]) << 16 | regs_[kRbwc0]) == 0) {
        if (regs_[kMpt]++ == 0xFFFFu) raise(kIsrMp);
        return;
    }
    const uint32_t start = (uint32_t(regs_[kCrba1]) << 16) | regs_[kCrba0];
    uint32_t words = (uint32_t(regs_[kRbwc1]) << 16) | regs_[kRbwc0];
    // words, rounded to the data width
    const uint32_t step = wide() ? 4u : 2u;
    const uint32_t padded = uint32_t((frame.size() + step - 1) / step * step);
    if (padded / 2u > words) {
        // RBAE: truncated, no rda
        raise(kIsrRbae);
        if (!rbaExhausted_) readResource();
        return;
    }
    for (size_t k = 0; k < frame.size() && writeMemory_; ++k)
        writeMemory_(start + uint32_t(k), 1, frame[k]);
    words -= padded / 2u;
    const uint32_t next = start + padded;
    regs_[kCrba0] = uint16_t(next);
    regs_[kCrba1] = uint16_t(next >> 16);
    regs_[kRbwc0] = uint16_t(words);
    regs_[kRbwc1] = uint16_t(words >> 16);
    status |= kRcrPrx;
    if (loopback) status |= kRcrLbk;
    // LPKT: rbwc below eobc
    const bool last = words < (wide() ? (regs_[kEobc] & 0xFFFEu) : regs_[kEobc]);
    if (last) status |= kRcrLpkt;
    regs_[kRcr] = uint16_t((regs_[kRcr] & 0xFE00u) | (status & 0x01FFu));
    // descriptor fields, then the link (3.4.6.1)
    const uint32_t rd = upper(kUrda) | (regs_[kCrda] & 0xFFFEu);
    writeField(rd, regs_[kRcr]);
    writeField(rd + f, uint16_t(frame.size()));
    writeField(rd + 2 * f, uint16_t(start));
    writeField(rd + 3 * f, uint16_t(start >> 16));
    writeField(rd + 4 * f, regs_[kRsc]);
    ++framesReceived_;
    // PKTRX after seq_no is written
    raise(kIsrPktRx);
    regs_[kRsc] = uint16_t((regs_[kRsc] & 0xFF00u) | ((regs_[kRsc] + 1u) & 0x00FFu));
    const uint16_t link = readField(rd + 5 * f);
    if (link & 1u) {
        // EOL: descriptors exhausted
        receiveEol_ = true;
        regs_[kLlfa] = uint16_t((rd + 5 * f) & 0xFFFFu);
        raise(kIsrRde);
    } else {
        writeField(rd + 6 * f, 0);   // RXpkt.in_use
        regs_[kCrda] = link;
    }
    // fetch the next resource below eobc
    if (last && !rbaExhausted_) {
        readResource();
        regs_[kRsc] = uint16_t(((regs_[kRsc] + 0x100u) & 0xFF00u));
    }
}

// --- cable ---

std::string Sonic::summary() const {
    char line[160];
    std::snprintf(line, sizeof line,
                  "SONIC: %llu frame(s) sent, %llu received; CR $%04X RCR $%04X ISR $%04X IMR $%04X DCR $%04X",
                  framesSent_, framesReceived_, regs_[kCr], regs_[kRcr], regs_[kIsr], regs_[kImr],
                  regs_[kDcr]);
    return line;
}

void Sonic::attachCable(EthernetCable* cable) {
    cable_ = cable;
    ++listenGeneration_;
    if (cable_) scheduleListen(kCablePollSeconds);
}

void Sonic::scheduleListen(double seconds) {
    if (!scheduler_ || !clock_) return;
    const uint64_t g = listenGeneration_;
    scheduler_->scheduleHostPollAfter(Tick(std::llround(seconds * double(clock_->masterRate()))),
                                      [this, g] { listen(g); }, "SONIC cable");
}

// cable frames need a transceiver, not in mac loopback
void Sonic::listen(uint64_t generation) {
    if (generation != listenGeneration_ || !cable_) return;
    if (!cable_->receive(arriving_)) {
        scheduleListen(kCablePollSeconds);
        return;
    }
    scheduler_->noteHostInput();
    const unsigned lb = (regs_[kRcr] >> kRcrLbShift) & 3u;
    if (transceiver_ && (lb == 0u || lb == 3u)) receive(arriving_, false);
    scheduleListen(double((kPreambleBytes + arriving_.size()) * 8u + kInterframeBits) * kBitSeconds);
}

// --- timer ---

uint32_t Sonic::timerValue() const {
    const uint32_t loaded = (uint32_t(regs_[kWt1]) << 16) | regs_[kWt0];
    if (!timerRunning_ || !scheduler_ || !clock_) return loaded;
    const double elapsed = double(scheduler_->now() - timerStart_) / double(clock_->masterRate());
    const uint64_t counts = uint64_t(elapsed * kTimerHz);
    return uint32_t(uint64_t(timerAtStart_) - counts);
}

void Sonic::freezeTimer() {
    if (timerRunning_) {
        const uint32_t v = timerValue();
        regs_[kWt0] = uint16_t(v);
        regs_[kWt1] = uint16_t(v >> 16);
    }
    timerRunning_ = false;
    ++timerGeneration_;
}

void Sonic::runTimer() {
    if (!scheduler_ || !clock_ || inReset()) return;
    freezeTimer();
    timerRunning_ = true;
    timerAtStart_ = (uint32_t(regs_[kWt1]) << 16) | regs_[kWt0];
    timerStart_ = scheduler_->now();
    // interrupt at the rollover
    const double seconds = (double(timerAtStart_) + 1.0) / kTimerHz;
    const uint64_t g = timerGeneration_;
    scheduler_->scheduleAfter(Tick(std::llround(seconds * double(clock_->masterRate()))),
                              [this, g] { timerRolledOver(g); }, "SONIC timer");
}

void Sonic::timerRolledOver(uint64_t generation) {
    if (generation != timerGeneration_ || !timerRunning_) return;
    raise(kIsrTc);
    // it keeps counting after the rollover
    timerRunning_ = false;
    regs_[kWt0] = 0xFFFF;
    regs_[kWt1] = 0xFFFF;
    runTimer();
}

// --- interrupt ---

void Sonic::raise(uint16_t bits) {
    regs_[kIsr] |= bits;
    updateInterrupt();
}

void Sonic::updateInterrupt() {
    if (!interrupt_) return;
    // INT, active low, for unmasked ISR bits
    const bool asserted = (regs_[kIsr] & regs_[kImr] & 0x7FFFu) != 0;
    interrupt_->drive(interruptDriver_, !asserted);
}

}  // namespace happymac
