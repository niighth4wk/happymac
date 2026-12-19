// macintosh_iifx.hpp - the macintosh iifx, march 1990
// references: Guide to the Macintosh Family Hardware 2e ch. 3-5, 8, 9, figures 3-9, 9-14, tables 4-7, 4-8, 5-3; the machine's ROM and board trace

#pragma once

#include <array>
#include <functional>
#include <memory>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/controllers/fmc.hpp"
#include "happymac/devices/controllers/iop.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/controllers/oss.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_dma.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/video/toby_frame_buffer.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// a 40 MHz 68030; iops, scsi dma, oss and fmc derived from the rom
// unmodelled selects: acknowledged in figure 3-9's DSACK ranges, else /BERR
class MacintoshIIfx {
public:
    static constexpr Hertz kCpuClock = 40'000'000;       // GMFH table 5-3
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;  // GMFH ch.4, 783.36 kHz
    static constexpr size_t kRomSize = 512u * 1024u;
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;
    // the $40000 block repeats: A25-A18 do not select (figure 3-9)
    static constexpr Address kIoSelect = 0xFC03E000;
    static constexpr Address kVia1Base = 0x50000000;
    static constexpr Address kAscBase = 0x50010000;
    static constexpr Address kOssBase = 0x5001A000;      // "OSS local I/O"
    static constexpr Address kSccIopBase = 0x50004000;   // "IOP (SCC)"
    // the scc's data registers as its iop addresses them
    static constexpr unsigned kSccDataB = 2;
    static constexpr unsigned kSccDataA = 3;
    static constexpr Address kScsiDmaBase = 0x50008000;  // "SCSI DMA"
    static constexpr Address kSwimIopBase = 0x50012000;  // "IOP (SWIM)"
    static constexpr Address kFmcBase = 0x5001C000;      // "Expansion 0"
    // six nubus slots, $9-$E (GMFH ch. 3)
    static constexpr unsigned kFirstSlot = 0x9;
    static constexpr unsigned kRtcData = 0, kRtcClk = 1, kRtcEnb = 2;  // VIA1 port B
    static constexpr unsigned kNuBusSlots = 6;

    // an instrument: an access to an unmodelled select
    using IoHook = std::function<void(Address, AccessKind, uint32_t, bool)>;
    void onIoAccess(IoHook hook) {
        unmodelled_.hook = hook;
        oss_.onUnknownAccess([hook](Address a, AccessKind k, uint32_t v) {
            if (hook) hook(kOssBase + a, k, v, true);
        });
        scsiDma_.onUnknownAccess([hook](Address a, AccessKind k, uint32_t v) {
            if (hook) hook(kScsiDmaBase + a, k, v, true);
        });
        for (auto* iop : {&sccIop_, &swimIop_}) {
            const Address base = iop == &sccIop_ ? kSccIopBase : kSwimIopBase;
            iop->onUnknownAccess([hook, base](bool iopSide, uint16_t r, AccessKind k, uint8_t v) {
                // iop-side registers reported $30000 up
                if (hook) hook(iopSide ? base + 0x30000 + r : base + r, k, v, true);
            });
        }
    }

    // card: a toby frame buffer's declaration rom for cardSlot
    explicit MacintoshIIfx(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u,
                           std::vector<uint8_t> card = {}, unsigned cardSlot = 0x9)
        : rom_(std::move(rom)),
          card_(card.empty() ? nullptr
                             : new TobyFrameBuffer("slot card", cardSlot, std::move(card))),
          machine_("Macintosh IIfx", AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          fpu_(Mc68881::Variant::Mc68882),
          cpu_(machine_, M68000::Model::Mc68030) {
        cpu_.attachFloatingPoint(fpu_);
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kSystemClock);
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        splitRam(ramBytes);
        configureDecoder();
        configureWaitStates();
        scsi_.attachInterrupt(scsiChipIrq_);
        // handshake cycles hold the cpu until DRQ
        scsi_.setPseudoDmaHoldoff(true);
        scsiDma_.attachChipInterrupt(scsiChipIrq_);
        scsiBus_.useScheduler(machine_.scheduler(),
                              Tick(double(machine_.clock().masterRate()) *
                                   double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        // VIA1 port A: only the id lines; the iifx's 1, 1, 0, 1 (tables 4-7, 4-8)
        via1_.attachPortA(6, cpuId3Line_);
        via1_.attachPortA(4, cpuId2Line_);
        via1_.attachPortA(2, cpuId1Line_);
        via1_.attachPortA(1, cpuId0Line_);
        // VIA1 port B: the rtc, as the rest of the family (GMFH ch. 4)
        via1_.attachPortB(kRtcData, rtcDataLine_);
        via1_.attachPortB(kRtcClk, rtcClockLine_);
        via1_.attachPortB(kRtcEnb, rtcEnableLine_);
        via1_.attachCa2(oneSecondLine_);
        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachData(rtcDataLine_);
        rtc_.attachOneSecond(oneSecondLine_);
        // adb through the swim iop (GMFH ch. 8)
        swimIop_.attachAdb(adbLine_);
        // the swim behind its iop at $F040-$F04F; SEL through HDSEL
        swimIop_.attachDevice(&swim_);
        // the scc behind its iop: A0 A/B, A1 D/C (board trace sheet 3)
        sccIop_.attachDevice(&scc_);
        // the scc's /INT goes only to its iop, pin 62 (schematic page 3)
        scc_.attachInterrupt(sccInterruptLine_);
        sccIop_.attachDeviceInterrupt(sccInterruptLine_);
        // both /W/REQ lines to the scc iop; channel 2 transmits on B
        sccIop_.attachDmaChannel(0, [this] { return scc_.dmaRequest(Scc::kChannelA); },
                                 kSccDataA, kSccDataA);
        sccIop_.attachDmaChannel(1, [this] { return scc_.dmaRequest(Scc::kChannelB); },
                                 kSccDataB, kSccDataB);
        // the scc iop's $F030 picks pclk and each /RTxC
        scc_.attachClock(machine_.scheduler(), machine_.clock(), kSccPclk39,
                         kSccRtxc, kSccRtxc);
        sccIop_.onControl([this](uint8_t v) { chooseSccClocks(v); });
        swimIop_.attachDmaRequest([this] { return swim_.dmaRequest(); });
        swim_.selFromHdsel(true);
        for (FloppyDrive* drive : {&internalDrive_, &externalDrive_})
            drive->setSelfRegulating(true);
        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);
        // the oss controls all interrupts (GMFH ch. 3)
        asc_.attachInterrupt(ascInterruptLine_);
        oss_.attachSource(Oss::kSourceSwimIop, swimIop_.hostInterrupt(), true);
        oss_.attachSource(Oss::kSourceSccIop, sccIop_.hostInterrupt(), true);
        oss_.attachSource(Oss::kSourceSound, ascInterruptLine_, false);  // /ASCIRQ
        oss_.attachSource(Oss::kSourceScsi, scsiDma_.interruptRequest(), true);
        oss_.attachSource(Oss::kSourceVia1, via1_.interruptRequest(), true);
        // the oss asserts /POWEROFF; off 2 ms later (GMFH ch. 9)
        oss_.attachPowerOff(powerOffLine_);
        supply_.attachPowerOff(powerOffLine_);
        // the sound jack's switch reaches the oss (GMFH ch. 13)
        oss_.attachSoundJack(soundJackLine_);
        oss_.onInterruptLevel([this](unsigned level) { cpu_.setInterruptLevel(level); });
        // the power-up map is the oss's MAP1 (apple's StartMgr cache test)
        oss_.onOverlay([this](bool on) {
            machine_.decoder().setMode(on ? MapMode::Overlay : MapMode::Normal);
        });
        // the oss records the slots' /NMRQ; sources 0-5 are $9-$E
        for (unsigned i = 0; i < kNuBusSlots; ++i)
            oss_.attachSource(i, *slotLines_[i], false);
        if (card_) {
            card_->attachClock(machine_);
            card_->attachInterrupt(*slotLines_[card_->slot() - kFirstSlot]);
        }
    }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    // bank A, low physical memory
    Ram& ram() { return *bankA_; }
    Ram* bankB() { return bankB_.get(); }
    Via& via() { return via1_; }
    Oss& oss() { return oss_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack: its switch pulls the line low (GMFH ch. 13)
    void plugHeadphones(bool plugged) {
        if (soundJackDriver_ < 0) soundJackDriver_ = soundJackLine_.addDriver();
        soundJackLine_.driveTristate(soundJackDriver_, false, plugged);
        asc_.setJackPlugged(plugged);
    }
    // whether the supply is on: off 2 ms after /POWEROFF
    bool supplyOn() const { return supply_.on(); }
    Iop& sccIop() { return sccIop_; }
    Scc& scc() { return scc_; }
    Iop& swimIop() { return swimIop_; }
    Fmc& fmc() { return fmc_; }
    RealTimeClock& clockChip() { return rtc_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    FloppyDrive* extraFloppyDrive(unsigned i) { return i == 0 ? &externalDrive_ : nullptr; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    const MachineProfile& profile() const { return profileFor(MachineKind::MacintoshIIfx); }
    // keys by transition code, as the other adb machines
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    AdbWire& adbWire() { return adbWire_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    ScsiBus& scsiBus() { return scsiBus_; }
    ScsiDma& scsiDma() { return scsiDma_; }

    // a via access averages 0.5 us, 20 clocks (GMFH ch. 4); cache hits
    // and buffered writes take the bare two clocks (GMFH ch. 5)
    static constexpr unsigned kViaAccessClocks = 20;
    static constexpr unsigned kBareCycleClocks = 2;
    void configureWaitStates() {
        machine_.setWaitStates([this](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            // ram and rom pass through the fmc's cache
            if ((a & 0xC0000000u) == 0u || block == kBlockRom)
                return cycle.kind == AccessKind::Read ? fmc_.readClocks(a, cycle.burstRequest) : 0u;
            if ((a & kIoSelect) == kVia1Base) return kViaAccessClocks - kBareCycleClocks;
            return 0u;
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void powerOn() {
        fmc_.invalidateCache();
        cards_.reset();
        via1_.reset(true); via1_.reset(false);
        asc_.reset();
        oss_.reset(true); oss_.reset(false);
        scsi_.reset(true); scsi_.reset(false);
        scsiDma_.reset(true); scsiDma_.reset(false);
        sccIop_.reset(true); sccIop_.reset(false);
        swimIop_.reset(true); swimIop_.reset(false);
        scc_.reset(true); scc_.reset(false);
        swim_.reset(true); swim_.reset(false);
        fpu_.reset();
        cpu_.reset();
        rtc_.start();
        tickVerticalBlank();
        if (card_) card_->start();
        cards_.start();
    }

    NuBusCard* card() { return card_.get(); }
    // fit cards in the other slots before power-on
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        if (card_) cards_.reserve(card_->slot());
        cards_.fit(machine_, fits, kFirstSlot, kNuBusSlots,
                   [this](unsigned i) -> Signal& { return *slotLines_[i]; });
    }
    NuBusCardSet& slotCards() { return cards_; }

private:
    // --- the scc's clocks (apple's SCCIOPSysEqu.aii) ---
    // $F030 bit 2: pclk "3.9 MHZ" or "7.8 MHZ", the 15.6672 MHz clock / 4 or / 2
    static constexpr double kSccPclk39 = 15'667'200.0 / 4.0;
    static constexpr double kSccPclk78 = 15'667'200.0 / 2.0;
    static constexpr uint8_t kSccPclk78Bit = 0x04;
    // bits 4-3 (a) and 6-5 (b): /RTxC from 3.6864 MHz, DPCLK, the DPLL
    // or the port's GPi
    static constexpr double kSccRtxc = 3'686'400.0;
    void chooseSccClocks(uint8_t control) {
        // only 3.6864 MHz has a rate: DPCLK's and the DPLL's are not
        // published, and nothing drives a port's GPi
        auto rtxc = [](unsigned field) { return field == 0u ? kSccRtxc : 0.0; };
        scc_.setClocks((control & kSccPclk78Bit) ? kSccPclk78 : kSccPclk39,
                       rtxc((control >> 3) & 3u), rtxc((control >> 5) & 3u));
    }

    // the oss ticks at 60.00 hz, not the 60.15 of a vbl (apple's
    // System patch for oss machines); 15.6672 MHz / 261,120
    static constexpr unsigned kVerticalBlankDivisor = 261'120u;
    void tickVerticalBlank() {
        const uint64_t gen = ++tickGeneration_;
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kSystemClock) * kVerticalBlankDivisor,
            [this, gen] {
                if (gen != tickGeneration_) return;
                oss_.tick();
                tickVerticalBlank();
            }, "60 Hz");
    }

    // figure 3-9's unmodelled selects
    struct Unmodelled : Device {
        std::string name_ = "unmodelled I/O";
        IoHook hook;
        const std::string& name() const override { return name_; }
        static bool acknowledged(Address a) {
            // figure 3-9's DSACK brackets within the $40000 image
            const Address o = a & 0x3FFFFu;
            return o < 0x04000u || (o >= 0x06000u && o < 0x08000u) ||
                   (o >= 0x0A000u && o < 0x12000u) ||
                   (o >= 0x14000u && o < 0x16000u) ||
                   (o >= 0x1A000u && o < 0x22000u);
        }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool ack = acknowledged(c.address);
            if (hook) hook(c.address, c.kind, uint32_t(c.data), ack);
            c.termination = ack ? Termination::Dtack : Termination::Berr;
        }
    };

    // two banks in their own 64 MB windows (the rom's table)
    // a bank is empty or four 1, 4 or 16 MB simms (GMFH ch. 5)
    void splitRam(size_t total) {
        const size_t mb = 1024u * 1024u;
        size_t a = 0, b = 0;
        for (size_t x : {size_t(4), size_t(16), size_t(64)})
            for (size_t y : {size_t(0), size_t(4), size_t(16), size_t(64)})
                if (a == 0 && y <= x && (x + y) * mb == total) { a = x; b = y; }
        if (a == 0) a = total / mb;
        bankA_ = std::make_unique<Ram>("RAM bank A", a * mb);
        if (b) bankB_ = std::make_unique<Ram>("RAM bank B", b * mb);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        DecodeRule overlay;
        overlay.name = "ROM (power-up map)";
        overlay.significant = 0xC0000000;
        overlay.match = 0;
        overlay.select = static_cast<Address>(kRomSize - 1);
        overlay.modes = MapMode::Overlay;
        overlay.device = &cachedRom_;
        d.addRule(overlay);
        DecodeRule rom;
        rom.name = "ROM";
        rom.significant = 0xF0000000;
        rom.match = kBlockRom;
        rom.select = static_cast<Address>(kRomSize - 1);
        rom.device = &cachedRom_;
        d.addRule(rom);
        // the fmc decodes both banks in the low 128 MB
        DecodeRule ram;
        ram.name = "RAM (FMC)";
        ram.significant = 0xF8000000;
        ram.match = 0x00000000;
        ram.select = 0x07FFFFFF;
        ram.modes = MapMode::Normal;
        ram.device = &cachedRam_;
        d.addRule(ram);
        // nubus standard slot space through the biu30; empty slots bus error
        if (card_) {
            DecodeRule slot;
            slot.name = "NuBus slot";
            slot.significant = 0xFF000000;
            slot.match = card_->slotBase();
            slot.select = 0x00FFFFFF;
            slot.modes = MapMode::Any;
            slot.device = card_.get();
            d.addRule(slot);
        }
        DecodeRule avec;
        avec.name = "autovector";
        avec.significant = 0xFFFFFFF0;
        avec.match = 0xFFFFFFF0;
        avec.select = 0xE;
        avec.device = &autovector_;
        avec.termination = Termination::Vpa;
        d.addRule(avec);
        auto io = [&](const char* name, Address base, Device* dev, Address select,
                      Termination how) {
            DecodeRule r;
            r.name = name;
            r.significant = kIoSelect;
            r.match = base;
            r.select = select;
            r.device = dev;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        io("Sound (ASC)", kAscBase, &asc_, 0x1FFF, Termination::Dtack);
        {
            DecodeRule r;
            r.name = "OSS";
            r.significant = kIoSelect;
            r.match = kOssBase;
            r.select = 0x1FFF;
            r.device = &oss_;
            d.addRule(r);
        }
        io("IOP (SCC)", kSccIopBase, &sccIop_, 0x1FFF, Termination::Dtack);
        {
            // the 53C80 cell is a byte port: longs split into four
            DecodeRule r;
            r.name = "SCSI DMA (53C80 cell)";
            r.significant = kIoSelect | 0x180u;
            r.match = kScsiDmaBase;
            r.select = 0x1FFF;
            r.device = &scsiDma_;
            r.portBytes = 1;
            d.addRule(r);
        }
        {
            DecodeRule r;
            r.name = "SCSI DMA";
            r.significant = kIoSelect;
            r.match = kScsiDmaBase;
            r.select = 0x1FFF;
            r.device = &scsiDma_;
            d.addRule(r);
        }
        io("IOP (SWIM)", kSwimIopBase, &swimIop_, 0x1FFF, Termination::Dtack);
        io("FMC", kFmcBase, &fmc_, 0x1FFF, Termination::Dtack);
        DecodeRule rest;
        rest.name = "unmodelled I/O";
        rest.significant = 0xFC000000;
        rest.match = kBlockIo;
        rest.select = 0;
        rest.device = &unmodelled_;
        d.addRule(rest);
    }

    RomImage rom_;
    std::unique_ptr<TobyFrameBuffer> card_;
    Machine machine_;
    // the cards in the slots card_ does not hold
    NuBusCardSet cards_;
    std::unique_ptr<Ram> bankA_;
    std::unique_ptr<Ram> bankB_;
    struct EmptyBank : Device {
        std::string n = "RAM bank B (no SIMMs)";
        const std::string& name() const override { return n; }
        void access(BusCycle& c, Address) override {
            if (c.kind != AccessKind::InterruptAck) c.termination = Termination::Dtack;
        }
    } emptyBank_;
    // the fmc's ram decode: each bank repeats in its range
    // an empty bank B is acknowledged; small bank A edges not derived
    struct RamDecode : Device {
        MacintoshIIfx& m;
        std::string n = "RAM (FMC)";
        explicit RamDecode(MacintoshIIfx& mac) : m(mac) {}
        const std::string& name() const override { return n; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            const Address boundary = m.fmc_.bankADecodedBytes();
            if (a < boundary) {
                m.bankA_->access(c, a % m.bankA_->size());
            } else if (m.bankB_) {
                m.bankB_->access(c, (a - boundary) % m.bankB_->size());
            } else {
                m.emptyBank_.access(c, 0);
            }
        }
    } ramDecode_{*this};
    Rom romDevice_;
    // ram and rom through the fmc's cache
    struct ThroughCache : Device {
        Fmc& fmc;
        Device& memory;
        ThroughCache(Fmc& f, Device& m) : fmc(f), memory(m) {}
        const std::string& name() const override { return memory.name(); }
        // a burst fill moves the cache's tags, so not memory; an instrument's
        // cycle asks no burst and leaves them as they are
        bool inspectable() const override { return memory.inspectable(); }  // Device::inspectable
        void access(BusCycle& c, Address a) override { fmc.cachedAccess(memory, c, a); }
    };
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    AppleSoundChip asc_{"ASC"};
    Oss oss_{"OSS"};
    Signal& powerOffLine_ = machine_.addSignal("/POWEROFF", Combine::Exclusive, true);
    PowerSupply supply_{machine_};
    Fmc fmc_{"FMC"};
    ThroughCache cachedRom_{fmc_, romDevice_};
    ThroughCache cachedRam_{fmc_, ramDecode_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    ScsiDma scsiDma_{"SCSI DMA", scsi_};
    Signal& scsiChipIrq_ = machine_.addSignal("53C80 IRQ", Combine::WiredOr);
    Signal& ascInterruptLine_ = machine_.addSignal("ASC IRQ", Combine::WiredAnd, true);
    // nothing in the sound jack
    Signal& soundJackLine_ = machine_.addSignal("sound jack", Combine::Exclusive, true);
    int soundJackDriver_ = -1;
    uint64_t tickGeneration_ = 0;
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    RealTimeClock rtc_{"RTC", machine_};
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    Signal& sccInterruptLine_ = machine_.addSignal("SCC /INT", Combine::WiredOr);
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    AdbWire adbWire_{machine_, adbLine_};
    // two internal connectors, no external port (GMFH figure 9-14)
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive externalDrive_{"upper internal drive", false, true};
    Scc scc_{"SCC", 0};
    Swim swim_{"SWIM", machine_, 0, internalDrive_, externalDrive_};
    std::array<Signal*, kNuBusSlots> slotLines_{
        &machine_.addSignal("/NMRQ $9", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ $A", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ $B", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ $C", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ $D", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ $E", Combine::WiredAnd, true)};
    Iop sccIop_{"SCC IOP", machine_};
    Iop swimIop_{"SWIM IOP", machine_};
    Unmodelled unmodelled_;
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, true);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, true);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, false);
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, true);
    Mc68881 fpu_;
    M68000 cpu_;
};

}  // namespace happymac
