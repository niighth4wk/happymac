// grand_central.hpp - grand central, the i/o controller of the first pci power macintoshes
// references: Grand Central ERS 1.02 (24 February 1995); Power Macintosh 7200 schematic 820-0583 sheet 16

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/controllers/dbdma.hpp"
#include "happymac/devices/expansion/pci.hpp"

namespace happymac {

// interrupts, eleven dma channels, the audio port and sixteen device windows
class GrandCentral : public PciTarget {
public:
    // --- configuration (ch. 4) ---
    static constexpr uint32_t kIdentity = 0x0002106B, kClass = 0xFF000000;
    static constexpr uint32_t kCommandWritable = 0x0056;  // memory, master, postable writes, parity
    static constexpr uint32_t kCommandMemory = 1u << 1, kCommandMaster = 1u << 2;
    static constexpr uint32_t kBytes = 0x20000;
    static constexpr unsigned kCommandStatus = 0x04, kBaseAddress = 0x10;

    // --- the map (3.2, 3.3) ---
    static constexpr uint32_t kInterruptEvents = 0x20, kInterruptMask = 0x24, kInterruptClear = 0x28,
                              kInterruptLevels = 0x2C;
    static constexpr uint32_t kChannelBase = 0x8000, kChannelStride = 0x100;
    static constexpr uint32_t kDeviceBase = 0x10000, kDeviceStride = 0x1000;
    enum Channel : unsigned {
        kScsi0 = 0, kFloppy = 1, kEthernetTransmit = 2, kEthernetReceive = 3, kSccATransmit = 4, kSccAReceive = 5,
        kSccBTransmit = 6, kSccBReceive = 7, kAudioOut = 8, kAudioIn = 9, kScsi1 = 10,
        kIde0 = 11, kIde1 = 12, kChannels = 13,  // o'hare's (Heathrow ERS table 7)
    };
    enum Window : unsigned {
        kScsi0Window = 0, kMaceWindow = 1, kSccCompatibleWindow = 2, kSccWindow = 3, kAudioWindow = 4,
        kSwim3Window = 5, kViaWindow = 6, kViaWindow2 = 7, kScsi1Window = 8, kEthernetPromWindow = 9,
        kDevice1 = 10, kDevice2 = 11, kDevice3 = 12, kDevice4 = 13, kDevice5 = 14, kDevice6 = 15,
        kWindows = 112,  // as many as a later chip's 512 KB holds
    };
    // interrupt bits past the channels' own (6.2.1)
    enum Source : unsigned {
        kScsi0Interrupt = 12, kScsi1Interrupt = 13, kMaceInterrupt = 14, kSccAInterrupt = 15, kSccBInterrupt = 16,
        kAudioInterrupt = 17, kViaInterrupt = 18, kSwim3Interrupt = 19, kExternal0 = 20,
    };
    static constexpr uint32_t kBothEdges = 1u << 31;  // the mask's IntMode, the clear's Mode1Clear

    // what a chip patterned after grand central has of its own
    struct Kind {
        const char* name;
        uint32_t identity, classRevision, bytes;
        uint32_t channels;      // one bit each
        uint8_t scsi0Status;    // the first channel's implemented s7-s0
    };
    static constexpr uint32_t kFirstChannels = (1u << 11) - 1;

    // --- the audio module (8.2) ---
    static constexpr uint32_t kSoundControl = 0x00, kCodecControl = 0x10, kCodecStatus = 0x20, kClipCount = 0x30,
                              kByteSwap = 0x40;
    static constexpr uint32_t kSoundWritable = 0x0001E7FF | 0, kRateShift = 8, kSoundError = 1u << 11,
                              kPortChange = 1u << 12, kErrorInterrupt = 1u << 13, kPortInterrupt = 1u << 14;
    // selected at reset: the rom and the sound driver only ever keep these bits,
    // and the chime sounds (the ERS's table says 0)
    static constexpr uint32_t kFirstSubFrames = 0x11;
    static constexpr uint32_t kCodecBusy = 1u << 24, kCodecControlBits = 0x00FFFFFF;
    static constexpr uint32_t kCodecErrorBits = 0x000F0000, kInputPortBits = 0xF;
    // ClkAudio's cycles a frame at each rate
    static constexpr unsigned kFrameCycles[8] = {512, 768, 1024, 1280, 1536, 2048, 2560, 3072};
    static constexpr unsigned kFrameBytes = 4;

    struct Codec {
        std::function<void(unsigned address, unsigned data)> control;  // an expanded-mode word
        std::function<uint32_t()> status;                              // the auxiliary status cells
        std::function<void(uint32_t)> play;                            // left in the high half
        std::function<uint32_t(Tick from, Tick to)> record;
    };

    using Memory = std::function<bool(uint32_t address, unsigned bytes, uint8_t* data, bool write)>;

    GrandCentral() : GrandCentral(Kind{"Grand Central", kIdentity, kClass, kBytes, kFirstChannels, 0x21}) {}
    explicit GrandCentral(const Kind& kind) : name_(kind.name), kind_(kind) {
        channel_[kScsi0] = DbdmaChannel("SCSI DMA", kind.scsi0Status, 0x01);
        for (unsigned i = 0; i < kChannels; ++i)
            if (kind.channels >> i & 1u) channelBits_ |= 1u << interruptBit(i);
        GrandCentral::reset();
    }

    // memory: a bus master cycle outside this chip; false is an abort
    void attach(Scheduler& scheduler, Tick commandTicks, Tick audioClockTicks, Memory memory) {
        scheduler_ = &scheduler;
        audioClock_ = audioClockTicks;
        memory_ = std::move(memory);
        for (unsigned i = 0; i < kChannels; ++i) {
            DbdmaChannel::Host h;
            h.read = [this](uint32_t a, unsigned n, uint8_t* p) { return master(a, n, p, false); };
            h.write = [this](uint32_t a, unsigned n, const uint8_t* p) {
                return master(a, n, const_cast<uint8_t*>(p), true);
            };
            h.interrupt = [this, i] { channelInterrupt(i); };
            h.transfer = [this, i] {
                if (i == kAudioOut || i == kAudioIn) startFrames();
                else if (pump_[i]) pump_[i]();
            };
            h.notBuilt = [this](const std::string& what) { notBuilt(what); };
            h.scheduler = &scheduler;
            h.commandTicks = commandTicks;
            channel_[i].attach(std::move(h));
        }
    }
    void onNotBuilt(std::function<void(const std::string&)> f) { notBuilt_ = std::move(f); }
    void onCpuInterrupt(std::function<void(bool)> f) { cpuInterrupt_ = std::move(f); }
    void attachCodec(Codec codec) { codec_ = std::move(codec); }
    // a part behind a window; a register every `stride`, one byte wide on lane 0.
    // first: the window's place in a part that fills several
    void attachWindow(unsigned w, Device& device, uint32_t stride, uint32_t mask, unsigned bytes = 1, uint32_t first = 0) {
        window_[w] = {&device, stride, mask, bytes, first};
    }
    // a channel's transfer began: the device moves what it has
    void onTransfer(Channel c, std::function<void()> f) { pump_[c] = std::move(f); }
    DbdmaChannel& channel(Channel c) { return channel_[c]; }
    const DbdmaChannel& channel(unsigned c) const { return channel_[c]; }

    virtual void reset() {
        configuration_ = {};
        configuration_.set(0x00, kind_.identity);
        configuration_.set(kCommandStatus, 0x02000000, kCommandWritable, 0xF9000000);
        configuration_.set(0x08, kind_.classRevision);
        configuration_.set(0x0C, 0x08, 0xFF00);
        configuration_.set(kBaseAddress, 0, ~(kind_.bytes - 1));
        events_ = mask_ = channelLevels_ = 0;
        for (auto& c : channel_) c.reset();
        soundControl_ = kFirstSubFrames;
        codecControl_ = swap_ = 0;
        clips_ = 0;
        updateCpu();
    }

    // --- interrupts (ch. 6) ---
    // a device's or external line's level, true asserted
    void setSource(unsigned bit, bool asserted) {
        const uint32_t b = 1u << bit;
        if (bool(sources_ & b) == asserted) return;
        sources_ ^= b;
        if (asserted || (mask_ & kBothEdges)) events_ |= b;
        updateCpu();
    }
    void setExternal(unsigned n, bool asserted) { setSource(kExternal0 + n, asserted); }
    uint32_t events() const { return events_; }
    uint32_t mask() const { return mask_; }
    uint32_t levels() const { return sources_ | channelLevels_; }
    uint32_t base() const { return configuration_.get(kBaseAddress); }

    // --- the pci side ---
    const std::string& pciName() const override { return name_; }
    bool pciAccess(PciCycle& c) override {
        if (c.space == PciCycle::Space::Configuration) {
            if (c.address >> 8 & 7) return false;  // one function
            configuration_.access(c);
            return true;
        }
        if (c.space != PciCycle::Space::Memory || !(configuration_.get(kCommandStatus) & kCommandMemory) ||
            c.address - base() >= kind_.bytes)
            return false;
        const uint32_t offset = c.address - base();
        if (offset >= kDeviceBase) {
            device(c, offset);
            return true;
        }
        // the dma unit's own registers are longs
        const unsigned shift = 8 * (offset & 3);
        const uint32_t reg = offset & ~3u;
        if (!c.write) {
            c.data = readUnit(reg) >> shift;
            if (c.size < 4) c.data &= (1u << (8 * c.size)) - 1;
            c.steady = true;
            return true;
        }
        const uint32_t lanes = (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << shift;
        if (writeOther(reg, c.data << shift, lanes)) return true;
        if (c.size != 4) {
            notBuilt(name_ + ": part of a DMA register written");
            return true;
        }
        writeUnit(reg, c.data);
        return true;
    }

    // --- audio ---
    unsigned rate() const { return soundControl_ >> kRateShift & 7; }
    Tick frameTicks() const { return audioClock_ * kFrameCycles[rate()]; }
    bool soundRunning() const { return channel_[kAudioOut].sends(); }
    unsigned long long framesPlayed() const { return framesPlayed_; }
    uint32_t soundControl() const { return soundControl_; }

    std::string describe() const {
        char line[200];
        std::snprintf(line, sizeof line, "%s: base $%08X, events $%08X, mask $%08X, levels $%08X, sound $%05X",
                      name_.c_str(), unsigned(base()), unsigned(events_), unsigned(mask_), unsigned(levels()), unsigned(soundControl_));
        std::string s = line;
        for (const DbdmaChannel& c : channel_) {
            if (!c.commands() && !c.status()) continue;
            std::snprintf(line, sizeof line, "\n    %s: status $%04X, command $%08X, %u left, %llu commands",
                          c.name().c_str(), c.status(), unsigned(c.commandPointer()), c.left(), c.commands());
            s += line;
        }
        return s + describeOther();
    }

protected:
    // --- a later chip's registers below the channels ---
    virtual uint32_t readOther(uint32_t) const { return 0; }
    virtual std::string describeOther() const { return {}; }
    // lanes: the bytes written, in place; false where nothing takes it
    virtual bool writeOther(uint32_t, uint32_t, uint32_t) { return false; }
    // --- a later chip's second interrupt set: whether it took a channel's, has one enabled, is cleared ---
    virtual bool otherChannelInterrupt(unsigned) { return false; }
    virtual bool otherInterrupts() const { return false; }
    virtual void allEventsCleared() {}
    void updateCpu() {
        const bool now = (events_ & mask_ & ~kBothEdges) != 0 || otherInterrupts();
        if (now == cpu_) return;
        cpu_ = now;
        if (cpuInterrupt_) cpuInterrupt_(now);
    }

private:
    struct Seat {
        Device* device = nullptr;
        uint32_t stride = 16, mask = 0;
        unsigned bytes = 1;
        uint32_t first = 0;
    };
    // the ide channels' bits are 2 and 3 (Heathrow ERS 7.2.1)
    static constexpr unsigned interruptBit(unsigned channel) { return channel >= kIde0 ? channel - kIde0 + 2 : channel; }
    // the channel a register belongs to, or kChannels
    unsigned channelAt(uint32_t reg) const {
        const uint32_t n = (reg - kChannelBase) / kChannelStride;
        return reg >= kChannelBase && n < kChannels && (kind_.channels >> n & 1u) ? unsigned(n) : unsigned(kChannels);
    }

    void notBuilt(const std::string& what) {
        if (notBuilt_) notBuilt_(what);
    }
    void channelInterrupt(unsigned i) {
        if (otherChannelInterrupt(i)) {
            updateCpu();
            return;
        }
        channelLevels_ |= 1u << interruptBit(i);
        events_ |= 1u << interruptBit(i);
        updateCpu();
    }

    uint32_t readUnit(uint32_t reg) const {
        if (const unsigned n = channelAt(reg); n < kChannels) return channel_[n].readRegister(reg % kChannelStride);
        switch (reg) {
            case kInterruptEvents: return events_ & mask_ & ~kBothEdges;
            case kInterruptMask: return mask_;
            case kInterruptLevels: return levels();
            default: return readOther(reg);
        }
    }
    void writeUnit(uint32_t reg, uint32_t v) {
        if (const unsigned n = channelAt(reg); n < kChannels) {
            channel_[n].writeRegister(reg % kChannelStride, v);
            return;
        }
        if (reg == kInterruptMask) {
            mask_ = v;
        } else if (reg == kInterruptClear) {
            if (mask_ & kBothEdges) {
                if (v & kBothEdges) {
                    events_ = 0;
                    allEventsCleared();
                }
                // a channel's condition ends here, an edge of its own (6.1)
                const uint32_t ended = channelLevels_ & v & channelBits_;
                channelLevels_ &= ~ended;
                events_ |= ended;
            } else {
                events_ &= ~v;
                channelLevels_ &= ~v;
            }
        }
        updateCpu();
    }

    // a channel's cycle: this chip's own registers, or the rest of the bus
    bool master(uint32_t a, unsigned n, uint8_t* p, bool write) {
        if (!(configuration_.get(kCommandStatus) & kCommandMaster)) return false;
        if (a - base() >= kind_.bytes) return memory_(a, n, p, write);
        PciCycle c;
        c.write = write;
        c.address = a;
        c.size = n;
        if (write)
            for (unsigned i = 0; i < n; ++i) c.data |= uint32_t(p[i]) << (8 * i);
        if (!pciAccess(c)) return false;
        if (!write)
            for (unsigned i = 0; i < n; ++i) p[i] = uint8_t(c.data >> (8 * i));
        return true;
    }

    // --- the device windows ---
    void device(PciCycle& c, uint32_t offset) {
        const unsigned w = (offset - kDeviceBase) / kDeviceStride;
        const uint32_t in = offset % kDeviceStride;
        if (w == kAudioWindow) {
            audio(c, in);
            return;
        }
        const Seat& s = window_[w];
        c.steady = false;
        const uint32_t reg = in + s.first;
        const uint32_t lane = reg % s.stride;
        // unmapped registers read zero, writes are ignored (3.1)
        if (!s.device || lane >= s.bytes) {
            c.data = 0;
            return;
        }
        BusCycle b;
        b.address = c.address;
        b.size = std::min(c.size, s.bytes - lane);
        b.kind = c.write ? AccessKind::Write : AccessKind::Read;
        b.data = c.write ? BusData(b.size == 1 ? c.data & 0xFF : b.size == 2 ? c.data & 0xFFFF : c.data) : 0;
        s.device->access(b, (reg & s.mask) + lane);
        if (!c.write) {
            c.data = uint32_t(b.data);
            c.steady = b.steady;
        }
    }

    // --- the audio module ---
    void audio(PciCycle& c, uint32_t in) {
        const unsigned shift = 8 * (in & 3);
        const uint32_t reg = in & ~3u;
        if (!c.write) {
            uint32_t v = 0;
            if (reg == kSoundControl) v = soundControl_;
            else if (reg == kCodecControl) v = codecControl_ | (scheduler_->now() < codecSentAt_ ? kCodecBusy : 0);
            else if (reg == kCodecStatus) v = codec_.status ? codec_.status() : 0;
            else if (reg == kClipCount) std::swap(v, clips_);
            else if (reg == kByteSwap) v = swap_;
            c.data = v >> shift;
            if (c.size < 4) c.data &= (1u << (8 * c.size)) - 1;
            return;
        }
        if (c.size != 4) {
            notBuilt(name_ + ": part of an audio register written");
            return;
        }
        if (reg == kSoundControl) {
            const uint32_t flags = kSoundError | kPortChange;
            soundControl_ = (c.data & kSoundWritable & ~flags) | (soundControl_ & flags & ~c.data);
            updateAudioInterrupt();
            startFrames();
        } else if (reg == kCodecControl) {
            codecControl_ = c.data & kCodecControlBits;
            // out in the next whole frame's auxiliary cells, then done
            codecSentAt_ = (scheduler_->now() / frameTicks() + 2) * frameTicks();
            // the first sub-frame is the only codec's
            if ((codecControl_ >> 22 & 3) == 0 && codec_.control)
                codec_.control(codecControl_ >> 12 & 0x3FF, codecControl_ & 0xFFF);
        } else if (reg == kByteSwap) {
            swap_ = c.data & 1;
        }
    }
    void updateAudioInterrupt() {
        setSource(kAudioInterrupt, ((soundControl_ & kSoundError) && (soundControl_ & kErrorInterrupt)) ||
                                       ((soundControl_ & kPortChange) && (soundControl_ & kPortInterrupt)));
    }
public:
    // the codec's input port pins moved
    void inputPortChanged() {
        soundControl_ |= kPortChange;
        updateAudioInterrupt();
    }
private:
    // a frame at each serial frame's end while a channel has one to move
    bool framesWanted() const { return channel_[kAudioOut].sends() || channel_[kAudioIn].receives(); }
    void startFrames() {
        if (frameEvent_ || !framesWanted()) return;
        const Tick period = frameTicks();
        frameEvent_ = scheduler_->schedule((scheduler_->now() / period + 1) * period, [this, period] {
            frameEvent_ = 0;
            frame(period);
        }, "Grand Central audio frame");
    }
    void frame(Tick period) {
        const bool swapped = swap_ != 0;
        DbdmaChannel& out = channel_[kAudioOut];
        if (out.sends()) {
            uint8_t b[kFrameBytes];
            if (out.take(b, std::min(out.left(), kFrameBytes))) {
                ++framesPlayed_;
                // the first sub-frame's select bit. byte swap 0 plays big-endian samples
                // as they lie in memory: the rom's chime never sets it
                const uint32_t v = swapped ? uint32_t(b[1]) << 24 | uint32_t(b[0]) << 16 | uint32_t(b[3]) << 8 | b[2]
                                           : uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
                if ((soundControl_ >> 4 & 1) && codec_.play) codec_.play(v);
            }
        }
        DbdmaChannel& in = channel_[kAudioIn];
        if (in.receives()) {
            const Tick now = scheduler_->now();
            const uint32_t v = (soundControl_ & 1) && codec_.record ? codec_.record(now - period, now) : 0;
            uint8_t b[kFrameBytes] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
            if (swapped) {
                std::swap(b[0], b[1]);
                std::swap(b[2], b[3]);
            }
            in.put(b, std::min(in.left(), kFrameBytes));
        }
        startFrames();
    }

    std::string name_;
    const Kind kind_;
    uint32_t channelBits_ = 0;
    PciConfiguration configuration_;
    Scheduler* scheduler_ = nullptr;
    Memory memory_;
    std::function<void(const std::string&)> notBuilt_;
    std::function<void(bool)> cpuInterrupt_;
    std::function<void()> pump_[kChannels];
    Seat window_[kWindows];
    // implemented status bits and those software sets, by module (ch. 8-12)
    DbdmaChannel channel_[kChannels] = {
        {"SCSI DMA", 0x21, 0x01},        {"floppy DMA", 0x01, 0x01},      {"Ethernet transmit DMA", 0xA1, 0x01},
        {"Ethernet receive DMA", 0x41, 0x01}, {"SCC A transmit DMA", 0x21, 0x01}, {"SCC A receive DMA", 0x01, 0x01},
        {"SCC B transmit DMA", 0x21, 0x01}, {"SCC B receive DMA", 0x01, 0x01}, {"audio out DMA", 0x01, 0x01},
        {"audio in DMA", 0x01, 0x01},    {"SCSI 1 DMA", 0xE1, 0x01},
        {"IDE DMA", 0x21, 0x01},         {"IDE 1 DMA", 0x21, 0x01},
    };
    uint32_t events_ = 0, mask_ = 0, sources_ = 0, channelLevels_ = 0;
    bool cpu_ = false;
    Codec codec_;
    Tick audioClock_ = 1, codecSentAt_ = 0;
    uint32_t soundControl_ = kFirstSubFrames, codecControl_ = 0, swap_ = 0, clips_ = 0;
    Scheduler::Handle frameEvent_ = 0;
    unsigned long long framesPlayed_ = 0;
};

}  // namespace happymac
