// dbdma.hpp - one descriptor-based dma channel
// references: Grand Central ERS 1.02 (24 February 1995) ch. 5

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "happymac/core/scheduler.hpp"

namespace happymac {

// runs a list of 16-byte commands in memory; a device moves the bytes
class DbdmaChannel {
public:
    // --- registers, offsets in the channel's $100 (table 5) ---
    static constexpr uint32_t kControl = 0x00, kStatus = 0x04, kCommandPointer = 0x0C, kInterruptSelect = 0x10,
                              kBranchSelect = 0x14, kWaitSelect = 0x18;
    // --- ChannelStatus (5.2.2) ---
    static constexpr uint16_t kRun = 1u << 15, kPause = 1u << 14, kFlush = 1u << 13, kWake = 1u << 12,
                              kDead = 1u << 11, kActive = 1u << 10, kBranchTaken = 1u << 8;
    // --- the command's fields (table 8) ---
    enum Command : unsigned {
        kOutputMore = 0, kOutputLast = 1, kInputMore = 2, kInputLast = 3, kStoreQuad = 4, kLoadQuad = 5, kNop = 6,
        kStop = 7,
    };
    static constexpr unsigned kCommandBytes = 16;

    // what the channel needs of the chip around it
    struct Host {
        // the bytes at a pci address as the bus sees them; false is an abort
        std::function<bool(uint32_t address, unsigned bytes, uint8_t* to)> read;
        std::function<bool(uint32_t address, unsigned bytes, const uint8_t* from)> write;
        std::function<void()> interrupt;
        // a transfer command began, or went on after a pause: the device may move bytes
        std::function<void()> transfer;
        std::function<void(const std::string&)> notBuilt;
        Scheduler* scheduler = nullptr;
        Tick commandTicks = 1;  // a command's fetch and its status write on the bus
    };

    // implemented: the s7-s0 bits this channel has; software writes only `written`
    DbdmaChannel(std::string name, uint8_t implemented, uint8_t written)
        : name_(std::move(name)), implemented_(implemented), written_(written) {}
    void attach(Host host) { host_ = std::move(host); }
    const std::string& name() const { return name_; }

    void reset() {
        status_ = 0;
        pointer_ = interruptSelect_ = branchSelect_ = waitSelect_ = 0;
        phase_ = Phase::Idle;
        held_.reset();
        ++generation_;
    }

    uint32_t readRegister(uint32_t offset) const {
        switch (offset) {
            case kStatus: return status_;
            case kCommandPointer: return pointer_;
            case kInterruptSelect: return interruptSelect_;
            case kBranchSelect: return branchSelect_;
            case kWaitSelect: return waitSelect_;
            default: return 0;  // the control register too (table 7)
        }
    }
    void writeRegister(uint32_t offset, uint32_t v) {
        const uint32_t select = uint32_t(implemented_) << 16 | implemented_;
        switch (offset) {
            case kControl: writeControl(uint16_t(v >> 16), uint16_t(v)); break;
            case kCommandPointer:
                if (!(status_ & kActive)) {
                    pointer_ = v & ~(kCommandBytes - 1);
                    phase_ = Phase::Idle;  // a paused command is given up
                }
                break;
            case kInterruptSelect: interruptSelect_ = v & select; break;
            case kBranchSelect: branchSelect_ = v & select; break;
            case kWaitSelect: waitSelect_ = v & select; break;
            default: break;
        }
    }

    // --- the device's side ---
    bool active() const { return status_ & kActive; }
    // a transfer is under way, that direction, with bytes left
    bool sends() const { return moving() && command_ <= kOutputLast; }
    bool receives() const { return moving() && command_ >= kInputMore; }
    unsigned left() const { return left_; }
    bool lastOfRecord() const { return command_ == kOutputLast || command_ == kInputLast; }

    // n bytes from memory to the device, n no more than left()
    bool take(uint8_t* to, unsigned n) {
        if (!host_.read(address_, n, to)) return die();
        moved(n);
        return true;
    }
    // and from the device to memory
    bool put(const uint8_t* from, unsigned n) {
        if (!host_.write(address_, n, from)) return die();
        moved(n);
        return true;
    }
    // half of a 16-bit device's word, where a command ends between its bytes: the next command has it
    std::optional<uint8_t>& held() { return held_; }
    // the device ended the transfer early
    void endTransfer() {
        if (moving()) finish();
    }
    // the hardware's own status bits
    void setStatusBits(uint8_t bits, bool on) {
        status_ = uint16_t(on ? status_ | bits : status_ & ~bits);
        lookAtWait();
    }
    void setStatusField(uint8_t mask, uint8_t value) {
        status_ = uint16_t((status_ & ~mask) | (value & mask));
        lookAtWait();
    }
    bool die() {
        status_ = uint16_t((status_ | kDead) & ~kActive);
        phase_ = Phase::Idle;
        ++generation_;
        host_.interrupt();
        return false;
    }
    uint16_t status() const { return status_; }
    uint32_t commandPointer() const { return pointer_; }
    unsigned long long commands() const { return commands_; }

private:
    enum class Phase : uint8_t { Idle, Fetching, Moving, Waiting };
    bool moving() const { return phase_ == Phase::Moving && (status_ & kActive); }

    void writeControl(uint16_t mask, uint16_t data) {
        const uint16_t was = status_, own = uint16_t(mask & (kRun | kPause | written_));
        status_ = uint16_t((status_ & ~own) | (data & own));
        // flush and wake are set by software, cleared by the channel
        status_ = uint16_t(status_ | (data & mask & (kFlush | kWake)));
        if (!(status_ & kRun)) {
            if (was & kRun) abort();
            held_.reset();
            status_ = uint16_t(status_ & ~(kDead | kActive | kWake | kFlush));
            return;
        }
        if (status_ & (kPause | kDead)) {
            status_ = uint16_t(status_ & ~(kActive | kFlush));
        } else if (!(was & kRun) || (was & kPause) || ((status_ & kWake) && !(status_ & kActive))) {
            status_ = uint16_t(status_ | kActive);
            if (phase_ == Phase::Idle) fetchSoon();
            else if (phase_ == Phase::Fetching) fetchSoon();
            else if (phase_ == Phase::Moving && host_.transfer) host_.transfer();
        }
        if (status_ & kFlush) {
            // bytes go to memory as they come: only the partial status is owed
            if (receives()) writeStatus();
            status_ = uint16_t(status_ & ~kFlush);
        }
        lookAtWait();
    }

    // run cleared: the transfer ends, its status returned (5.2.2)
    void abort() {
        ++generation_;
        const bool transfer = phase_ == Phase::Moving || phase_ == Phase::Waiting;
        phase_ = Phase::Idle;
        if (!transfer) return;
        writeStatus();
        if (chosen(interruptField(), interruptSelect_)) host_.interrupt();
    }

    void fetchSoon() {
        phase_ = Phase::Fetching;
        const uint64_t mine = ++generation_;
        host_.scheduler->scheduleAfter(host_.commandTicks, [this, mine] {
            if (mine == generation_ && phase_ == Phase::Fetching && (status_ & kActive)) fetch();
        }, "DBDMA command");
    }

    static uint32_t littleEndian(const uint8_t* p) {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }
    void fetch() {
        uint8_t raw[kCommandBytes];
        if (!host_.read(pointer_, kCommandBytes, raw)) {
            die();
            return;
        }
        ++commands_;
        status_ = uint16_t(status_ & ~kWake);
        word_ = littleEndian(raw);
        address_ = littleEndian(raw + 4);
        argument_ = littleEndian(raw + 8);
        command_ = word_ >> 28;
        left_ = word_ & 0xFFFF;
        switch (command_) {
            case kOutputMore: case kOutputLast: case kInputMore: case kInputLast:
                phase_ = Phase::Moving;
                if (left_ == 0) finish();
                else if (host_.transfer) host_.transfer();
                return;
            case kStoreQuad: case kLoadQuad: quad(); return;
            case kNop: left_ = 0; finish(); return;
            case kStop:
                status_ = uint16_t(status_ & ~kActive);
                phase_ = Phase::Idle;
                return;
            default:
                host_.notBuilt(name_ + ": a reserved DBDMA command");
        }
    }

    // four bytes at once, or one or two: an odd count is mapped (table 14)
    void quad() {
        const unsigned n = left_ & 4 ? 4 : left_ & 2 ? 2 : 1;
        const uint32_t a = address_ & ~(n - 1);
        uint8_t b[4] = {};
        left_ = 0;
        if (command_ == kStoreQuad) {
            for (unsigned i = 0; i < 4; ++i) b[i] = uint8_t(argument_ >> (8 * i));
            if (!host_.write(a, n, b)) {
                die();
                return;
            }
        } else {
            if (!host_.read(a, n, b) || !host_.write(pointer_ + 8, n, b)) {
                die();
                return;
            }
        }
        // no branch: the fourth word is data
        finish();
    }

    void moved(unsigned n) {
        address_ += n;
        left_ -= n;
        if (left_ == 0) finish();
    }

    unsigned interruptField() const { return word_ >> 20 & 3; }
    bool condition(uint32_t select) const {
        const uint8_t mask = uint8_t(select >> 16), value = uint8_t(select);
        return (status_ & mask) == (value & mask);
    }
    // never, if true, if false, always (tables 11-13)
    bool chosen(unsigned field, uint32_t select) const {
        return field == 3 || (field == 1 && condition(select)) || (field == 2 && !condition(select));
    }

    // the wait comes before the status and the interrupt (5.3.1.5)
    void finish() {
        phase_ = Phase::Waiting;
        lookAtWait();
    }
    void lookAtWait() {
        if (phase_ != Phase::Waiting || !(status_ & kActive)) return;
        if (chosen(word_ >> 16 & 3, waitSelect_)) return;
        const bool branches = command_ != kStoreQuad && command_ != kLoadQuad && chosen(word_ >> 18 & 3, branchSelect_);
        status_ = uint16_t(branches ? status_ | kBranchTaken : status_ & ~kBranchTaken);
        if (!writeStatus()) return;
        pointer_ = branches ? argument_ & ~(kCommandBytes - 1) : pointer_ + kCommandBytes;
        const bool interrupts = chosen(interruptField(), interruptSelect_);
        fetchSoon();
        if (interrupts) host_.interrupt();
    }
    // resCount and xferStatus, its active bit always set (5.3.1.7)
    bool writeStatus() {
        const uint16_t s = uint16_t(status_ | kActive);
        const uint8_t b[4] = {uint8_t(left_), uint8_t(left_ >> 8), uint8_t(s), uint8_t(s >> 8)};
        return host_.write(pointer_ + 12, 4, b) || die();
    }

    std::string name_;
    uint8_t implemented_, written_;
    Host host_;
    uint16_t status_ = 0;
    uint32_t pointer_ = 0, interruptSelect_ = 0, branchSelect_ = 0, waitSelect_ = 0;
    Phase phase_ = Phase::Idle;
    uint64_t generation_ = 0;
    std::optional<uint8_t> held_;
    // the command under way
    uint32_t word_ = 0, address_ = 0, argument_ = 0;
    unsigned command_ = kStop, left_ = 0;
    unsigned long long commands_ = 0;
};

}  // namespace happymac
