// pci_io_board.hpp - what the pci power macintoshes share: the bridge, grand central or o'hare, and what is behind them
// references: Power Macintosh 7200 schematic 820-0583; Power Macintosh 9500 Developer Note;
//             TNT Bandit ASIC ERS 1.0; Grand Central ERS 1.02 ("ERS")

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "happymac/devices/controllers/grand_central.hpp"
#include "happymac/devices/expansion/bandit.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/floppy/swim3.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/machines/powermac/power_mac_board.hpp"

namespace happymac {

// the pci bridge with grand central (Io, or its successor), an scc, swim iii, awacs and cuda.
// a board adds its scsi, network and nvram; a machine its memory controller, video and slots
template <class Cpu, class Io, class Bridge = Bandit>
class PciIoBoard : public PowerMacBoardOn<Cpu> {
    using Board = PowerMacBoardOn<Cpu>;

public:
    using Board::soundInputPlugged;
    using Board::stopped;
    static constexpr uint32_t kRomBase = 0xFFC00000, kRomBytes = 4u << 20;
    // the codec's clock, half the 45.1584 MHz (sheet 14)
    static constexpr Hertz kAudioClock = 22'579'200;
    static constexpr double kPciClockHz = 100e6 / 3;

    // --- nvram: 8 KB ---
    static constexpr unsigned kNvramBytes = 8192;
    // the 256 bytes of parameter ram in it (the 7200 rom's routines at $FFF0_35B8)
    static constexpr unsigned kNvramParameterRam = 0x1300;

    PciIoBoard(const char* name, RomImage rom, std::vector<uint8_t> cudaRom, Hertz cpuClock, const char* watchdog,
               const char* bridge = "Bandit", const Bandit::Kind& bridgeKind = {})
        requires std::is_same_v<Bridge, Bandit>
        : Board(name, std::move(rom), std::move(cudaRom), cpuClock),
          bandit_(bridge, 1, bridgeKind),
          watchdog_(machine_, 0, watchdog) {}
    PciIoBoard(const char* name, RomImage rom, std::vector<uint8_t> cudaRom, Hertz cpuClock, const char* watchdog)
        requires(!std::is_same_v<Bridge, Bandit>)
        : Board(name, std::move(rom), std::move(cudaRom), cpuClock), watchdog_(machine_, 0, watchdog) {}

    Bridge& bandit() { return bandit_; }
    Io& grandCentral() { return grandCentral_; }
    Scc& scc() { return scc_; }
    ScsiBus& scsiBus() { return scsiBus_; }
    Swim3& swim3() { return swim3_; }
    FloppyDrive& floppyDrive() { return floppy_; }

protected:
    using Board::machine_; using Board::rom_; using Board::romDevice_; using Board::cpu_; using Board::cpuClock_;
    using Board::via1_; using Board::awacs_; using Board::ethernetProm_; using Board::heldUntil_;
    using Board::instructionTicks_; using Board::idleTicks_; using Board::stop;
    using Board::batchSync; using Board::timeTransfer; using Board::romReadPage; using Board::chooseTranslation;
    using Board::wireCuda; using Board::wireVia1ToCuda; using Board::speakerFrame;
    using Board::kIoClock; using Board::kSccClock; using Board::kSccRtxcClock; using Board::kEthernetClock;
    using Board::kViaClock; using Board::kCudaClock; using Board::kAwacsInputPins; using Board::kCudaPa4;
    using Board::kTreq; using Board::kByteAck; using Board::kTip;
    using typename Board::AddressErrorTimeout;
    using typename Board::NotBuilt;
    using typename Board::Transfer;

    // --- what the machine provides ---
    virtual Tick busTicks() = 0;
    // n bytes of ram in one piece, or null, and what moves when its map does
    virtual uint8_t* dramBytes(uint32_t a, unsigned n) = 0;
    // what the bridge turns over in a byte's address on a master's cycle
    virtual uint32_t masterByteFlip() const { return 0; }
    virtual const uint32_t& dramChanges() = 0;
    // the i/o controller moved bytes: a part's dma is the machine's to run
    virtual void pumpParts() {}
    // bus clocks a part behind the i/o controller adds to a cycle
    virtual unsigned partWaitStates(const BusCycle&) { return 0; }
    // the i/o controller took or changed memory: a board cache's look
    virtual void otherMaster(uint32_t, unsigned /*bytes*/, bool /*write*/) {}
    // the bus cycles that take the same time whenever they come
    virtual PpcProcessor::SteadyTransfers* steadyTransfers() { return nullptr; }
    // the bridge a processor address goes to, or null
    virtual Bridge* bridgeFor(uint32_t a) { return bandit_.claims(a) ? &bandit_ : nullptr; }


    // the bridges, grand central and what is behind it
    void resetIo() {
        bandit_.clearRegisters();
        grandCentral_.reset();
        for (Device* d : {static_cast<Device*>(&via1_), static_cast<Device*>(&scc_), static_cast<Device*>(&swim3_)}) {
            d->reset(true);
            d->reset(false);
        }
        awacs_.clearRegisters();
        for (Scc::Channel c : {Scc::kChannelA, Scc::kChannelB}) startAbortDetector(c, false);
        watchdog_.timing = false;
    }

    Tick pciTicks(unsigned clocks) { return Tick(double(machine_.clock().masterRate()) * clocks / pciClockHz()); }
    virtual double pciClockHz() const { return kPciClockHz; }
    Tick soundFrameTicks() override { return grandCentral_.frameTicks(); }
    bool soundRunning() override { return grandCentral_.soundRunning(); }
    void nmiChanged(bool high) override { grandCentral_.setExternal(kCudaNmiLine, !high); }
    uint8_t cudaBoardPins(unsigned port, uint8_t level) const override {
        // WakeUp has no source with the machine on (sheet 22)
        return port == 0 ? uint8_t(level & ~(1u << kCudaPa4)) : level;
    }

    // --- grand central's external interrupts (sheet 16) ---
    static constexpr unsigned kCudaNmiLine = 0;
    static constexpr unsigned kDmaCommandPciClocks = 12;

    // timeout: the bus's own, in its clocks, where nothing answers
    void configureClocks(unsigned timeout, std::initializer_list<Hertz> more = {}) {
        for (Hertz hz : {cpuClock_, kIoClock, Hertz(kCudaClock), kAudioClock, kSccRtxcClock}) machine_.clock().addDomain(hz);
        for (Hertz hz : more) machine_.clock().addDomain(hz);
        const Tick rate = machine_.clock().masterRate();
        scsiBus_.useScheduler(machine_.scheduler(), Tick(double(rate) * double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(busTicks());
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(rate / 100);  // 10 ms
        watchdog_.limit = Tick(timeout) * busTicks();
        instructionTicks_ = std::max<Tick>(1, machine_.clock().ticksPerCycle(cpuClock_));
        // a via access waits for and takes a whole phase 2 (R6522 datasheet)
        machine_.setWaitStatesWhereTheyFall(true);
        machine_.setDirectMemory(true);
        machine_.setWaitStates([this](const BusCycle& c) {
            constexpr uint32_t kViaOffset = GrandCentral::kDeviceBase + GrandCentral::kViaWindow * GrandCentral::kDeviceStride;
            if (uint32_t(c.address) - (grandCentral_.base() + kViaOffset) >= 2 * GrandCentral::kDeviceStride) return partWaitStates(c);
            const Tick phase2 = machine_.clock().ticksPerCycle(kViaClock), bus = busTicks();
            const Tick wait = phase2 - machine_.scheduler().now() % phase2 + phase2;
            return unsigned((wait + bus - 1) / bus);
        });
        idleTicks_ = rate / 1'000'000u;  // 1 us
    }

    void addRule(const char* name, Address significant, Address match, Address select, Device& device) {
        DecodeRule r;
        r.name = name;
        r.significant = significant;
        r.match = match;
        r.select = select;
        r.modes = MapMode::Any;
        r.device = &device;
        machine_.decoder().addRule(r);
    }
    void addRomRule() { addRule("ROM", ~Address(kRomBytes - 1) & 0xFFFFFFFF, kRomBase, kRomBytes - 1, romDevice_); }

    void configureIo() {
        Scheduler& s = machine_.scheduler();
        const auto unbuilt = [this](const std::string& what) { stop(what); };
        wireCuda();
        // --- pci ---
        bandit_.onNotBuilt(unbuilt);
        bandit_.bus().attach(grandCentral_, kGrandCentralIdsel);
        grandCentral_.onNotBuilt(unbuilt);
        grandCentral_.onCpuInterrupt([this](bool on) { cpu_.setExternalInterrupt(on); });
        grandCentral_.attach(s, pciTicks(kDmaCommandPciClocks), machine_.clock().ticksPerCycle(kAudioClock),
                             [this](uint32_t a, unsigned n, uint8_t* p, bool write) { return masterCycle(a, n, p, write); });
        using G = GrandCentral;
        grandCentral_.attachWindow(G::kSccCompatibleWindow, sccCompatible_, 0x2, 0xFFE);
        grandCentral_.attachWindow(G::kSccWindow, sccSpaced_, 0x10, 0xFF0);
        grandCentral_.attachWindow(G::kSwim3Window, swim3_, 0x10, 0xF0);
        grandCentral_.attachWindow(G::kViaWindow, via1_, 0x200, 0x1E00);
        grandCentral_.attachWindow(G::kViaWindow2, via1_, 0x200, 0x1E00, 1, GrandCentral::kDeviceStride);

        // --- via ---
        wireVia1ToCuda();
        // PA4 and PA6 let each scc wait/request onto PA7; idle pins read low (ERS ch. 7)
        for (unsigned bit = 0; bit < 8; ++bit) {
            Signal& a = machine_.addSignal("VIA PA" + std::to_string(bit), Combine::WiredOr, false);
            via1_.attachPortA(bit, a);
            portA_[bit] = &a;
            if (bit != kTreq && bit != kByteAck && bit != kTip)
                via1_.attachPortB(bit, machine_.addSignal("VIA PB" + std::to_string(bit), Combine::WiredOr, false));
        }
        waitDriver_ = portA_[7]->addDriver();
        for (Signal* line : {portA_[4], portA_[6], &sccReceiveRequestA_, &sccReceiveRequestB_})
            line->observe([this](bool) { followWaitRequests(); });
        followWaitRequests();
        via1_.interruptRequest().observe([this](bool on) { grandCentral_.setSource(G::kViaInterrupt, on); });

        // --- serial ---
        scc_.enableExtendedAddress();
        scc_.onNotBuilt(unbuilt);
        scc_.onMarking([this](Scc::Channel c, bool on) { watchForAbort(c, on); });
        scc_.onInterruptChange([this] {
            grandCentral_.setSource(G::kSccAInterrupt, scc_.channelInterruptPending(Scc::kChannelA));
            grandCentral_.setSource(G::kSccBInterrupt, scc_.channelInterruptPending(Scc::kChannelB));
        });
        scc_.attachTransmitRequest(Scc::kChannelA, sccTransmitRequestA_);
        scc_.attachWaitRequest(Scc::kChannelA, sccReceiveRequestA_);
        scc_.attachTransmitRequest(Scc::kChannelB, sccTransmitRequestB_);
        scc_.attachWaitRequest(Scc::kChannelB, sccReceiveRequestB_);
        for (const SccDma& d : sccDma_) {
            d.request->observe([this, &d](bool level) {
                if (!level && grandCentral_.channel(d.channel).active()) schedulePump();
            });
            grandCentral_.onTransfer(d.channel, [this] { schedulePump(); });
        }
        scc_.attachClock(s, machine_.clock(), double(kSccClock), double(kSccRtxcClock), double(kSccRtxcClock));

        // --- floppy ---
        swim3_.attachInterrupt(floppyInterrupt_);
        floppy_.setSelfRegulating(true);
        floppyInterrupt_.observe([this](bool on) { grandCentral_.setSource(G::kSwim3Interrupt, on); });
        swim3_.attachDma([this](uint8_t b) {
                             DbdmaChannel& c = grandCentral_.channel(G::kFloppy);
                             return c.receives() && c.put(&b, 1);
                         },
                         [this](uint8_t& b) {
                             DbdmaChannel& c = grandCentral_.channel(G::kFloppy);
                             return c.sends() && c.take(&b, 1);
                         });

        // --- sound ---
        awacs_.setInputPins(kAwacsInputPins | (this->powerBookPower() ? Board::kAwacsNoHeadphones : 0));
        awacs_.attachFrameClock(s, [this] { return grandCentral_.frameTicks(); });
        GrandCentral::Codec codec;
        codec.control = [this](unsigned address, unsigned data) { awacs_.sendWord(address, data); };
        codec.status = [this] { return awacs_.statusWord(); };
        codec.play = [this](uint32_t frame) { speakerFrame(frame); };
        codec.record = [this](Tick from, Tick to) {
            const Awacs::Frame f = awacs_.adcFrame(from, to);
            return uint32_t(uint16_t(f.left)) << 16 | uint16_t(f.right);
        };
        grandCentral_.attachCodec(std::move(codec));
    }

    void attachProcessor() {
        PpcProcessor::Bus bus;
        const auto good = [](Termination t) { return t != Termination::Berr && t != Termination::TransferError; };
        bus.read = [this, good](uint32_t a, unsigned bytes, uint64_t& v) {
            Termination how = Termination::Dtack;
            v = machine_.read(a, bytes, &how);
            return good(how);
        };
        bus.write = [this, good](uint32_t a, unsigned bytes, uint64_t v) {
            return good(machine_.write(a, bytes, BusData(v)));
        };
        bus.readPage = [this](uint32_t page) { return romReadPage(page, kRomBase); };
        bus.readBlock = [this](uint32_t base) -> const uint8_t* {
            return machine_.observed() || machine_.decoder().overlayExitArmed() ? nullptr : dramBytes(base, 32);
        };
        bus.snoopMemory = [this](uint32_t a, unsigned n) { return dramBytes(a, n); };
        bus.generation = &machine_.decoder().generation();
        bus.memoryGeneration = &dramChanges();
        bus.steady = steadyTransfers();
        this->unseenOn(bus);
        bus.begin = [this](Transfer t, uint32_t a) { timeTransfer(t, a, true); };
        bus.end = [this](Transfer t, uint32_t a) { timeTransfer(t, a, false); };
        bus.sync = [this] { batchSync(); };
        // nothing takes an extended transfer: the watchdog ends it
        bus.extendedTransfer = [this](uint32_t, uint32_t, unsigned) {
            Scheduler& s = machine_.scheduler();
            s.runUntil(s.now() + watchdog_.limit);
            heldUntil_ = s.now();
            return false;
        };
        cpu_.attachBus(bus);
        chooseTranslation();
    }

    // --- grand central as bus master: memory, snooped by the processor ---
    bool masterCycle(uint32_t a, unsigned n, uint8_t* data, bool write) {
        while (n) {
            const unsigned piece = std::min(n, 32 - (a & 31));
            const uint32_t flip = masterByteFlip();
            // the memory controller answers a master in rom too: the chime's program is there. a write,
            // the program's status, is acknowledged and changes nothing (ERS 2.6)
            if (a >= kRomBase) {
                for (unsigned i = 0; i < piece && !write; ++i) data[i] = rom_.bytes()[((a + i) ^ flip) - kRomBase];
                a += piece;
                data += piece;
                n -= piece;
                continue;
            }
            // turned over, the bytes stay in their double words
            uint8_t* m = flip ? dramBytes(a & ~31u, 32) : dramBytes(a, piece);
            if (!m) {
                char what[80];
                std::snprintf(what, sizeof what, "DMA %s $%08X, outside RAM,", write ? "to" : "from", unsigned(a));
                stop(what);
                return false;
            }
            if (flip) cpu_.snoop(a & ~31u, 32, write);
            else cpu_.snoop(a, piece, write);
            otherMaster(a, piece, write);
            if (flip) {
                for (unsigned i = 0; i < piece; ++i) {
                    uint8_t& b = m[((a + i) ^ flip) & 31];
                    if (write) b = data[i];
                    else data[i] = b;
                }
            } else if (write) std::copy_n(data, piece, m);
            else std::copy_n(m, piece, data);
            a += piece;
            data += piece;
            n -= piece;
        }
        return true;
    }

    // --- the channels' devices ---
    static constexpr uint8_t kDeviceStatus = 1u << 5;
    struct SccDma {
        GrandCentral::Channel channel;
        Signal* request;
        uint32_t data;  // the chip's data register
        bool transmits;
    };
    bool pumpScheduled_ = false;
    // a request is answered as its own event, never inside a bus's settling
    void schedulePump() {
        if (pumpScheduled_) return;
        pumpScheduled_ = true;
        machine_.scheduler().scheduleAfter(0, [this] {
            pumpScheduled_ = false;
            pumpParts();
            for (const SccDma& d : sccDma_) pumpScc(d);
        }, "Grand Central DMA");
    }
    void pumpScc(const SccDma& d) {
        DbdmaChannel& c = grandCentral_.channel(d.channel);
        while ((d.transmits ? c.sends() : c.receives()) && !d.request->level() && !stopped()) {
            uint8_t b = 0;
            if (d.transmits && !c.take(&b, 1)) return;
            BusCycle cycle;
            cycle.size = 1;
            cycle.kind = d.transmits ? AccessKind::Write : AccessKind::Read;
            cycle.data = b;
            scc_.access(cycle, d.data);
            b = uint8_t(cycle.data);
            if (!d.transmits && !c.put(&b, 1)) return;
        }
    }
    // --- localtalk's abort detectors: 16 1s in a row on TxD while started (ERS 9.3) ---
    static constexpr unsigned kAbortOnes = 16;
    struct AbortDetector {
        bool started = false, detected = false;
        uint64_t generation = 0;
    };
    AbortDetector abortDetectors_[2];
    void startAbortDetector(Scc::Channel c, bool on) {
        AbortDetector& d = abortDetectors_[c];
        if (on == d.started) return;
        d.started = on;
        if (!on) setAbortDetected(c, false);
        watchForAbort(c, scc_.marking(c));
    }
    void watchForAbort(Scc::Channel c, bool marking) {
        AbortDetector& d = abortDetectors_[c];
        const uint64_t g = ++d.generation;
        const Tick bit = scc_.transmitBitTicks(c);
        if (!marking || !d.started || d.detected || bit == 0) return;
        machine_.scheduler().scheduleAfter(kAbortOnes * bit, [this, c, g] {
            if (g == abortDetectors_[c].generation) setAbortDetected(c, true);
        }, "LocalTalk abort");
    }
    // it also ends RTS*, which reaches no other part here
    void setAbortDetected(Scc::Channel c, bool on) {
        abortDetectors_[c].detected = on;
        grandCentral_.channel(c == Scc::kChannelA ? GrandCentral::kSccATransmit : GrandCentral::kSccBTransmit)
            .setStatusBits(1u << 5, on);
    }
    // PA7 low while an enabled wait/request is (ERS ch. 7)
    void followWaitRequests() {
        const bool waiting = (portA_[4]->level() && !sccReceiveRequestA_.level()) ||
                             (portA_[6]->level() && !sccReceiveRequestB_.level());
        portA_[7]->drive(waitDriver_, !waiting);
    }

    // --- small parts ---
    // everything the memory controller leaves: a bandit's, or its watchdog's TEA*
    struct Elsewhere : Device {
        PciIoBoard& mac;
        std::string name_ = "PCI";
        explicit Elsewhere(PciIoBoard& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (Bridge* b = mac.bridgeFor(uint32_t(a))) b->access(c, a);
            else mac.watchdog_.access(c, a);
        }
    };
    // the scc's two register spacings and the localtalk logic's registers (ERS 9.2, 9.3)
    struct SccWindow : Device {
        PciIoBoard& mac;
        bool spaced;
        std::string name_ = "SCC (Grand Central)";
        SccWindow(PciIoBoard& m, bool s) : mac(m), spaced(s) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        static constexpr uint32_t kRecovery = 0x80, kStartA = 0x90, kStartB = 0xA0, kDetect = 0xB0;
        void access(BusCycle& c, Address a) override {
            const uint32_t reg = uint32_t(a);
            const bool write = c.kind == AccessKind::Write;
            if (reg < kRecovery) {
                // spaced: b command, b data, a command, a data; then b and a enhanced
                static constexpr uint8_t kChip[] = {0x0, 0x4, 0x2, 0x6, 0x8, 0xA};
                const unsigned index = reg >> 4;
                if (!spaced || index < std::size(kChip)) {
                    mac.scc_.access(c, spaced ? kChip[index] : reg);
                    return;
                }
            }
            uint8_t v = 0;
            if (reg == kRecovery) {
                if (write) mac.sccRecovery_ = uint8_t(c.data);
                v = mac.sccRecovery_;
            } else if (reg == kStartA || reg == kStartB) {
                const Scc::Channel channel = reg == kStartA ? Scc::kChannelA : Scc::kChannelB;
                if (write) mac.startAbortDetector(channel, c.data & 1);
                v = mac.abortDetectors_[channel].started;
            } else if (reg == kDetect) {
                v = uint8_t(mac.abortDetectors_[Scc::kChannelB].detected |
                            mac.abortDetectors_[Scc::kChannelA].detected << 1);
            }
            if (write) c.completeWrite();
            else c.completeRead(v);
        }
    };
    static constexpr unsigned kGrandCentralIdsel = 16;  // AD16 (sheet 16)

    Bridge bandit_;    // or its successor
    Io grandCentral_;  // or o'hare, its successor
    AddressErrorTimeout watchdog_;
    Elsewhere elsewhere_{*this};

    Scc scc_{"SCC (Curio)", 1u};
    SccWindow sccCompatible_{*this, false}, sccSpaced_{*this, true};
    uint8_t sccRecovery_ = 0;
    ScsiBus scsiBus_;
    // one superdrive on the one enable
    FloppyDrive floppy_{"internal floppy drive", true, true, true};
    FloppyDrive noSecondFloppy_{"no second floppy drive", false, true};
    Swim3 swim3_{"SWIM III", machine_, 4, floppy_, noSecondFloppy_, [this](const std::string& what) { stop(what); }};

    Signal* portA_[8] = {};
    int waitDriver_ = 0;
    Signal& floppyInterrupt_ = machine_.addSignal("SWIM III interrupt", Combine::WiredOr);
    Signal& sccTransmitRequestA_ = machine_.addSignal("SCC REQA*", Combine::Exclusive, true);
    Signal& sccTransmitRequestB_ = machine_.addSignal("SCC REQB*", Combine::Exclusive, true);
    Signal& sccReceiveRequestA_ = machine_.addSignal("SCC W/REQA*", Combine::WiredAnd, true);
    Signal& sccReceiveRequestB_ = machine_.addSignal("SCC W/REQB*", Combine::WiredAnd, true);
    static constexpr uint32_t kSccBData = 0x4, kSccAData = 0x6;  // HardwareEqu.a
    const SccDma sccDma_[4] = {{GrandCentral::kSccATransmit, &sccTransmitRequestA_, kSccAData, true},
                               {GrandCentral::kSccAReceive, &sccReceiveRequestA_, kSccAData, false},
                               {GrandCentral::kSccBTransmit, &sccTransmitRequestB_, kSccBData, true},
                               {GrandCentral::kSccBReceive, &sccReceiveRequestB_, kSccBData, false}};
};

}  // namespace happymac
