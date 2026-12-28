// bmac.hpp - bigmac, the ethernet cell inside heathrow
// references: Heathrow ERS 0.3 table 7; Sun STP2002QFP User's Guide 1996 ch. 7 (the same core);
// Apple AppleBMacEthernet (BMacEnetRegisters.h, BMacEnetHW.cpp, BMacEnetPrivate.cpp)

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/network/ethernet_cable.hpp"

namespace happymac {

// 16-bit little-endian registers every 16 bytes. frames move whole; no collisions
class Bmac : public Device, public EthernetPort {
public:
    explicit Bmac(std::string name) : name_(std::move(name)) { resetCell(); }
    const std::string& name() const override { return name_; }
    bool isIo() const override { return true; }

    enum Register : unsigned {
        kXif = 0x000, kTxFifo = 0x100, kTxThreshold = 0x110, kRxFifo = 0x120, kSramAddress = 0x130,
        kSramHigh = 0x140, kSramLow = 0x150, kTransceiver = 0x160, kChipId = 0x170, kMif = 0x180,
        kSrom = 0x190, kTxPointer = 0x1A0, kRxPointer = 0x1B0, kStatus = 0x200, kIntDisable = 0x210,
        kTxReset = 0x420, kTxConfig = 0x430, kIpg1 = 0x440, kIpg2 = 0x450, kAttemptLimit = 0x460,
        kSlotTime = 0x470, kPreambleSize = 0x480, kPreamble = 0x490, kStartFrame = 0x4A0, kJamSize = 0x4B0,
        kTxMax = 0x4C0, kTxMin = 0x4D0, kPeakAttempts = 0x4E0, kDeferTimer = 0x4F0, kNormalCollisions = 0x500,
        kLateCollisions = 0x530, kRandomSeed = 0x540, kTxState = 0x550,
        kRxReset = 0x620, kRxConfig = 0x630, kRxMax = 0x640, kRxMin = 0x650, kAddress2 = 0x660,
        kAddress0 = 0x680, kFrameCount = 0x690, kLengthErrors = 0x6A0, kFcsErrors = 0x6C0, kRxState = 0x6D0,
        kHash3 = 0x700, kHash0 = 0x730, kFilter2 = 0x740, kFilter0 = 0x760, kFilterMask = 0x770,
    };
    enum StatusBit : uint16_t {
        kFrameReceived = 0x0001, kFrameCountExpired = 0x0002, kLengthCountExpired = 0x0010, kFrameSent = 0x0100,
        kTxTooLong = 0x0400,
    };
    static constexpr uint16_t kLoopback = 0x0006, kMacEnable = 0x0001, kFifoEnable = 0x0001;
    static constexpr uint16_t kNoFcs = 0x0080;
    enum RxConfigBit : uint16_t {
        kPromiscuous = 0x0040, kNoErrorCheck = 0x0080, kKeepFcs = 0x0100, kRejectOwn = 0x0200,
        kAllGroups = 0x0400, kHashFilter = 0x0800, kAddressFilter = 0x1000,
    };
    static constexpr uint16_t kNoLink = 0x0100, kMifDataIn = 0x0008;
    static constexpr uint16_t kIdentityHeathrow = 0x00B0;
    // the word behind a received frame: its bytes, and bit 15 for an aborted one
    static constexpr uint16_t kAborted = 0x8000, kLengthMask = 0x3FFF;

    void attachClock(Scheduler& scheduler, const MasterClock& clock) {
        scheduler_ = &scheduler;
        clock_ = &clock;
    }
    void onInterruptChange(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    // the transmit channel's s5: the frame has gone, until the status is read
    void onSent(std::function<void(bool)> f) { sent_ = std::move(f); }
    using TransmitSource = std::function<bool(uint8_t& value, bool& endOfFrame)>;
    void attachTransmit(TransmitSource source) { source_ = std::move(source); }
    // a frame with its status word; false when no buffer waits
    using ReceiveSink = std::function<bool(std::vector<uint8_t> frame)>;
    void attachReceive(ReceiveSink sink) { sink_ = std::move(sink); }

    // the serial rom: the address at word 10, each byte's bits reversed, the first in the low half
    void setStationAddress(const std::array<uint8_t, 6>& a) {
        for (unsigned i = 0; i < 3; ++i)
            srom_[kSromAddress + i] = uint16_t(reversed(a[2 * i]) | reversed(a[2 * i + 1]) << 8);
    }

    // feature control: the cell's clock and its reset
    void setLines(bool enabled, bool held) {
        enabled_ = enabled;
        if (held && !held_) resetCell();
        held_ = held;
        if (running()) pullTransmit();
    }
    void reset(bool asserted) override {
        if (asserted) resetCell();
    }

    void pullTransmit() {
        while (running() && (reg(kTxConfig) & kMacEnable) && (reg(kTxFifo) & kFifoEnable) && !transmitting_ && source_) {
            uint8_t v = 0;
            bool end = false;
            if (!source_(v, end)) return;
            loading_.push_back(v);
            if (end) transmit();
        }
    }

    void attachCable(EthernetCable* cable) override {
        cable_ = cable;
        ++listenGeneration_;
        if (cable_) scheduleListen(ethernet::kCablePollSeconds);
    }
    unsigned long long framesSent() const override { return framesSent_; }
    unsigned long long framesReceived() const override { return framesReceived_; }
    std::string summary() const override {
        char line[160];
        std::snprintf(line, sizeof line, "BMac: %llu frame(s) sent, %llu received, %u missed; TXCFG $%04X RXCFG $%04X",
                      framesSent_, framesReceived_, missed_, reg(kTxConfig), reg(kRxConfig));
        return line;
    }

    void access(BusCycle& c, Address offset) override {
        const unsigned r = unsigned(offset) & 0xFF0u;
        const unsigned shift = 8 * (unsigned(offset) & 1u);
        const uint16_t lanes = uint16_t((c.size == 1 ? 0xFFu : 0xFFFFu) << shift);
        if (c.kind == AccessKind::Write) {
            if (!held_) write(r, uint16_t((reg(r) & ~lanes) | (uint32_t(c.data) << shift & lanes)));
            c.completeWrite();
            return;
        }
        c.completeRead(held_ ? 0 : (read(r) & lanes) >> shift);
    }

private:
    static constexpr unsigned kSromAddress = 10, kSromAddressBits = 6, kSromWords = 1u << kSromAddressBits;
    static constexpr unsigned kSramWords = 1024;  // 2 KB each way
    enum SromPin : uint16_t { kSelect = 1, kClock = 2, kDataOut = 4, kDataIn = 8 };

    static constexpr uint8_t reversed(uint8_t v) {
        uint8_t r = 0;
        for (unsigned i = 0; i < 8; ++i) r = uint8_t(r << 1 | (v >> i & 1));
        return r;
    }
    uint16_t reg(unsigned r) const { return registers_[r >> 4]; }
    uint16_t& at(unsigned r) { return registers_[r >> 4]; }
    bool running() const { return enabled_ && !held_; }
    bool looped() const { return reg(kXif) & kLoopback; }

    // the core's defaults (STP2002QFP tables 146 to 187)
    void resetTransmitter() {
        ++transmitGeneration_;
        transmitting_ = false;
        loading_.clear();
        at(kTxConfig) = 0;
        at(kIpg1) = 0x08;
        at(kIpg2) = 0x04;
        at(kAttemptLimit) = 0x10;
        at(kSlotTime) = 0x40;
        at(kPreambleSize) = 0x07;
        at(kPreamble) = 0xAA;
        at(kStartFrame) = 0xAB;
        at(kJamSize) = 0x04;
        at(kTxMax) = 0x05EE;
        at(kTxMin) = 0x40;
    }
    void resetReceiver() {
        at(kRxConfig) = 0;
        at(kRxMax) = 0x05EE;
        at(kRxMin) = 0x40;
    }
    void resetCell() {
        registers_.fill(0);
        at(kIntDisable) = 0xFFFF;
        resetTransmitter();
        resetReceiver();
        sromBits_ = 0;
        follow();
    }

    uint16_t read(unsigned r) {
        switch (r) {
            case kStatus: {
                const uint16_t v = reg(kStatus);
                at(kStatus) = 0;
                follow();
                return v;
            }
            case kPeakAttempts: return 0;  // no frame collides
            case kTransceiver: return uint16_t((reg(r) & ~kNoLink) | (cable_ ? 0 : kNoLink));
            case kChipId: return kIdentityHeathrow;
            case kMif: return uint16_t(reg(r) | kMifDataIn);  // no phy on the wire: pulled up
            case kSrom: return uint16_t((reg(r) & ~kDataOut) | (sromOut_ ? kDataOut : 0));
            case kSramHigh: return uint16_t(sram_[reg(kSramAddress) % kSramWords] >> 16);
            case kSramLow: return uint16_t(sram_[reg(kSramAddress) % kSramWords]);
            default: return reg(r);
        }
    }
    void write(unsigned r, uint16_t v) {
        switch (r) {
            case kStatus: case kChipId: case kTxPointer: case kRxPointer: case kPeakAttempts: case kTxState:
            case kRxState:
                return;
            case kIntDisable:
                at(r) = v;
                follow();
                return;
            case kTxReset:
                if (v & 1) resetTransmitter();  // the bit clears itself (7.5.29)
                return;
            case kRxReset:
                if (v == 0) resetReceiver();  // written with zero (7.5.49)
                return;
            case kSrom:
                clockSrom(reg(r), v);
                at(r) = v;
                return;
            case kSramHigh: {
                uint32_t& w = sram_[reg(kSramAddress) % kSramWords];
                w = (w & 0xFFFFu) | uint32_t(v) << 16;
                return;
            }
            case kSramLow: {
                uint32_t& w = sram_[reg(kSramAddress) % kSramWords];
                w = (w & 0xFFFF0000u) | v;
                return;
            }
            default:
                at(r) = v;
                if (r == kTxConfig || r == kTxFifo) pullTransmit();
        }
    }
    void follow() {
        const uint16_t s = reg(kStatus);
        if (sent_) sent_(s & kFrameSent);
        const bool on = s & ~reg(kIntDisable);
        if (on == asserted_) return;
        asserted_ = on;
        if (interrupt_) interrupt_(on);
    }
    void raise(uint16_t bits) {
        at(kStatus) = uint16_t(reg(kStatus) | bits);
        follow();
    }

    // a microwire part: a start bit, two of command, the address, then 16 bits out
    void clockSrom(uint16_t was, uint16_t now) {
        if (!(now & kSelect)) {
            sromBits_ = 0;
            sromShift_ = 0;
            sromOut_ = true;  // released, pulled up
            return;
        }
        if ((was & kClock) || !(now & kClock)) return;
        const bool in = now & kDataIn;
        constexpr unsigned kHead = 3 + kSromAddressBits;
        if (sromBits_ == 0 && !in) return;  // no start bit yet
        ++sromBits_;
        if (sromBits_ <= kHead) {
            sromShift_ = sromShift_ << 1 | unsigned(in);
            if (sromBits_ < kHead) return;
            sromReading_ = sromShift_ >> kSromAddressBits == 6;
            sromWord_ = srom_[sromShift_ % kSromWords];
            if (sromReading_) sromOut_ = false;  // a zero leads the data
            return;
        }
        if (!sromReading_) return;
        sromOut_ = sromWord_ & 0x8000;
        sromWord_ = uint16_t(sromWord_ << 1);
    }

    void transmit() {
        std::vector<uint8_t> frame;
        frame.swap(loading_);
        if (!(reg(kTxConfig) & kNoFcs)) {
            if (frame.size() + 4 < reg(kTxMin)) frame.resize(reg(kTxMin) - 4u, 0);
            const uint32_t crc = ethernet::fcs(frame);
            for (unsigned i = 0; i < 4; ++i) frame.push_back(uint8_t(crc >> (8 * i)));
        }
        const bool tooLong = frame.size() > reg(kTxMax);
        transmitting_ = true;
        const uint64_t g = ++transmitGeneration_;
        const bool loop = looped();
        if (!tooLong) {
            ++framesSent_;
            if (!loop && cable_) cable_->send(frame);
        }
        const double seconds = ethernet::wireSeconds(frame.size());
        after(seconds, [this, g, tooLong, loop, sent = std::move(frame)] {
            if (g != transmitGeneration_) return;
            transmitting_ = false;
            raise(tooLong ? kFrameSent | kTxTooLong : kFrameSent);
            if (loop && !tooLong) arrive(sent);
            pullTransmit();
        });
    }

    bool addressed(const std::vector<uint8_t>& f) const {
        const uint16_t c = reg(kRxConfig);
        if (c & kPromiscuous) return true;
        const std::array<unsigned, 3> to{unsigned(f[0] << 8 | f[1]), unsigned(f[2] << 8 | f[3]), unsigned(f[4] << 8 | f[5])};
        if ((to[0] & to[1] & to[2]) == 0xFFFF) return true;
        // address 0 holds the first two bytes
        bool own = true;
        for (unsigned i = 0; i < 3; ++i) own = own && to[i] == reg(kAddress0 - 0x10 * i);
        if (own) return true;
        if (!(f[0] & 1)) return false;
        if (c & kAllGroups) return true;
        if (!(c & kHashFilter)) return false;
        // the crc's top six bits; hash 3 holds bits 63 to 48 (7.5.62)
        uint32_t crc = 0xFFFFFFFFu;
        for (unsigned i = 0; i < 6; ++i) {
            crc ^= f[i];
            for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        const unsigned bit = crc >> 26;
        return reg(kHash0 - 0x10 * (bit >> 4)) >> (bit & 15) & 1;
    }

    void arrive(std::vector<uint8_t> frame) {
        const uint16_t c = reg(kRxConfig);
        if (!running() || !(c & kMacEnable) || !(reg(kRxFifo) & kFifoEnable) || frame.size() < 14) return;
        if (!addressed(frame)) return;
        if (c & kRejectOwn) {
            bool own = true;
            for (unsigned i = 0; i < 3; ++i) own = own && unsigned(frame[6 + 2 * i] << 8 | frame[7 + 2 * i]) == reg(kAddress0 - 0x10 * i);
            if (own) return;
        }
        if (!(c & kNoErrorCheck)) {
            if (frame.size() < reg(kRxMin)) return;
            if (frame.size() > reg(kRxMax)) {
                count(kLengthErrors, 0xFF, kLengthCountExpired);
                return;
            }
        }
        if (!(c & kKeepFcs)) frame.resize(frame.size() - 4);
        const uint16_t status = uint16_t(frame.size() & kLengthMask);
        if (frame.size() & 1) frame.push_back(0);  // the fifo is a word wide
        frame.push_back(uint8_t(status >> 8));
        frame.push_back(uint8_t(status));
        if (!sink_ || !sink_(std::move(frame))) {
            ++missed_;
            return;
        }
        ++framesReceived_;
        count(kFrameCount, 0xFFFF, kFrameCountExpired);
        raise(kFrameReceived);
    }
    void count(unsigned r, uint16_t most, uint16_t expired) {
        at(r) = uint16_t((reg(r) + 1) & most);
        if (reg(r) == 0) raise(expired);
    }

    template <class F>
    void after(double seconds, F f) {
        if (!scheduler_ || !clock_) return f();
        scheduler_->scheduleAfter(Tick(std::llround(seconds * double(clock_->masterRate()))), std::move(f), "BMac");
    }
    void scheduleListen(double seconds) {
        if (!scheduler_ || !clock_) return;
        const uint64_t g = listenGeneration_;
        scheduler_->scheduleHostPollAfter(Tick(std::llround(seconds * double(clock_->masterRate()))),
                                          [this, g] { listen(g); }, "BMac cable");
    }
    void listen(uint64_t generation) {
        if (generation != listenGeneration_ || !cable_) return;
        if (!cable_->receive(arriving_)) return scheduleListen(ethernet::kCablePollSeconds);
        scheduler_->noteHostInput();
        const double seconds = ethernet::wireSeconds(arriving_.size());
        if (!looped()) arrive(arriving_);
        scheduleListen(seconds);
    }

    std::string name_;
    Scheduler* scheduler_ = nullptr;
    const MasterClock* clock_ = nullptr;
    std::function<void(bool)> interrupt_, sent_;
    TransmitSource source_;
    ReceiveSink sink_;
    EthernetCable* cable_ = nullptr;
    std::array<uint16_t, 0x100> registers_{};
    std::array<uint32_t, kSramWords> sram_{};
    std::array<uint16_t, kSromWords> srom_{};
    unsigned sromBits_ = 0, sromShift_ = 0;
    uint16_t sromWord_ = 0;
    bool sromOut_ = true, sromReading_ = false;
    bool enabled_ = false, held_ = false, asserted_ = false, transmitting_ = false;
    std::vector<uint8_t> loading_, arriving_;
    uint64_t transmitGeneration_ = 0, listenGeneration_ = 0;
    unsigned long long framesSent_ = 0, framesReceived_ = 0;
    unsigned missed_ = 0;
};

}  // namespace happymac
