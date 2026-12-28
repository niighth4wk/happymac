// plan_b.hpp - plan b: the 7196's pictures onto a pci bus, by two dma channels
// references: Power Macintosh 8500/7500 ERS 062-1457 1.3.5.3, 1.3.5.4 ("TNT ERS"); the registers as Apple's
//             video digitizer in Mac OS 8.1 uses them; NetBSD boot logs of real 7500s (class, revision)

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/machines/machine.hpp"
#include "happymac/devices/controllers/dbdma.hpp"
#include "happymac/devices/expansion/pci.hpp"
#include "happymac/devices/video/saa7196.hpp"

namespace happymac {

class PlanB : public PciTarget {
public:
    static constexpr unsigned kIdsel = 13;
    static constexpr uint32_t kIdentity = 0x0004106B, kClass = 0xFF000001;
    static constexpr unsigned kVendorDevice = 0x00, kCommandStatus = 0x04, kClassRevision = 0x08, kBase = 0x10;
    static constexpr uint32_t kMemorySpace = 1u << 1, kMaster = 1u << 2, kCommandBits = 0x0116;
    static constexpr uint32_t kBytes = 0x400;

    // --- registers ---
    static constexpr uint32_t kPixels = 0x00, kPixelFormat = 0x40, kPixelFormat2 = 0x44, kClipMask = 0x80,
                              kInterruptEnable = 0x104, kInterruptClear = 0x108, kInterruptStatus = 0x10C,
                              kDecoderAddress = 0x200, kDecoderData = 0x204, kDecoderStatus = 0x208;
    static constexpr uint32_t kChannelBytes = 0x40;
    // the format: 0 is 8 bits, 2 is 16, 4 is 32
    static constexpr uint32_t kClipped = 1u << 3;
    // the interrupt registers: a channel's request, and the field it was in
    static constexpr uint32_t kRequest = 1u << 0, kSecondField = 1u << 10;
    // --- the channels' s bits: s0 is software's, the others the picture's ---
    static constexpr uint8_t kGo = 1u << 0, kVerticalSync = 1u << 1, kSecond = 1u << 2;

    using Memory = std::function<bool(uint32_t address, unsigned bytes, uint8_t* data, bool write)>;

    PlanB() { reset(); }
    const std::string& pciName() const override { return name_; }

    void attach(Machine& machine, Tick commandTicks, Memory memory) {
        scheduler_ = &machine.scheduler();
        rate_ = double(machine.clock().masterRate());
        memory_ = std::move(memory);
        for (DbdmaChannel* c : {&pixels_, &mask_}) {
            DbdmaChannel::Host h;
            h.read = [this](uint32_t a, unsigned n, uint8_t* p) { return memory_(a, n, p, false); };
            h.write = [this](uint32_t a, unsigned n, const uint8_t* p) { return store(a, n, p); };
            h.interrupt = [this] {
                status_ |= kRequest;
                followInterrupt();
            };
            h.notBuilt = [this](const std::string& what) { if (notBuilt_) notBuilt_(what); };
            h.scheduler = scheduler_;
            h.commandTicks = commandTicks;
            c->attach(std::move(h));
        }
    }
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    void onNotBuilt(std::function<void(const std::string&)> f) { notBuilt_ = std::move(f); }
    Saa7196& decoder() { return decoder_; }

    void reset() {
        configuration_ = {};
        configuration_.set(kVendorDevice, kIdentity);
        configuration_.set(kCommandStatus, 0, kCommandBits);
        configuration_.set(kClassRevision, kClass);
        configuration_.set(kBase, 0, ~(kBytes - 1));
        pixels_.reset();
        mask_.reset();
        decoder_.reset();
        format_ = format2_ = enable_ = status_ = 0;
        subaddress_ = 0;
        running_ = false;
        ++generation_;
        followInterrupt();
    }

    bool pciAccess(PciCycle& c) override {
        if (c.space == PciCycle::Space::Configuration) {
            configuration_.access(c);
            return true;
        }
        const uint32_t offset = c.address - configuration_.get(kBase);
        if (c.space != PciCycle::Space::Memory || offset >= kBytes ||
            !(configuration_.get(kCommandStatus) & kMemorySpace)) return false;
        const uint32_t reg = offset & ~3u;
        const unsigned shift = 8 * (offset & 3);
        if (c.write) writeRegister(reg, c.data << shift);
        else c.data = readRegister(reg) >> shift & (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1);
        return true;
    }

    std::string describe() const {
        char text[240];
        std::snprintf(text, sizeof text, "Plan B at $%08X: format $%02X, %llu field(s), %llu line(s) stored, %llu lost; "
                      "channels $%04X at $%08X, $%04X at $%08X; 7196 $20 $%02X, $30 $%02X",
                      unsigned(configuration_.get(kBase)), unsigned(format_), fields_, linesStored_, linesLost_,
                      unsigned(pixels_.status()), unsigned(pixels_.commandPointer()), unsigned(mask_.status()),
                      unsigned(mask_.commandPointer()), unsigned(decoder_.registerValue(Saa7196::kFormats)),
                      unsigned(decoder_.registerValue(Saa7196::kDataPath)));
        return text;
    }
    // --- counters, for reports ---
    unsigned long long linesStored() const { return linesStored_; }
    unsigned long long linesLost() const { return linesLost_; }
    unsigned long long fields() const { return fields_; }

private:
    uint32_t readRegister(uint32_t reg) {
        followField();
        if (reg < kChannelBytes) return pixels_.readRegister(reg);
        if (reg >= kClipMask && reg < kClipMask + kChannelBytes) return mask_.readRegister(reg - kClipMask);
        switch (reg) {
            case kPixelFormat: return format_;
            case kPixelFormat2: return format2_;
            case kInterruptEnable: return enable_;
            case kInterruptStatus: return status_;
            case kDecoderAddress: return subaddress_;
            case kDecoderStatus: return decoder_.status(!second_);
            default: return 0;
        }
    }
    void writeRegister(uint32_t reg, uint32_t v) {
        if (reg < kChannelBytes) {
            followField();
            pixels_.writeRegister(reg, v);
            run();
            return;
        }
        if (reg >= kClipMask && reg < kClipMask + kChannelBytes) {
            followField();
            mask_.writeRegister(reg - kClipMask, v);
            run();
            return;
        }
        switch (reg) {
            case kPixelFormat: format_ = v; break;
            case kPixelFormat2: format2_ = v; break;
            case kInterruptEnable: enable_ = v; followInterrupt(); break;
            case kInterruptClear: status_ &= ~v; followInterrupt(); break;
            case kDecoderAddress: subaddress_ = uint8_t(v); break;
            case kDecoderData: decoder_.write(subaddress_, uint8_t(v)); break;
            default: break;
        }
    }
    void followInterrupt() {
        const bool on = status_ & enable_ & kRequest;
        if (interrupt_ && on != interruptOn_) interrupt_(on);
        interruptOn_ = on;
    }

    // --- the field, a function of time ---
    struct Place {
        uint64_t count;  // lines since power-on
        unsigned line;   // in the field, from the rise of vs
        bool second;
    };
    double lineTicks() const { return rate_ / decoder_.lineHz(); }
    Place place(uint64_t count) const {
        const unsigned first = decoder_.linesPerField(true), both = first + decoder_.linesPerField(false);
        const unsigned l = unsigned(count % both);
        return l < first ? Place{count, l, false} : Place{count, l - first, true};
    }
    void followField() {
        if (!scheduler_) return;
        const Place p = place(uint64_t(double(scheduler_->now()) / lineTicks()));
        showField(p);
    }
    void showField(const Place& p) {
        second_ = p.second;
        status_ = second_ ? status_ | kSecondField : status_ & ~kSecondField;
        for (DbdmaChannel* c : {&pixels_, &mask_}) {
            // the field first: a program looks at it as vs falls
            c->setStatusBits(kSecond, second_);
            c->setStatusBits(kVerticalSync, p.line < Saa7196::kVsLines);
        }
    }

    // --- a line at a time, while a channel runs ---
    void run() {
        if (running_ || !scheduler_ || !(pixels_.active() || mask_.active())) return;
        running_ = true;
        next_ = uint64_t(double(scheduler_->now()) / lineTicks()) + 1;
        scheduleLine();
    }
    void scheduleLine() {
        const uint64_t mine = ++generation_;
        const Tick at = std::max(Tick(double(next_) * lineTicks()) + 1, scheduler_->now());
        scheduler_->scheduleAfter(at - scheduler_->now(), [this, mine] {
            if (mine != generation_) return;
            lineEnded(place(next_ - 1));
            showField(place(next_));
            if (!pixels_.active() && !mask_.active()) {
                running_ = false;
                return;
            }
            ++next_;
            scheduleLine();
        }, "Plan B line");
    }
    void lineEnded(const Place& p) {
        if (p.line == Saa7196::kVsLines - 1) {
            decoder_.startField(!p.second);
            ++fields_;
        }
        if (p.line < Saa7196::kVsLines || !decoder_.scaleLine(p.line, line_)) return;
        // no channel ready: the fifo runs over and the line is lost
        if (!pixels_.receives()) {
            ++linesLost_;
            return;
        }
        const unsigned n = std::min<unsigned>(pixels_.left(), unsigned(line_.size()));
        clipping_ = format_ & kClipped;
        if (clipping_ && mask_.sends()) {
            maskLine_.assign(mask_.left(), 0);
            mask_.take(maskLine_.data(), mask_.left());
        } else {
            maskLine_.clear();
        }
        storing_ = true;
        pixels_.put(line_.data(), n);
        storing_ = clipping_ = false;
        ++linesStored_;
    }

    // a clipped pixel's byte enables stay off
    bool store(uint32_t a, unsigned n, const uint8_t* from) {
        if (!storing_ || !clipping_) return memory_(a, n, const_cast<uint8_t*>(from), true);
        storing_ = false;  // the status that follows is not a picture
        const unsigned bytes = 1u << (format_ >> 1 & 3);
        auto shown = [&](unsigned at) {
            const unsigned x = at / bytes;
            return x / 8 < maskLine_.size() && (maskLine_[x / 8] >> (7 - x % 8) & 1);
        };
        for (unsigned at = 0; at < n;) {
            unsigned end = at;
            while (end < n && shown(end)) ++end;
            if (end > at && !memory_(a + at, end - at, const_cast<uint8_t*>(from) + at, true)) return false;
            at = std::max(end, at);
            while (at < n && !shown(at)) ++at;
        }
        return true;
    }

    std::string name_ = "Plan B";
    PciConfiguration configuration_;
    DbdmaChannel pixels_{"Plan B's pixel channel", kGo | kVerticalSync | kSecond, kGo};
    DbdmaChannel mask_{"Plan B's clip mask channel", kGo | kVerticalSync | kSecond, kGo};
    Saa7196 decoder_;
    uint32_t format_ = 0, format2_ = 0, enable_ = 0, status_ = 0;
    uint8_t subaddress_ = 0;
    std::vector<uint8_t> line_, maskLine_;
    bool storing_ = false, clipping_ = false, second_ = false, running_ = false, interruptOn_ = false;
    uint64_t next_ = 0, generation_ = 0;
    Scheduler* scheduler_ = nullptr;
    double rate_ = 1;
    Memory memory_;
    std::function<void(bool)> interrupt_;
    std::function<void(const std::string&)> notBuilt_;
    unsigned long long linesStored_ = 0, linesLost_ = 0, fields_ = 0;
};

}  // namespace happymac
