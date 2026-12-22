// macintosh_iisi.hpp - the macintosh iisi, october 1990
// references: Service Technical Procedures, Macintosh Family Vol. Two (072-0228); Designing Cards and Drivers 3e ch. 15; Guide to the Macintosh Family Hardware 2e; Egret firmware 341S0851

#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/video/bt478.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/controllers/rbv.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {

// the iici's board at 20 MHz, no fpu, egret for adb and clock (STP; DCD)
class MacintoshIIsi {
public:
    // --- the physical map: the iici's (DCD table 15-10) ---
    static constexpr Address kBankA = MacintoshIIci::kBankA;
    static constexpr Address kBankB = MacintoshIIci::kBankB;
    static constexpr Address kBankSelect = MacintoshIIci::kBankSelect;
    static constexpr Address kBlockRom = MacintoshIIci::kBlockRom;
    static constexpr Address kBlockIo = MacintoshIIci::kBlockIo;
    static constexpr Address kVia1Base = MacintoshIIci::kVia1Base;
    // the one nubus slot, through the nubus adapter card (DCD table 7-1)
    static constexpr unsigned kSlot = 0x9;
    static constexpr Address kVia2Select = MacintoshIIci::kVia2Select;
    static constexpr Address kSccBase = MacintoshIIci::kSccBase;
    static constexpr Address kScsiDrqBase = MacintoshIIci::kScsiDrqBase;
    static constexpr Address kScsiBase = MacintoshIIci::kScsiBase;
    static constexpr Address kScsiNoDrqBase = MacintoshIIci::kScsiNoDrqBase;
    static constexpr Address kAscBase = MacintoshIIci::kAscBase;
    static constexpr Address kSwimBase = MacintoshIIci::kSwimBase;
    static constexpr Address kVdacBase = MacintoshIIci::kVdacBase;
    static constexpr Address kRbvBase = MacintoshIIci::kRbvBase;
    static constexpr Address kIoDeviceSelect = MacintoshIIci::kIoDeviceSelect;

    // 20 MHz (STP)
    static constexpr Hertz kCpuClock = 20'000'000;
    // the rbv's and mdu's clocks, as the iici
    static constexpr Hertz kSystemClock = MacintoshIIci::kSystemClock;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr Hertz kEgretClock = Egret::kFastHz;
    static constexpr size_t kRomSize = 512u * 1024u;
    // bank A: 1 MB soldered; bank B: four simms or none (STP)
    static constexpr size_t kBankABytes = 1024u * 1024u;

    // VIA1 port A: the iici's bits; the iisi's id code; PA0 a fixture
    enum Via1PortA : unsigned {
        kTestFixture = 0, kCpuId0 = 1, kCpuId1 = 2, kVSync = 3, kCpuId2 = 4,
        kVHeadSel = 5, kCpuId3 = 6, kVSccWReq = 7,
    };
    // VIA1 port B: the egret link, as the lc
    enum Via1PortB : unsigned {
        kXcvrSession = 3, kViaFull = 4, kSysSession = 5,
    };
    // VIA1 PB0-PB2, PB6, PB7: drawn to nothing on the board (820-0301)
    static constexpr std::array<unsigned, 5> kVia1UnconnectedPortB{0, 1, 2, 6, 7};
    // egret's port A: PA0 PFW, PA2 the power key, PA1 the rear switch
    enum EgretPortA : unsigned {
        kEgretPfw = 0, kEgretKeyboardPower = 2, kEgretAdbIn = 6, kEgretAdbOut = 7,
    };
    enum EgretPortB : unsigned {
        kEgretPowerSense = 0, kEgretXcvrSession = 1, kEgretViaFull = 2,
        kEgretSysSession = 3, kEgretShiftClock = 4, kEgretShiftData = 5,
    };
    enum EgretPortC : unsigned { kEgretReset = 3 };

    // egretRom: 344S0100 (the board's own) or 341S0851, chosen in settings
    explicit MacintoshIIsi(RomImage rom, size_t ramBytes = 2u * 1024u * 1024u,
                           std::vector<uint8_t> egretRom = {}, unsigned unused = 0)
        : rom_(std::move(rom)),
          // an unacknowledged transfer ends in a bus error (GMFH ch. 3)
          machine_("Macintosh IIsi", AddressDecoder::Unmapped::BusError),
          bankA_("RAM bank A (soldered)", kBankABytes),
          romDevice_("ROM", rom_.bytes()),
          egret_(std::move(egretRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        (void)unused;
        if (ramBytes > kBankABytes)
            bankB_ = std::make_unique<Ram>("RAM bank B (SIMMs)", ramBytes - kBankABytes);
        scsi_.setPseudoDmaHoldoff(true);
        scsi_.setHandshakeAddressBit(10);
        configureClocks();
        configureWaitStates();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshIIsi);
    }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Via& via() { return via1_; }
    Rbv& rbv() { return rbv_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    // --- the expansion connector ---
    // one adapter card or none; both adapters carry a 20 MHz MC68882 (DCD ch. 1, 6)
    enum class Adapter { None, DirectSlot, NuBus };
    // the 68030 direct slot adapter: the fpu alone here, no pds card modelled
    void fitFpuCard(bool fitted) {
        if (adapter_ != Adapter::NuBus) adapter_ = fitted ? Adapter::DirectSlot : Adapter::None;
        attachAdapterFpu();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }
    // a card for slot $9, the only one, needs the nubus adapter: its nuchip 30
    // and the fpu come with it (DCD ch. 6, table 7-1); before power-on
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        cards_.fit(machine_, fits, kSlot, 1, [this](unsigned) -> Signal& { return slotLine_; });
        if (cards_.occupied(kSlot)) adapter_ = Adapter::NuBus;
        attachAdapterFpu();
    }
    NuBusCardSet& slotCards() { return cards_; }
    Adapter adapter() const { return adapter_; }
    // whether the supply is on: off 2 ms after PFW goes low
    bool supplyOn() const { return supply_.on(); }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void pressKeyboardPower(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }
    // the keyboard's power key grounds adb pin 2 while held
    void powerKey(bool down) { pressKeyboardPower(down); }
    Egret& egret() { return egret_; }
    // egret runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { egret_.setRunAhead(on); }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack: its switch pulls the line low (GMFH ch. 13)
    void plugHeadphones(bool plugged) {
        if (soundJackDriver_ < 0) soundJackDriver_ = soundJackLine_.addDriver();
        soundJackLine_.driveTristate(soundJackDriver_, false, plugged);
        asc_.setJackPlugged(plugged);
    }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    FloppyDrive* extraFloppyDrive(unsigned i) { return i == 0 ? &externalDrive_ : nullptr; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    Ram& bankA() { return bankA_; }
    Ram& ram() { return bankA_; }
    Ram* bankB() { return bankB_.get(); }
    Bt478& vdac() { return vdac_; }

    // what the rbv scans out: bank A from 0 (STP)
    const uint8_t* screenPixels() {
        return rbv_.timing() ? bankA_.data() : nullptr;
    }
    // the built-in connector's monitor, by sense code (DN table 4-1)
    void connectMonitor(const Monitor& m) {
        monitor_ = &m;
        rbv_.setMonitorId(m.standard);
    }
    unsigned bitsPerPixel() const { return 1u << (rbv_.monitorRegister() & 3u); }
    unsigned rowBytes() const { return screenWidth() * bitsPerPixel() / 8; }
    const uint8_t* paletteForDepth() const {
        const unsigned depth = bitsPerPixel();
        const uint8_t unused = uint8_t(0xFFu & ~((1u << depth) - 1u));
        for (unsigned pixel = 0; pixel < (1u << depth); ++pixel) {
            const uint32_t c = monitor_->shown(vdac_.colour(uint8_t(unused | pixel)));
            resolved_[pixel * 3 + 0] = uint8_t(c >> 16);
            resolved_[pixel * 3 + 1] = uint8_t(c >> 8);
            resolved_[pixel * 3 + 2] = uint8_t(c);
        }
        return resolved_.data();
    }
    // 640 wide, or the 12-inch rgb's 512 (DN table 4-2)
    unsigned screenWidth() const { return monitor_->width; }
    unsigned screenHeight() const {
        const Rbv::Timing* t = rbv_.timing();
        return t ? t->visibleLines : 0;
    }
    unsigned long long frameCount() const { return videoFrames_; }

    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    void resetDevices() {
        cards_.reset();
        via1_.reset(true);  via1_.reset(false);
        rbv_.reset(true);   rbv_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        asc_.reset();
    }

    void powerOn() {
        resetDevices();
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        // the processor waits for egret's /RESET (STP)
        cpu_.holdInReset(true);
        fpu_.reset();
        egret_.reset();
        runEgret();
        tickVerticalBlank();
        rbv_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
                        [this] { ++videoFrames_; });
        cards_.start();
    }

    // what the battery kept, applied at egret's first release
    // the clock as the controller keeps it now, where restoreBattery puts it
    uint32_t batterySeconds() {
        if (hasPendingSeconds_) return pendingSeconds_;
        uint32_t s = 0;
        for (unsigned i = 0; i < 4; ++i) s = (s << 8) | egret_.peek(uint16_t(0xAB + i));
        return s;
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) {
        pendingSeconds_ = seconds;
        hasPendingSeconds_ = true;
        if (pram) pendingPram_.assign(pram, pram + 256);
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kSystemClock);
        machine_.clock().addDomain(kEgretClock);
        machine_.clock().addDomain(kSccClock);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // the mdu's cycle lengths (STP; DCD figure 15-4)
    // a via access averages 0.5 us (GMFH ch. 4)
    void configureWaitStates() {
        machine_.setWaitStates([this](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            if (block == 0x00000000u)
                return cycle.kind == AccessKind::Write ? 2u : 3u;
            if (block == kBlockRom) return 3u;
            if (block != kBlockIo) return 1u;
            if ((a & kIoDeviceSelect) == kVia1Base) return 10u - 2u;
            // the scc's 2.2 us recovery (GMFH ch. 3, 10)
            if ((a & kIoDeviceSelect) == kSccBase)
                return 1u + sccRecovery_.holdOff(machine_, kCpuClock, 2u + 1u);
            return 1u;
        });
        // wait states pass where they fall, before the device sees it
        machine_.setWaitStatesWhereTheyFall(true);
    }

    // the iici's mdu decode
    void configureDecoder() {
        auto& d = machine_.decoder();
        d.leaveOverlayOnAccessWithin(0x40000000, 0x4FFFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (power-up map)";
        overlayRom.significant = 0xC0000000;
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xF0000000;
        romRule.match = kBlockRom;
        romRule.select = static_cast<Address>(kRomSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        auto bank = [&](const char* name, Address base, Device* device,
                        size_t bytes) {
            DecodeRule r;
            r.name = name;
            r.significant = kBankSelect;
            r.match = base;
            r.select = bytes ? static_cast<Address>(bytes - 1) : 0;
            r.modes = MapMode::Normal;
            r.device = device;
            d.addRule(r);
        };
        bank("RAM bank A", kBankA, &bankA_, bankA_.size());
        // an empty bank B: the cycle runs, nothing answers
        if (bankB_) bank("RAM bank B", kBankB, bankB_.get(), bankB_->size());
        else bank("RAM bank B (empty)", kBankB, &emptyBank_, 0);

        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/AVEC)";
        autovectorRule.significant = 0xFFFFFFF0;
        autovectorRule.match = 0xFFFFFFF0;
        autovectorRule.select = 0x0000000E;
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);

        auto io = [&](const char* name, Address base, Device* device,
                      Address select, Termination how,
                      Address deviceOffset = 0) {
            DecodeRule r;
            r.deviceOffset = deviceOffset;
            r.name = name;
            r.significant = kIoDeviceSelect;
            r.match = base;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        io("(VIA2 select, nothing fitted)", kVia2Select, &mduAck_, 0x1FFF,
           Termination::Dtack);
        // the combo: the scc and 53C80 at the iici's selects (STP)
        io("SCC (Combo)", kSccBase, &scc_, 0x0007, Termination::Dtack);
        io("SCSI (Combo)", kScsiBase, &scsi_, 0x0270, Termination::Dtack);
        // the handshake window is /DACK plus line 10; only it waits for DRQ
        io("SCSI pseudo-DMA (DRQ)", kScsiDrqBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0600);
        io("SCSI pseudo-DMA", kScsiNoDrqBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0200);
        io("Sound (ASC)", kAscBase, &asc_, 0x1FFF, Termination::Dtack);
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        io("RBV", kRbvBase, &rbv_, 0x1FFF, Termination::Dtack);
        io("VDAC (Bt478)", kVdacBase, &vdac_, 0x1FFF, Termination::Dtack);

        DecodeRule rest;
        rest.name = "MDU /DSACK0 (nothing fitted)";
        rest.significant = 0xFF000000;
        rest.match = kBlockIo;
        rest.select = 0;
        rest.modes = MapMode::Any;
        rest.device = &mduAck_;
        rest.portBytes = 1;
        d.addRule(rest);
        // the asc with sound input, version 0 (IIsi DN ch. 1)
        AppleSoundChip::Variant sound;
        sound.soundInput = true;
        // both channels mixed for the speaker (IM VI 22; the rom's SoundStereoMixing)
        sound.speakerMixesChannels = true;
        asc_.setVariant(sound);
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    // the monitor on the video connector; the 13-inch rgb unless chosen
    const Monitor* monitor_ = &kMonitor13InchRgb;

    // the 60.15 Hz interrupt on VIA1 CA1, as the iici
    static constexpr unsigned kVerticalBlankDivisor = 704u * 370u;
    void tickVerticalBlank() {
        verticalBlankLine_.drive(verticalBlankDriver_, true);
        verticalBlankLine_.drive(verticalBlankDriver_, false);
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kSystemClock) * kVerticalBlankDivisor,
            [this] { tickVerticalBlank(); }, "60.15 Hz");
    }

    void applyBattery() {
        if (hasPendingSeconds_) {
            for (unsigned i = 0; i < 4; ++i)
                egret_.poke(uint16_t(0xAB + i),
                            uint8_t(pendingSeconds_ >> (24 - 8 * i)));
            hasPendingSeconds_ = false;
        }
        for (size_t i = 0; i < pendingPram_.size(); ++i)
            egret_.setParameterRam(unsigned(i), pendingPram_[i]);
        pendingPram_.clear();
    }

    void runEgret() {
        // each instruction's read and write at their own cycles
        egret_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kEgretClock));
    }

    // egret's pins as on the lc; 344S0100, 341S0851 and 341S0850 agree
    uint8_t egretPortLevel(unsigned port) const {
        uint8_t v = 0xFF;
        auto put = [&](unsigned bit, bool level) {
            if (!level) v = static_cast<uint8_t>(v & ~(1u << bit));
        };
        switch (port) {
        case 0:
            put(kEgretKeyboardPower, keyboardPowerLine_.level());
            put(kEgretAdbIn, adbLine_.level());
            break;
        case 1:
            // PB0 senses the main supply
            put(kEgretPowerSense, supply_.on());
            put(kEgretViaFull, viaFullLine_.level());
            put(kEgretSysSession, sysSessionLine_.level());
            put(kEgretShiftClock, shiftClockLine_.level());
            put(kEgretShiftData, shiftDataLine_.level());
            break;
        case 2:
            put(kEgretReset, resetLine_.level());
            break;
        }
        return v;
    }

    void egretDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
        auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
        switch (port) {
        case 0:
            adbLine_.drive(adbDriver_, !(out(kEgretAdbOut) && high(kEgretAdbOut)));
            pfwLine_.driveTristate(pfwDriver_, high(kEgretPfw), out(kEgretPfw));
            break;
        case 1:
            xcvrSessionLine_.driveTristate(xcvrSessionDriver_,
                                           high(kEgretXcvrSession),
                                           out(kEgretXcvrSession));
            shiftClockLine_.driveTristate(shiftClockDriver_,
                                          high(kEgretShiftClock),
                                          out(kEgretShiftClock));
            shiftDataLine_.driveTristate(shiftDataDriver_, high(kEgretShiftData),
                                         out(kEgretShiftData));
            break;
        case 2:
            resetLine_.driveTristate(resetDriver_, high(kEgretReset), out(kEgretReset));
            break;
        }
    }

    void configureWiring() {
        Egret::Pins pins;
        pins.portLevel = [this](unsigned port) { return egretPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            egretDriven(port, driven, level);
        };
        egret_.setPins(pins);
        // a pin egret reads changing first rewinds its run-ahead
        supply_.observe([this](bool) { egret_.inputChanged(); });
        for (Signal* line : {&adbLine_, &keyboardPowerLine_, &resetLine_, &viaFullLine_, &sysSessionLine_,
                             &shiftClockLine_, &shiftDataLine_})
            line->observe([this](bool) { egret_.inputChanged(); });
        egret_.setRunAhead(true);
        // the adb wire is the chip's alone: its traffic is quiet
        egret_.setUnseenBits(0, uint8_t(1u << kEgretAdbIn | 1u << kEgretAdbOut));
        adbWire_.setQuiet(true);
        adbDriver_ = adbLine_.addDriver();
        adbLine_.drive(adbDriver_, true);
        xcvrSessionDriver_ = xcvrSessionLine_.addDriver();
        shiftClockDriver_ = shiftClockLine_.addDriver();
        shiftDataDriver_ = shiftDataLine_.addDriver();
        resetDriver_ = resetLine_.addDriver();
        // shut down: egret pulls PFW low (IIsi DN ch. 5)
        pfwDriver_ = pfwLine_.addDriver();
        pfwLine_.driveTristate(pfwDriver_, true, false);
        supply_.attachPowerFailWarning(pfwLine_);
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);

        via1_.attachPortA(kTestFixture, testFixtureLine_);
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kVSync, syncModemLine_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        via1_.attachPortA(kVSccWReq, sccWReqLine_);
        swim_.attachSelect(headSelLine_);
        for (FloppyDrive* drive : {&internalDrive_, &externalDrive_})
            drive->setSelfRegulating(true);
        via1_.attachPortB(kXcvrSession, xcvrSessionLine_);
        via1_.attachPortB(kViaFull, viaFullLine_);
        via1_.attachPortB(kSysSession, sysSessionLine_);
        // an open port b input reads high: the 65c22's own pull-up (W65C22 fig. 3-10)
        for (size_t i = 0; i < kVia1UnconnectedPortB.size(); ++i) {
            unconnectedPortBLines_[i] = &machine_.addSignal(
                "VIA1 PB" + std::to_string(kVia1UnconnectedPortB[i]) + " (unconnected)",
                Combine::WiredAnd, true);
            via1_.attachPortB(kVia1UnconnectedPortB[i], *unconnectedPortBLines_[i]);
        }
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
        via1_.attachCa1(verticalBlankLine_);
        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);
        resetLine_.observe([this](bool high) {
            if (high && cpu_.heldInReset()) {
                applyBattery();
                resetDevices();
                machine_.decoder().setMode(MapMode::Overlay);
                cpu_.holdInReset(false);
            } else if (!high && !cpu_.heldInReset()) {
                cpu_.holdInReset(true);
            }
        });

        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        rbv_.attachSoundJack(soundJackLine_);
        scsi_.attachInterrupt(scsiInterruptLine_);
        rbv_.attachScsiInterrupt(scsiInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        rbv_.attachSoundInterrupt(ascInterruptLine_);
        rbv_.setTwelveInchRgb(true);
        rbv_.setMonitorId(monitor_->standard);
        rbv_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        // the expansion card is slot $9, rbv bit 0 (GMFH table 4-9, v2IRQ1)
        rbv_.attachSlotLine(0, slotLine_);
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    // VIA1 1, rbv 2, scc 4 (GMFH table 3-4)
    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (rbv_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

    RomImage rom_;
    Machine machine_;
    Ram bankA_;
    std::unique_ptr<Ram> bankB_;
    DsackResponder emptyBank_{"RAM bank B (no SIMMs)"};
    DsackResponder mduAck_{"MDU /DSACK0"};
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Rbv rbv_{"RBV"};
    Bt478 vdac_{"VDAC", 2};
    mutable std::array<uint8_t, 256u * 3u> resolved_{};
    // one internal superdrive, an empty external port (STP)
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive externalDrive_{"external drive", false, true};
    Swim swim_{"SWIM", machine_, 9, internalDrive_, externalDrive_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    AppleSoundChip asc_{"ASC"};
    Egret egret_;
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    AdbWire adbWire_{machine_, adbLine_};
    Signal& xcvrSessionLine_ = machine_.addSignal("XCVR_SESSION", Combine::WiredAnd, true);
    int xcvrSessionDriver_ = 0;
    Signal& viaFullLine_ = machine_.addSignal("VIA_FULL", Combine::Exclusive, true);
    Signal& sysSessionLine_ = machine_.addSignal("SYS_SESSION", Combine::Exclusive, true);
    std::array<Signal*, kVia1UnconnectedPortB.size()> unconnectedPortBLines_{};
    Signal& shiftClockLine_ = machine_.addSignal("Egret shift clock", Combine::WiredAnd, true);
    int shiftClockDriver_ = 0;
    Signal& shiftDataLine_ = machine_.addSignal("Egret shift data", Combine::WiredAnd, true);
    int shiftDataDriver_ = 0;
    // /RESET, pulled up; egret drives it low
    Signal& resetLine_ = machine_.addSignal("/RESET", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    // PFW released stays where the switches left it
    Signal& pfwLine_ = machine_.addSignal("PFW", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    // plugged in, off: egret holds PFW low until a switch
    PowerSupply supply_{machine_, false};
    // adb pin 2, the keyboard's power key (DN ch. 5)
    Signal& keyboardPowerLine_ = machine_.addSignal("keyboard power", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    // the model id: $16 under mask $56 (the rom's record)
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, true);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, true);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, true);
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, false);
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::Exclusive, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    int verticalBlankDriver_ = verticalBlankLine_.addDriver();
    Signal& soundJackLine_ = machine_.addSignal("v2SNDEXT", Combine::Exclusive, true);
    int soundJackDriver_ = -1;
    Signal& slotLine_ = machine_.addSignal("/NMRQ.9", Combine::WiredAnd, true);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    Signal& ascInterruptLine_ = machine_.addSignal("ASC IRQ", Combine::WiredAnd, true);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    unsigned long long videoFrames_ = 0;
    // on either adapter card
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    Adapter adapter_ = Adapter::None;
    NuBusCardSet cards_;
    void attachAdapterFpu() {
        if (adapter_ != Adapter::None) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    M68000 cpu_;
};

}  // namespace happymac
