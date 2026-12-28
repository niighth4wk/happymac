// dec21041.cpp - the decchip 21041's lists, filter, serial interface and serial rom
// references: Digital Semiconductor 21041 PCI Ethernet LAN Controller Hardware Reference Manual
//             EC-QAWXB-TE ("HRM"); IEEE 802.3 clauses 14 and 28; National NM93C46 instruction set

#include "happymac/devices/network/dec21041.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace happymac {

namespace {

// what the registers' unused bits read (HRM 3.3, "value after reset")
constexpr uint32_t kCsr0Ones = 0xFFE00000, kCsr5Ones = 0xFC000000, kCsr6Ones = 0x7FFC0000, kCsr7Ones = 0xFFFE0000,
                   kCsr8Ones = 0xFFFE0000, kCsr9Ones = 0xFFFF0300, kHighOnes = 0xFFFF0000;
constexpr uint32_t kCsr6Reset = 0x80000040, kCsr12Reset = 0x000000C4;
constexpr uint32_t kCsr0Writable = 0x001FFFFF, kCsr6Writable = 0x8003FFFF & ~0x15u, kCsr7Writable = 0x0001FBFF;
constexpr uint32_t kFilterBits = Dec21041::kHashFilter | Dec21041::kHashOnly | Dec21041::kInverseFilter;

// --- CSR9 (HRM 3.3.1.9) ---
constexpr uint32_t kRead = 1u << 14, kWrite = 1u << 13, kSerialRom = 1u << 11,
                   kExternalRegister = 1u << 10, kCsr9Writable = 0x7CFF;
constexpr uint32_t kChipSelect = 1u << 0, kClock = 1u << 1, kDataIn = 1u << 2, kDataOut = 1u << 3;

// automatic transmit polling, by CSR0's bits 19-17 (HRM table 3-24)
constexpr double kPollSeconds[8] = {0, 200e-6, 800e-6, 1.6e-3, 12.8e-6, 25.6e-6, 51.2e-6, 102.4e-6};
constexpr double kTimerSeconds = 204.8e-6;
// transmission starts at this many bytes, by CSR6's bits 15-14 (HRM table 3-41)
constexpr unsigned kThreshold[4] = {72, 96, 128, 160};

// address and turnaround clocks of a burst; the manual leaves the target's latency open
constexpr unsigned kBurstOverhead = 6;

// --- the serial interface's times ---
// link pulses every 16 ms, and how many pass the test (802.3 14.2.1.7 allows 2 to 10)
constexpr double kLinkPulseSeconds = 16e-3;
constexpr unsigned kLinkPulses = 5;
constexpr double kNoLinkSeconds = 2.4;            // CSR12's connection error
constexpr double kTransmitDisableSeconds = 1.2;   // HRM 7.1.9
constexpr double kLinkCheckSeconds = 0.75;        // HRM 7.1.9

// --- frame lengths, with the fcs ---
constexpr size_t kLongestFrame = 1518, kPaddedBytes = 60, kFcsBytes = 4;
constexpr unsigned kLargestLength = 1500;
constexpr size_t kWatchdogBytes = 2560;
// the jabber timer, 2 ms or 26 ms of bytes (HRM table 3-62)
constexpr size_t kShortJabberBytes = 2560, kJabberBytes = 32500;

uint32_t crcRegister(const uint8_t* p, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}
constexpr uint32_t kGoodCrc = 0xDEBB20E3;  // the register after a whole good frame

// the serial rom's crc over its first nine words (21X4 Serial ROM Format 4.09 app. B)
bool idBlockGood(const MicrowireRom& rom) {
    uint8_t crc = 0xFF;
    for (unsigned w = 0; w < 9; ++w)
        for (int bit = 15; bit >= 0; --bit) {
            const bool one = ((rom.word(w) >> bit) ^ (crc >> 7)) & 1;
            crc = uint8_t(crc << 1);
            if (one) crc ^= 0x07;
        }
    return crc == 0;
}

uint32_t swapped(uint32_t v) { return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24; }

}  // namespace

// --- serial rom ---

void MicrowireRom::drive(bool select, bool clock, bool dataIn) {
    if (select != selected_) {
        selected_ = select;
        phase_ = Phase::Start;
        shift_ = bits_ = 0;
        dataOut_ = true;
    }
    if (select && clock && !clock_) clocked(dataIn);
    clock_ = clock;
}

void MicrowireRom::clocked(bool dataIn) {
    switch (phase_) {
        case Phase::Start:
            if (dataIn) phase_ = Phase::Command;
            return;
        case Phase::Command:
            shift_ = shift_ << 1 | unsigned(dataIn);
            if (++bits_ == 2 + kAddressBits) commanded();
            return;
        case Phase::Read:
            dataOut_ = words_[command_ % kWords] >> (kDataBits - ++bits_) & 1;
            if (bits_ == kDataBits) phase_ = Phase::Done;
            return;
        case Phase::Write:
            shift_ = shift_ << 1 | unsigned(dataIn);
            if (++bits_ < kDataBits) return;
            // the opcode's top bits: 01 one word, 00 all of them
            if (writable_) {
                if (command_ >> kAddressBits) words_[command_ % kWords] = uint16_t(shift_);
                else words_.fill(uint16_t(shift_));
            }
            phase_ = Phase::Done;
            return;
        case Phase::Done: return;
    }
}

// two bits of opcode and six of address
void MicrowireRom::commanded() {
    command_ = uint8_t(shift_);
    shift_ = bits_ = 0;
    phase_ = Phase::Done;
    switch (command_ >> kAddressBits) {
        case 0b10:
            phase_ = Phase::Read;
            dataOut_ = false;  // a 0 leads the data
            return;
        case 0b01: phase_ = Phase::Write; return;
        case 0b11:
            if (writable_) words_[command_ % kWords] = 0xFFFF;
            return;
        default:
            switch (command_ >> (kAddressBits - 2) & 3) {
                case 0b11: writable_ = true; return;
                case 0b00: writable_ = false; return;
                case 0b01: phase_ = Phase::Write; return;
                case 0b10:
                    if (writable_) words_.fill(0xFFFF);
                    return;
            }
    }
}

// --- reset ---

void Dec21041::reset() {
    configuration_ = {};
    configuration_.set(0x00, kIdentity);
    configuration_.set(kCommandStatus, 0x02800000, 0x00000147, 0xF1000000);
    configuration_.set(0x08, kClassRevision);
    configuration_.set(kLatency, 0, 0x0000FF00);
    configuration_.set(kIoBase, 1, ~(kRegisterBytes - 1));
    configuration_.set(kMemoryBase, 0, ~(kRegisterBytes - 1));
    // loaded from the serial rom, 0 if its check fails (HRM 3.2.7)
    configuration_.set(kSubsystem, idBlockGood(rom_) ? uint32_t(rom_.word(1)) << 16 | rom_.word(0) : 0);
    configuration_.set(kRomBase, 0, ~(kRomBytes - 1) | 1u);
    configuration_.set(kInterruptPin, 0x00000100, 0x000000FF);
    configuration_.set(kDriverArea, 0, 0xC000FF00);
    softwareReset();
}

// all but the configuration registers, where only sleep ends (HRM 3.2.10)
void Dec21041::softwareReset() {
    const uint32_t area = configuration_.get(kDriverArea);
    configuration_.set(kDriverArea, area & ~kSleep, 0xC000FF00);
    csr0_ = csr5_ = csr7_ = csr9_ = csr10_ = csr11_ = csr13_ = csr15_ = 0;
    csr9_ = 0xFF;
    csr6_ = kCsr6Reset;
    csr12_ = kCsr12Reset;
    csr14_ = 0xFFFF;
    missed_ = busError_ = 0;
    for (List* l : {&tx_, &rx_}) {
        ++l->generation;
        l->moved = true;
    }
    txState_ = kTxStopped;
    rxState_ = kRxStopped;
    sending_.clear();
    sendingDescriptors_.clear();
    receiving_ = rxHadOne_ = false;
    ++arrivalGeneration_;
    ++linkGeneration_;
    ++noLinkGeneration_;
    ++timerGeneration_;
    link_ = false;
    mediumFree_ = 0;
    updateInterrupt();
}

template <class F>
void Dec21041::after(double seconds, uint64_t& generation, F action, const char* what) {
    const uint64_t g = ++generation;
    if (!scheduler_) return;
    scheduler_->scheduleAfter(Tick(std::llround(seconds * rate_)), [this, g, &generation, action] {
        if (g == generation) (this->*action)();
    }, what);
}

double Dec21041::burstSeconds(unsigned longs) const {
    return rate_ > 0 ? (kBurstOverhead + longs) * pciClock_ / rate_ : 0;
}

// --- pci ---

bool Dec21041::pciAccess(PciCycle& c) {
    if (c.space == PciCycle::Space::Configuration) {
        const bool wasAsleep = asleep(), wasMaster = configuration_.get(kCommandStatus) & kMasterEnable;
        configuration_.access(c);
        if (c.write && wasAsleep != asleep()) startLink();
        // a bus master at last: what waited for the bus goes on
        if (c.write && !wasMaster && (configuration_.get(kCommandStatus) & kMasterEnable)) {
            if (txState_ == kTxFetching) after(burstSeconds(4), tx_.generation, &Dec21041::nextTransmit, "21041 descriptor");
            if (rxState_ == kRxFetching) after(burstSeconds(4), rx_.generation, &Dec21041::pollReceive, "21041 descriptor");
        }
        return true;
    }
    const uint32_t command = configuration_.get(kCommandStatus);
    const bool io = c.space == PciCycle::Space::Io;
    if (!(command & (io ? kIoEnable : kMemoryEnable))) return false;
    const uint32_t base = configuration_.get(io ? kIoBase : kMemoryBase) & ~(kRegisterBytes - 1);
    if (!((c.address ^ base) & ~(kRegisterBytes - 1))) {
        // longs only; the second half of each register's eight bytes is not one (HRM 3.3)
        const unsigned offset = c.address & (kRegisterBytes - 1), n = offset / kCsrStride;
        const bool whole = c.size == 4 && !(offset & 4);
        if (c.write) {
            if (whole) writeRegister(n, c.data);
            return true;
        }
        const uint32_t v = offset & 4 ? ~0u : readRegister(n);
        c.data = c.size == 4 ? v : v >> (8 * (offset & 3)) & ((1u << (8 * c.size)) - 1);
        c.steady = n != 8 && n != 9 && n != 11 && n != 12;
        return true;
    }
    // no boot rom is fitted: its bus floats high
    const uint32_t rom = configuration_.get(kRomBase);
    if (!io && (rom & 1) && !((c.address ^ rom) & ~(kRomBytes - 1))) {
        if (!c.write) c.data = c.size == 4 ? ~0u : (1u << (8 * c.size)) - 1;
        return true;
    }
    return false;
}

uint32_t Dec21041::readRegister(unsigned n) {
    if (asleep()) return ~0u;
    switch (n) {
        case 0: return kCsr0Ones | csr0_;
        case 3: return rx_.base;
        case 4: return tx_.base;
        case 5: {
            uint32_t v = kCsr5Ones | csr5_ | busError_ << 23 | uint32_t(txState_) << 20 | uint32_t(rxState_) << 17;
            if (csr5_ & csr7_ & kNormalBits) v |= kNormal;
            if (csr5_ & csr7_ & kAbnormalBits) v |= kAbnormal;
            return v;
        }
        case 6: return kCsr6Ones | csr6_;
        case 7: return kCsr7Ones | csr7_;
        case 8: {
            const uint32_t v = kCsr8Ones | missed_;
            missed_ = 0;
            return v;
        }
        case 9: {
            // the byte the board drives onto the rom's data pins (HRM 8.5)
            if ((csr9_ & kExternalRegister) && (csr9_ & kRead))
                return kCsr9Ones | (csr9_ & kCsr9Writable & ~0xFFu) | externalRegister_;
            uint32_t v = kCsr9Ones | (csr9_ & kCsr9Writable) | 0xF8;
            if ((csr9_ & kSerialRom) && !rom_.dataOut()) v &= ~kDataOut;
            return v;
        }
        case 10: return csr10_;
        case 11: {
            if (!(csr11_ & 0xFFFF) || !scheduler_) return csr11_;
            const double gone = double(scheduler_->now() - timerStart_) / rate_ / kTimerSeconds;
            const uint32_t count = csr11_ & 0xFFFF;
            return (csr11_ & ~0xFFFFu) | (gone >= count ? 0 : count - uint32_t(gone));
        }
        case 12: return csr12_;
        case 13: return kHighOnes | csr13_;
        case 14: return kHighOnes | csr14_;
        case 15: return kHighOnes | csr15_;
        default: return ~0u;  // the poll demands
    }
}

void Dec21041::writeRegister(unsigned n, uint32_t v) {
    // a software reset still arrives, and ends sleep (HRM table 3-21)
    if (asleep() && !(n == 0 && (v & kSoftwareReset))) return;
    if ((csr0_ & kSoftwareReset) && n != 0) return;
    switch (n) {
        case 0:
            if (v & kSoftwareReset) softwareReset();
            csr0_ = v & kCsr0Writable;
            break;
        case 1: pollTransmit(); break;
        case 2:
            if (rxState_ == kRxSuspended) {
                rxState_ = kRxFetching;
                after(burstSeconds(4), rx_.generation, &Dec21041::pollReceive, "21041 descriptor");
            }
            break;
        // a list's base is taken while its process is stopped (HRM 3.3.1.4)
        case 3:
            if (rxState_ == kRxStopped) rx_.base = v & ~3u, rx_.moved = true;
            break;
        case 4:
            if (txState_ == kTxStopped) tx_.base = v & ~3u, tx_.moved = true;
            break;
        case 5:
            csr5_ &= ~v;
            updateInterrupt();
            break;
        case 6: {
            const uint32_t old = csr6_;
            csr6_ = (csr6_ & kFilterBits) | (v & kCsr6Writable);
            modeWritten(old);
            break;
        }
        case 7:
            csr7_ = v & kCsr7Writable;
            updateInterrupt();
            break;
        case 9:
            csr9_ = v & kCsr9Writable;
            if ((v & kSerialRom) && (v & (kRead | kWrite))) rom_.drive(v & kChipSelect, v & kClock, v & kDataIn);
            break;
        case 10: csr10_ = v & 0x3FFFF; break;
        case 11: startTimer(v & 0x1FFFF); break;
        case 12:
            csr12_ &= ~(v & (kActivity | kOtherActivity));
            csr12_ = (csr12_ & ~uint32_t(kRemoteFault)) | (v & kRemoteFault);
            if ((csr14_ & kNegotiate) && (v >> kArbitrationShift & 7) == kTransmitDisable) startLink();
            break;
        case 13: {
            const uint32_t old = csr13_;
            csr13_ = v & 0xFFFF;
            if ((csr13_ & kSiaRun) && (csr13_ & kSiaAutomatic) && notBuilt_)
                notBuilt_("the 21041's SIA autoconfiguration");
            if ((old ^ csr13_) & (kSiaRun | kSiaAui)) startLink();
            break;
        }
        case 14: {
            const uint32_t old = csr14_;
            csr14_ = v & 0xFFFF;
            if ((old ^ csr14_) & (kLinkTest | kNegotiate | kReceivers | kAutosense)) startLink();
            break;
        }
        case 15: {
            const uint32_t old = csr15_;
            csr15_ = v & 0xFFFF;
            if (csr15_ & ~old & kSelfTest) csr12_ |= kSelfTestDone | kSelfTestPass;
            if ((old ^ csr15_) & kForceLinkFail) startLink();
            break;
        }
        default: break;
    }
}

void Dec21041::modeWritten(uint32_t old) {
    if (csr6_ & ~old & kStartTransmit) {
        if (tx_.moved) tx_.current = tx_.base;
        tx_.moved = false;
        if (txState_ == kTxStopped) {
            txState_ = kTxFetching;
            after(burstSeconds(4), tx_.generation, &Dec21041::nextTransmit, "21041 descriptor");
        }
    } else if ((old & ~csr6_ & kStartTransmit) && txState_ != kTxSending && txState_ != kTxStopped) {
        stopTransmit();
    }
    if (csr6_ & ~old & kStartReceive) {
        if (rx_.moved) rx_.current = rx_.base;
        rx_.moved = false;
        if (rxState_ == kRxStopped) {
            rxState_ = kRxFetching;
            rxHadOne_ = false;
            after(burstSeconds(4), rx_.generation, &Dec21041::pollReceive, "21041 descriptor");
        }
    } else if ((old & ~csr6_ & kStartReceive) && !receiving_ && rxState_ != kRxStopped) {
        stopReceive();
    }
}

// --- memory ---

bool Dec21041::transfer(uint32_t a, unsigned n, uint8_t* p, bool write) {
    if (csr5_ & kSystemError) return false;
    if (dma_ && dma_(a, n, p, write)) return true;
    // nothing answered: a master abort holds the chip until a reset (HRM table 5-2)
    busError_ = 1;
    configuration_.raise(kCommandStatus, 1u << 29);
    raise(kSystemError);
    return false;
}

bool Dec21041::transferLong(uint32_t a, uint32_t& v, bool write) {
    uint8_t b[4];
    const bool big = csr0_ & kBigEndianDescriptors;
    if (write) {
        const uint32_t out = big ? swapped(v) : v;
        for (unsigned i = 0; i < 4; ++i) b[i] = uint8_t(out >> (8 * i));
    }
    if (!transfer(a, 4, b, write)) return false;
    if (!write) {
        v = uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
        if (big) v = swapped(v);
    }
    return true;
}

// a buffer; big endian, each long's bytes are the other way round (HRM table 3-23)
bool Dec21041::transferData(uint32_t a, unsigned n, uint8_t* p, bool write) {
    if (!n) return true;
    if (!(csr0_ & kBigEndianData)) return transfer(a, n, p, write);
    for (unsigned i = 0; i < n; ++i)
        if (!transfer((a + i) ^ 3u, 1, p + i, write)) return false;
    return true;
}

bool Dec21041::fetch(const List& list, Descriptor& d) {
    for (unsigned i = 0; i < d.size(); ++i)
        if (!transferLong(list.current + 4 * i, d[i], false)) return false;
    return true;
}

void Dec21041::advance(List& list, const Descriptor& d) const {
    if (d[1] & kRingEnd) list.current = list.base;
    else if (d[1] & kChained) list.current = d[3] & ~3u;
    else list.current += 16 + 4 * (csr0_ >> 2 & 0x1F);
}

// --- transmitter ---

void Dec21041::pollTransmit() {
    if (txState_ != kTxSuspended) return;
    txState_ = kTxFetching;
    after(burstSeconds(4), tx_.generation, &Dec21041::nextTransmit, "21041 descriptor");
}

void Dec21041::nextTransmit() {
    if (!(configuration_.get(kCommandStatus) & kMasterEnable) || asleep()) return;
    Descriptor d;
    if (!fetch(tx_, d)) return;
    if (!(d[0] & kOwned)) {
        txState_ = kTxSuspended;
        if (!sendingDescriptors_.empty()) {
            // the frame's next part is not there: an underflow
            close(sendingDescriptors_.back(), kTxUnderflow | kTxError);
            sendingDescriptors_.clear();
            raise(kUnderflow | kNoTransmitBuffer);
        } else {
            raise(kNoTransmitBuffer);
        }
        const double poll = kPollSeconds[csr0_ >> 17 & 7];
        if (poll > 0) after(poll, tx_.generation, &Dec21041::pollTransmit, "21041 transmit poll");
        return;
    }
    if (d[1] & kSetup) {
        setupFrame(d);
        return;
    }
    if (d[1] & kFirst) {
        sending_.clear();
        sendingDescriptors_.clear();
    }
    const unsigned first = d[1] & 0x7FF, second = d[1] & kChained && !(d[1] & kRingEnd) ? 0 : d[1] >> 11 & 0x7FF;
    const size_t had = sending_.size();
    sending_.resize(had + first + second);
    if (!transferData(d[2], first, sending_.data() + had, false) ||
        !transferData(d[3], second, sending_.data() + had + first, false))
        return;
    sendingDescriptors_.push_back(tx_.current);
    advance(tx_, d);
    if (d[1] & kLast) sendFrame(d[1]);
    else after(burstSeconds(4 + (first + second + 3) / 4), tx_.generation, &Dec21041::nextTransmit, "21041 descriptor");
}

// 192 bytes that set the filter; no wire (HRM 4.2.3)
void Dec21041::setupFrame(const Descriptor& d) {
    std::array<uint8_t, kSetupBytes> b{};
    if ((d[1] & 0x7FF) != kSetupBytes) {
        if (notBuilt_) notBuilt_("a 21041 setup frame that is not 192 bytes in one buffer");
        return;
    }
    if (!transferData(d[2], kSetupBytes, b.data(), false)) return;
    csr6_ &= ~kFilterBits;
    const bool low = d[1] & kFilterLow, high = d[1] & kFilterHigh;
    // two bytes in the low half of each long
    if (low) {
        csr6_ |= kHashFilter | (high ? uint32_t(kHashOnly) : 0u);
        for (unsigned i = 0; i < hash_.size(); ++i) hash_[i] = uint16_t(b[4 * i] | b[4 * i + 1] << 8);
        for (unsigned i = 0; i < 6; ++i) physical_[i] = b[4 * (39 + i / 2) + i % 2];
    } else {
        if (high) csr6_ |= kInverseFilter;
        for (unsigned a = 0; a < perfect_.size(); ++a)
            for (unsigned i = 0; i < 6; ++i) perfect_[a][i] = b[12 * a + 4 * (i / 2) + i % 2];
    }
    close(tx_.current, ~kOwned);
    advance(tx_, d);
    if (d[1] & kInterruptOnCompletion) raise(kTransmitted);
    if (!(csr6_ & kStartTransmit)) stopTransmit();
    else after(burstSeconds(4 + kSetupBytes / 4), tx_.generation, &Dec21041::nextTransmit, "21041 descriptor");
}

void Dec21041::sendFrame(uint32_t control) {
    sendingControl_ = control;
    // a padded frame always has its fcs (HRM 7.3.2)
    const bool pad = !(control & kNoPadding) && sending_.size() < kPaddedBytes;
    if (pad) sending_.resize(kPaddedBytes);
    if (pad || !(control & kNoCrc)) {
        const uint32_t fcs = ~crcRegister(sending_.data(), sending_.size());
        for (unsigned k = 0; k < kFcsBytes; ++k) sending_.push_back(uint8_t(fcs >> (8 * k)));
    }
    txState_ = kTxSending;
    const unsigned fill = std::min<unsigned>(kThreshold[csr6_ >> 14 & 3], unsigned(sending_.size()));
    double wait = burstSeconds(4 + fill / 4);
    // half duplex: after what is on the wire
    if (scheduler_ && !fullDuplex() && !internalLoop() && mediumFree_ > scheduler_->now())
        wait = std::max(wait, double(mediumFree_ - scheduler_->now()) / rate_);
    const double wire = wait + ethernet::wireSeconds(sending_.size());
    if (scheduler_) mediumFree_ = std::max(mediumFree_, scheduler_->now() + Tick(std::llround(wire * rate_)));
    after(wire, tx_.generation, &Dec21041::sendingEnded, "21041 frame");
}

void Dec21041::sendingEnded() {
    const bool loop = internalLoop(), pair = twistedPair();
    uint32_t status = 0;
    const size_t jabber = csr15_ & kJabberShort ? kShortJabberBytes : kJabberBytes;
    if ((csr6_ & kInternalLoopback) && (csr6_ & kForceCollision)) {
        status = kTxCollisions;
    } else if (!(csr15_ & kJabberOff) && sending_.size() > jabber) {
        status = kTxJabber | kTxLate;
    } else if (!loop) {
        if (!pair) status = kTxNoCarrier | kTxLostCarrier;  // the card has no transceiver on the aui
        else if (!link_) status = kTxLinkFail | kTxNoCarrier | kTxLostCarrier;
        else if (!(csr14_ & kDriver) || !(csr14_ & kEncoder)) status = kTxNoCarrier | kTxLostCarrier;
        if (!pair) csr12_ |= kConnectionError;
    }
    const bool good = !status;
    if (status & kTxErrors) status |= kTxError;
    // no transceiver answers with a heartbeat either
    if (!pair || !(csr14_ & kHeartbeat)) status |= kTxHeartbeat;
    for (size_t i = 0; i + 1 < sendingDescriptors_.size(); ++i) close(sendingDescriptors_[i], 0);
    close(sendingDescriptors_.back(), status);
    sendingDescriptors_.clear();
    if (good) {
        ++framesSent_;
        if (loop) store(sending_, csr6_ & kInternalLoopback ? kRxInternal : kRxExternal);
        else if (cable_) cable_->send(sending_);
    }
    if (sendingControl_ & kInterruptOnCompletion) raise(kTransmitted);
    if (status & kTxJabber) {
        raise(kJabber);
        csr6_ &= ~uint32_t(kStartTransmit);
    }
    if (!(csr6_ & kStartTransmit)) {
        stopTransmit();
        return;
    }
    // the second frame's descriptor was fetched while the first went out (HRM 5.6)
    txState_ = kTxFetching;
    nextTransmit();
}

void Dec21041::stopTransmit() {
    ++tx_.generation;
    txState_ = kTxStopped;
    sendingDescriptors_.clear();
    raise(kTransmitStopped);
}

// --- receiver ---

void Dec21041::pollReceive() {
    if (!(configuration_.get(kCommandStatus) & kMasterEnable) || asleep()) return;
    acquireReceive();
}

// look at the current descriptor; false leaves the process suspended
bool Dec21041::acquireReceive() {
    if (!fetch(rx_, rxDescriptor_)) return false;
    const bool owned = rxDescriptor_[0] & kOwned;
    rxState_ = owned ? kRxWaiting : kRxSuspended;
    if (!owned && rxHadOne_) raise(kNoReceiveBuffer);
    rxHadOne_ = owned;
    return owned;
}

void Dec21041::stopReceive() {
    ++rx_.generation;
    rxState_ = kRxStopped;
    raise(kReceiveStopped);
}

bool Dec21041::accepts(const std::vector<uint8_t>& frame) const {
    if (frame.size() < 6) return false;
    if (csr6_ & kPromiscuous) return true;
    const bool multicast = frame[0] & 1;
    if (multicast && (csr6_ & kAllMulticast)) return true;
    if (csr6_ & kHashFilter) {
        if (!multicast && !(csr6_ & kHashOnly)) return std::equal(physical_.begin(), physical_.end(), frame.begin());
        // 16 bits to a long, as the manual's worked table has them (HRM example 4-2)
        const unsigned index = crcRegister(frame.data(), 6) & 0x1FF;
        return hash_[index / 16] >> (index % 16) & 1;
    }
    const bool match = std::any_of(perfect_.begin(), perfect_.end(), [&](const std::array<uint8_t, 6>& a) {
        return std::equal(a.begin(), a.end(), frame.begin());
    });
    return match != bool(csr6_ & kInverseFilter);
}

void Dec21041::hear(const std::vector<uint8_t>& frame) {
    if (receiving_ || !pairListening() || !link_) return;
    csr12_ |= twistedPair() ? kActivity : kOtherActivity;
    if (scheduler_)
        mediumFree_ = std::max(mediumFree_, scheduler_->now() + Tick(std::llround(ethernet::wireSeconds(frame.size()) * rate_)));
    if (!twistedPair() || internalLoop() || rxState_ == kRxStopped || rxState_ == kRxFetching) return;
    arriving_ = frame;
    receiving_ = true;
    if (!scheduler_) {
        receptionEnded();
        return;
    }
    const uint64_t g = ++arrivalGeneration_;
    const auto at = [this](double seconds) { return Tick(std::llround(seconds * rate_)); };
    // the first buffer full before the frame ends is an interrupt of its own
    const unsigned first = rxDescriptor_[1] & 0x7FF;
    if (rxState_ == kRxWaiting && first && first < frame.size() && accepts(frame))
        scheduler_->scheduleAfter(at((ethernet::kPreambleBytes + first) * 8 * ethernet::kBitSeconds), [this, g] {
            if (g == arrivalGeneration_) raise(kEarlyReceive);
        }, "21041 early receive");
    scheduler_->scheduleAfter(at(ethernet::wireSeconds(frame.size())), [this, g] {
        if (g == arrivalGeneration_) receptionEnded();
    }, "21041 reception");
}

void Dec21041::receptionEnded() {
    receiving_ = false;
    store(arriving_, 0);
    if (!(csr6_ & kStartReceive) && rxState_ != kRxStopped) stopReceive();
}

// a frame into the receive list's buffers
void Dec21041::store(const std::vector<uint8_t>& frame, uint32_t type) {
    if (rxState_ == kRxStopped || rxState_ == kRxFetching || !accepts(frame)) return;
    if (frame.size() < ethernet::kMinimumFrame && !(csr6_ & kPassBad)) return;
    if (rxState_ == kRxSuspended && !acquireReceive()) {
        missed_ = (missed_ & 0x10000) | ((missed_ & 0xFFFF) == 0xFFFF ? 0x10000 : (missed_ & 0xFFFF) + 1);
        return;
    }
    size_t length = frame.size();
    uint32_t status = type;
    if (length > kWatchdogBytes && !(csr15_ & kWatchdogOff)) {
        length = kWatchdogBytes;
        status |= kRxWatchdog;
        raise(kReceiveWatchdog);
    }
    if (frame[0] & 1) status |= kRxMulticast;
    if (length < ethernet::kMinimumFrame) status |= kRxRunt;
    if (length > kLongestFrame) status |= kRxTooLong;
    if (length > 13 && unsigned(frame[12] << 8 | frame[13]) > kLargestLength) status |= kRxType;
    if (crcRegister(frame.data(), length) != kGoodCrc) status |= kRxCrc;

    size_t at = 0;
    uint32_t first = kRxFirst;
    for (;;) {
        const Descriptor d = rxDescriptor_;
        const uint32_t closing = rx_.current;
        const bool chained = (d[1] & kChained) && !(d[1] & kRingEnd);
        const unsigned sizes[2] = {d[1] & 0x7FF, chained ? 0 : d[1] >> 11 & 0x7FF};
        for (unsigned b = 0; b < 2; ++b) {
            const unsigned n = unsigned(std::min<size_t>(sizes[b], length - at));
            std::vector<uint8_t> piece(frame.begin() + long(at), frame.begin() + long(at + n));
            if (!transferData(d[2 + b], n, piece.data(), true)) return;
            at += n;
        }
        // the next descriptor is looked at before this one is released (HRM 5.5.2)
        advance(rx_, d);
        const bool more = at < length;
        Descriptor next;
        if (!fetch(rx_, next)) return;
        rxDescriptor_ = next;
        const bool owned = next[0] & kOwned;
        if (more && owned) {
            close(closing, first);
            first = 0;
            continue;
        }
        if (more) status |= kRxTruncated;
        if (status & kRxErrors) status |= kRxError;
        close(closing, status | first | kRxLast | uint32_t(length) << 16);
        ++framesReceived_;
        csr5_ &= ~uint32_t(kEarlyReceive);
        raise(kReceived);
        rxState_ = owned ? kRxWaiting : kRxSuspended;
        rxHadOne_ = owned;
        if (!owned) raise(kNoReceiveBuffer);
        return;
    }
}

// --- the link ---

// from the link fail state, as after a reset of the serial interface
void Dec21041::startLink() {
    ++linkGeneration_;
    ++noLinkGeneration_;
    link_ = false;
    csr12_ = (csr12_ & (kRemoteFault | kActivity | kOtherActivity | kSelfTestDone | kSelfTestPass)) | kCsr12Reset;
    if (!pairListening()) return;
    csr12_ = (csr12_ & ~(kPllZero | kPllOne)) | kPositivePolarity;
    if (csr15_ & kForceLinkFail && csr14_ & kLinkTest) {
        csr12_ |= kConnectionError;
        return;
    }
    // no test, no failure (HRM table 3-59)
    if (!(csr14_ & kLinkTest)) {
        setLink(true);
        return;
    }
    const bool negotiate = (csr14_ & kNegotiate) && twistedPair();
    if (negotiate) csr12_ |= uint32_t(kTransmitDisable) << kArbitrationShift;
    after(kNoLinkSeconds, noLinkGeneration_, &Dec21041::linkTested, "21041 link timeout");
    after(negotiate ? kTransmitDisableSeconds : kLinkPulses * kLinkPulseSeconds, linkGeneration_, &Dec21041::linkTested,
          "21041 link test");
}

// a hub's link pulses, or none; a hub that does not negotiate is found by them
void Dec21041::linkTested() {
    const uint32_t state = csr12_ >> kArbitrationShift & 7;
    const auto enter = [this](Arbitration a) {
        csr12_ = (csr12_ & ~(7u << kArbitrationShift)) | uint32_t(a) << kArbitrationShift;
    };
    if (state == kTransmitDisable) {
        enter(kAbilityDetect);
        after(kLinkPulses * kLinkPulseSeconds, linkGeneration_, &Dec21041::linkTested, "21041 link test");
        return;
    }
    if (!cable_) {
        csr12_ |= kConnectionError;
        return;
    }
    if (state == kAbilityDetect) {
        enter(kLinkCheck);
        after(kLinkCheckSeconds, linkGeneration_, &Dec21041::linkTested, "21041 link check");
        return;
    }
    if (state == kLinkCheck) enter(kNegotiated);
    setLink(true);
}

void Dec21041::setLink(bool up) {
    if (up == link_) return;
    link_ = up;
    if (up) {
        ++noLinkGeneration_;
        csr12_ &= ~(kLinkFailed | kConnectionError);
        raise(kLinkPass);
    } else {
        csr12_ |= kLinkFailed | kConnectionError;
        if (twistedPair()) raise(kLinkFail);
    }
}

// --- cable ---

void Dec21041::attachCable(EthernetCable* cable) {
    cable_ = cable;
    ++listenGeneration_;
    if (pairListening()) {
        // unplugged: the link test fails; plugged: it starts again
        if (!cable && (csr14_ & kLinkTest)) setLink(false);
        else if (cable && !link_) startLink();
    }
    if (cable_) scheduleListen(ethernet::kCablePollSeconds);
}

void Dec21041::scheduleListen(double seconds) {
    if (!scheduler_) return;
    const uint64_t g = listenGeneration_;
    scheduler_->scheduleHostPollAfter(Tick(std::llround(seconds * rate_)), [this, g] { listen(g); }, "21041 cable");
}

void Dec21041::listen(uint64_t generation) {
    if (generation != listenGeneration_ || !cable_) return;
    // half duplex: nobody else sends during our frame
    const Tick now = scheduler_->now();
    if (receiving_ || (!fullDuplex() && mediumFree_ > now)) {
        scheduleListen(std::max(ethernet::kCablePollSeconds, double(mediumFree_ - std::min(mediumFree_, now)) / rate_));
        return;
    }
    if (!cable_->receive(heard_)) {
        scheduleListen(ethernet::kCablePollSeconds);
        return;
    }
    scheduler_->noteHostInput();
    hear(heard_);
    scheduleListen(ethernet::wireSeconds(heard_.size()));
}

// --- timer and interrupt ---

void Dec21041::startTimer(uint32_t value) {
    csr11_ = value;
    ++timerGeneration_;
    if (!(value & 0xFFFF) || !scheduler_) return;
    timerStart_ = scheduler_->now();
    const uint64_t g = timerGeneration_;
    scheduler_->scheduleAfter(Tick(std::llround((value & 0xFFFF) * kTimerSeconds * rate_)), [this, g] {
        if (g != timerGeneration_) return;
        raise(kTimerExpired);
        // bit 16 reloads it
        startTimer(csr11_ & 0x10000 ? csr11_ : 0);
    }, "21041 timer");
}

void Dec21041::raise(uint32_t bits) {
    csr5_ |= bits;
    updateInterrupt();
}

void Dec21041::updateInterrupt() {
    const uint32_t on = csr5_ & csr7_;
    if (interrupt_) interrupt_(((on & kNormalBits) && (csr7_ & kNormal)) || ((on & kAbnormalBits) && (csr7_ & kAbnormal)));
}

std::string Dec21041::summary() const {
    char line[480];
    std::snprintf(line, sizeof line,
                  "21041: %llu frame(s) sent, %llu received, link %s; command $%04X, i/o $%08X, memory $%08X; CSR5 $%08X CSR6 $%08X CSR7 $%08X CSR12 $%08X "
                  "CSR13 $%04X CSR14 $%04X CSR15 $%04X; transmit list $%08X at $%08X (%u), receive list $%08X at $%08X (%u); %llu on the cable, %llu off it",
                  framesSent_, framesReceived_, link_ ? "up" : "down",
                  unsigned(configuration_.get(kCommandStatus) & 0xFFFF), unsigned(configuration_.get(kIoBase)),
                  unsigned(configuration_.get(kMemoryBase)), unsigned(csr5_), unsigned(csr6_), unsigned(csr7_),
                  unsigned(csr12_), unsigned(csr13_), unsigned(csr14_), unsigned(csr15_),
                  unsigned(tx_.base), unsigned(tx_.current), unsigned(txState_), unsigned(rx_.base), unsigned(rx_.current),
                  unsigned(rxState_), cable_ ? cable_->sent() : 0ull, cable_ ? cable_->received() : 0ull);
    return line;
}

}  // namespace happymac
