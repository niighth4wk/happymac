// macintosh_lc_iii.hpp - the macintosh lc iii, february 1993
// references: Macintosh LC III Developer Note ("DN"); Macintosh PowerBook Duo 270c Developer Note; the machine's ROM

#pragma once

#include <array>
#include <memory>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/bt478.hpp"
#include "happymac/devices/sound/dfac.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/expansion/lc_ethernet_card.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/controllers/sonora.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/devices/system/via_bus_sync.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// a 25 MHz 68030 with sonora, combo, the clut/dac, egret and a pds (DN)
class MacintoshLCIII {
public:
    // --- the 32-bit map (DN table 1-1) and the rom's base table ---
    static constexpr Address kRomBase = 0x40800000;
    static constexpr Address kVia1Base = 0x50F00000;
    static constexpr Address kSccBase = 0x50F04000;
    static constexpr Address kScsiHandshakeBase = 0x50F06000;
    static constexpr Address kScsiBase = 0x50F10000;
    static constexpr Address kScsiDackBase = 0x50F12000;
    static constexpr Address kSoundBase = 0x50F14000;
    static constexpr Address kSwimBase = 0x50F16000;
    static constexpr Address kClutBase = 0x50F24000;
    static constexpr Address kSonoraBase = 0x50F26000;
    // sonora's video registers
    static constexpr Address kSonoraVideoBase = 0x50F28000;
    static constexpr Address kIoSelect = 0xFFFFE000;
    // vram $60B00000-$60BBFFFF: 768 KB at most (DN table 1-1)
    static constexpr Address kVramBase = 0x60B00000;
    static constexpr size_t kVramWindow = 0xC0000;
    // the cpu id register: read only, $A55A then the record's value
    // derived from the rom; the duo 270c's DN documents it ($A55A1002)
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    static constexpr uint32_t kCpuId = 0xA55A0001;

    // sonora halves omega's 50 MHz (DN)
    static constexpr Hertz kCpuClock = 25'000'000;
    // the via's E clock: 15.6672 MHz from omega's 31.3344 (DN)
    static constexpr Hertz kSixteenMegahertz = 15'667'200;
    static constexpr Hertz kViaClock = kSixteenMegahertz / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB soldered (DN)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    // 512 KB of vram soldered, a simm to 768 KB (DN)
    static constexpr size_t kVramSoldered = 512u * 1024u;
    static constexpr size_t kVramSimm = 256u * 1024u;
    static constexpr size_t kVramBytes = kVramSoldered;
    static constexpr size_t kVramSizes[] = {kVramSoldered, kVramSoldered + kVramSimm};
    // the sound's version, as the lc
    static constexpr uint8_t kSoundVersion = 0xE0;
    static constexpr Hertz kEgretClock = Egret::kFastHz;

    // VIA1 port B: the egret link, as the lc
    enum Via1PortB : unsigned { kXcvrSession = 3, kViaFull = 4, kSysSession = 5 };
    enum Via1PortA : unsigned { kTestFixture = 0, kVHeadSel = 5 };
    // egret's port pins, as the lc's firmware uses them
    // PA2: adb pin 2, psw, the keyboard power key (DN; lc ii 820-0327 sheet 2)
    enum EgretPortA : unsigned { kEgretKeyboardPower = 2, kEgretDfacLatch = 4, kEgretAdbIn = 6, kEgretAdbOut = 7 };
    enum EgretPortB : unsigned {
        kEgretPowerSense = 0, kEgretXcvrSession = 1, kEgretViaFull = 2,
        kEgretSysSession = 3, kEgretShiftClock = 4, kEgretShiftData = 5,
        kEgretDfacData = 6, kEgretDfacClock = 7,
    };
    enum EgretPortC : unsigned { kEgretReset = 3 };

    explicit MacintoshLCIII(RomImage rom, size_t ramBytes = kSolderedRam,
                            size_t vramBytes = kVramSoldered,
                            std::vector<uint8_t> egretRom = {})
        : rom_(std::move(rom)),
          machine_("Macintosh LC III", AddressDecoder::Unmapped::BusError),
          ram_("RAM", kSolderedRam),
          simm_("RAM (SIMM)", ramBytes > kSolderedRam ? ramBytes - kSolderedRam : 0),
          romDevice_("ROM", rom_.bytes()),
          vram_("VRAM", vramBytes),
          egret_(std::move(egretRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        scsi_.setPseudoDmaHoldoff(true);
        cpuId_.value = kCpuId;
        configureClocks();
        configureDecoder();
        configureWaitStates();
        configureWiring();
    }

    const MachineProfile& profile() const { return profileFor(MachineKind::MacintoshLCIII); }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Ram& ram() { return ram_; }
    Ram& vram() { return vram_; }
    Via& via() { return via1_; }
    Sonora& sonora() { return sonora_; }
    AppleSoundChip& sound() { return sound_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { sound_.setJackPlugged(plugged); }
    Bt478& clut() { return clut_; }

    // nothing while sonora blanks the picture
    const uint8_t* screenPixels() { return sonoraVideo_.blanked() ? nullptr : vram_.data(); }
    unsigned screenWidth() const { return sonora_.timing().visibleDots; }
    unsigned screenHeight() const { return sonora_.timing().visibleLines; }
    // sonora's depth, register $01
    unsigned bitsPerPixel() const { return sonoraVideo_.bitsPerPixel(); }
    unsigned rowBytes() const { return sonoraVideo_.rowBytes(); }
    SonoraVideo& sonoraVideo() { return sonoraVideo_; }
    // the monitor on the DB-15 (DN table 1-6)
    void connectMonitor(const Monitor& m) { sonoraVideo_.connectMonitor(m); }
    const uint8_t* paletteForDepth() const {
        const unsigned depth = bitsPerPixel();
        if (depth > 8) return nullptr;
        const unsigned below = 8u - depth;
        const uint8_t unused = uint8_t((1u << below) - 1u);
        for (unsigned pixel = 0; pixel < (1u << depth); ++pixel) {
            // what the monitor makes of the dac's colour
            const uint32_t c = sonoraVideo_.monitor().shown(
                clut_.colour(uint8_t((pixel << below) | unused)));
            resolved_[pixel * 3 + 0] = uint8_t(c >> 16);
            resolved_[pixel * 3 + 1] = uint8_t(c >> 8);
            resolved_[pixel * 3 + 2] = uint8_t(c);
        }
        return resolved_.data();
    }
    const uint32_t* directFrame() {
        const unsigned w = screenWidth(), h = screenHeight();
        direct_.resize(size_t(w) * h);
        const uint8_t* vram = vram_.data();
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const size_t at = (size_t(y) * rowBytes() + size_t(x) * 2u) % vram_.size();
                const unsigned px = (unsigned(vram[at]) << 8) | vram[(at + 1) % vram_.size()];
                const uint32_t r = clut_.colour(uint8_t((px >> 10) & 0x1Fu));
                const uint32_t g = clut_.colour(uint8_t((px >> 5) & 0x1Fu));
                const uint32_t b = clut_.colour(uint8_t(px & 0x1Fu));
                direct_[size_t(y) * w + x] =
                    0xFF000000u | sonoraVideo_.monitor().shown((r & 0xFF0000u) |
                                                               (g & 0x00FF00u) | (b & 0x0000FFu));
            }
        return direct_.data();
    }
    // an fpu socket (DN)
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }
    // the pds: lc-style cards as slot $E (DN)
    bool fitPdsCard(std::vector<uint8_t> rom, const std::array<uint8_t, 6>& address) {
        if (pdsCard_) return false;
        pdsCard_ = std::make_unique<LcEthernetCard>(std::move(rom), address);
        pdsCard_->fit(machine_, slotLine_);
        return true;
    }
    LcEthernetCard* pdsCard() { return pdsCard_.get(); }
    Egret& egret() { return egret_; }
    // egret runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { egret_.setRunAhead(on); }
    const Dfac& dfac() const { return dfac_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return noDrive_; }
    // one internal superdrive, no second connector (DN)
    FloppyDrive* extraFloppyDrive(unsigned) { return nullptr; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }

    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void powerKey(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        sonora_.reset(true); sonora_.reset(false);
        sonoraVideo_.reset(true); sonoraVideo_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        sound_.reset();
        if (pdsCard_) pdsCard_->reset();
    }

    void powerOn() {
        resetDevices();
        // rom at 0 until the first access to the rom range (DN)
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        // the processor waits for egret's reset (DN)
        cpu_.holdInReset(true);
        fpu_.reset();
        egret_.reset();
        runEgret();
        tickSixtyHz();
        sonora_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
                           [this] { ++videoFrames_; });
    }
    unsigned long long frameCount() const { return videoFrames_; }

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
        machine_.clock().addDomain(kSixteenMegahertz);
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

    // the scc's recovery and VIA1's E clock wait, as the color classic
    void configureWaitStates() {
        const unsigned busCycleClocks = 2u;
        machine_.setWaitStates([this, busCycleClocks](const BusCycle& cycle) -> unsigned {
            const Address select = cycle.address & kIoSelect;
            if (select == kVia1Base)
                return viaSync_.holdOff(machine_, kCpuClock, kViaClock, busCycleClocks);
            if (select != kSccBase) return 0u;
            return sccRecovery_.holdOff(machine_, kCpuClock, busCycleClocks);
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        // always 32-bit: the 68030's mmu maps 24-bit addresses (DN)
        d.leaveOverlayOnAccessWithin(0x40800000, 0x40BFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xFF000000;
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // the 1 MB rom repeats in its 4 MB (DN)
        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xFFC00000;
        romRule.match = 0x40800000;
        romRule.select = static_cast<Address>(kRomSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        DecodeRule ramRule;
        ramRule.name = "RAM";
        ramRule.significant = 0xF0000000;
        ramRule.match = 0x00000000;
        ramRule.select = 0x0FFFFFFF;
        ramRule.modes = MapMode::Normal;
        ramRule.device = &ramDecode_;
        d.addRule(ramRule);

        auto io = [&](const char* name, Address base, Device* device,
                      Address select, Termination how, Address offset = 0) {
            DecodeRule r;
            r.name = name;
            r.significant = kIoSelect;
            r.match = base;
            r.select = select;
            r.deviceOffset = offset;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        io("SCC", kSccBase, &scc_, 0x0007, Termination::Dtack);
        io("SCSI", kScsiBase, &scsi_, 0x0270, Termination::Dtack);
        io("SCSI DACK", kScsiDackBase, &scsi_, 0x0270, Termination::Dtack, 0x0200);
        io("SCSI handshake", kScsiHandshakeBase, &scsi_, 0x0270, Termination::Dtack, 0x0200);
        io("Sound (Sonora)", kSoundBase, &sound_, 0x1FFF, Termination::Dtack);
        AppleSoundChip::Variant variant;
        variant.version = kSoundVersion;
        variant.waveTables = false;
        variant.fifoLevelBits = true;
        variant.soundInput = true;
        variant.recordRateBitInverted = true;
        // no mode register, as the color classic's spice (the rom's sound)
        variant.alwaysStreams = true;
        sound_.setVariant(variant);
        sound_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        io("SWIM2 (Sonora)", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        DecodeRule control;
        control.name = "CLUT control";
        control.significant = 0xFFFFFFFF;
        control.match = kClutBase + ClutControl::kOffset;
        control.select = 0;
        control.modes = MapMode::Any;
        control.device = &clutControl_;
        control.portBytes = 1;
        d.addRule(control);
        io("CLUT", kClutBase, &clut_, 0x1FFF, Termination::Dtack);
        io("Sonora", kSonoraBase, &sonora_, 0x1FFF, Termination::Dtack);
        io("Sonora video", kSonoraVideoBase, &sonoraVideo_, 0x1FFF, Termination::Dtack);

        DecodeRule vramRule;
        vramRule.name = "VRAM";
        vramRule.significant = 0xFFF00000;
        vramRule.match = kVramBase;
        vramRule.select = 0x000FFFFF;
        vramRule.modes = MapMode::Any;
        vramRule.device = &vramDecode_;
        d.addRule(vramRule);

        DecodeRule cpuIdRule;
        cpuIdRule.name = "CPU ID";
        cpuIdRule.significant = 0xFFFFFFFCu;
        cpuIdRule.match = kCpuIdRegister;
        cpuIdRule.select = 0x3;
        cpuIdRule.modes = MapMode::Any;
        cpuIdRule.device = &cpuId_;
        d.addRule(cpuIdRule);

        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/AVEC)";
        autovectorRule.significant = 0xFFFFFFF0;
        autovectorRule.match = 0xFFFFFFF0;
        autovectorRule.select = 0x0000000E;
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);
    }

    // the 60.15 Hz interrupt from the sound chain, as the lc (DN)
    static constexpr unsigned kSampleCycles = 704;
    static constexpr unsigned kSamplesPerTick = 370;
    void tickSixtyHz() {
        const Tick sample = machine_.clock().ticksPerCycle(kSixteenMegahertz) * kSampleCycles;
        sixtyHzLine_.drive(sixtyHzDriver_, false);
        machine_.scheduler().scheduleAfter(sample, [this] {
            sixtyHzLine_.drive(sixtyHzDriver_, true);
        }, "60.15 Hz end");
        machine_.scheduler().scheduleAfter(sample * kSamplesPerTick,
                                           [this] { tickSixtyHz(); }, "60.15 Hz");
    }

    void applyBattery() {
        if (hasPendingSeconds_) {
            for (unsigned i = 0; i < 4; ++i)
                egret_.poke(uint16_t(0xAB + i), uint8_t(pendingSeconds_ >> (24 - 8 * i)));
            hasPendingSeconds_ = false;
        }
        for (size_t i = 0; i < pendingPram_.size(); ++i)
            egret_.setParameterRam(unsigned(i), pendingPram_[i]);
        pendingPram_.clear();
    }

    void runEgret() {
        egret_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kEgretClock));
    }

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
            put(kEgretViaFull, viaFullLine_.level());
            put(kEgretSysSession, sysSessionLine_.level());
            put(kEgretShiftClock, shiftClockLine_.level());
            put(kEgretShiftData, shiftDataLine_.level());
            break;
        case 2: put(kEgretReset, resetLine_.level()); break;
        }
        return v;
    }

    void egretDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
        auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
        switch (port) {
        case 0: {
            const bool latch = !out(kEgretDfacLatch) || high(kEgretDfacLatch);
            if (latch && !dfacLatchLevel_) dfac_.latch();
            dfacLatchLevel_ = latch;
        }
            adbLine_.drive(adbDriver_, !(out(kEgretAdbOut) && high(kEgretAdbOut)));
            break;
        case 1: {
            const bool clock = !out(kEgretDfacClock) || high(kEgretDfacClock);
            const bool data = !out(kEgretDfacData) || high(kEgretDfacData);
            if (clock && !dfacClockLevel_) dfac_.clock(data);
            dfacClockLevel_ = clock;
        }
            xcvrSessionLine_.driveTristate(xcvrSessionDriver_, high(kEgretXcvrSession),
                                           out(kEgretXcvrSession));
            shiftClockLine_.driveTristate(shiftClockDriver_, high(kEgretShiftClock),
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
        for (Signal* line : {&adbLine_, &keyboardPowerLine_, &resetLine_, &viaFullLine_, &sysSessionLine_,
                             &shiftClockLine_, &shiftDataLine_})
            line->observe([this](bool) { egret_.inputChanged(); });
        egret_.setRunAhead(true);
        // the adb wire is the chip's alone: its traffic is quiet
        egret_.setUnseenBits(0, uint8_t(1u << kEgretAdbIn | 1u << kEgretAdbOut));
        adbWire_.setQuiet(true);
        adbDriver_ = adbLine_.addDriver();
        adbLine_.drive(adbDriver_, true);
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);
        xcvrSessionDriver_ = xcvrSessionLine_.addDriver();
        shiftClockDriver_ = shiftClockLine_.addDriver();
        shiftDataDriver_ = shiftDataLine_.addDriver();
        resetDriver_ = resetLine_.addDriver();
        via1_.attachPortA(kTestFixture, testFixtureLine_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        swim_.attachSelect(headSelLine_);
        via1_.attachPortB(kXcvrSession, xcvrSessionLine_);
        via1_.attachPortB(kViaFull, viaFullLine_);
        via1_.attachPortB(kSysSession, sysSessionLine_);
        via1_.attachCa1(sixtyHzLine_);
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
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
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        internalDrive_.setSelfRegulating(true);
        sonora_.attachSlotLine(slotLine_);
        sound_.attachInterrupt(soundInterruptLine_);
        sonora_.attachSoundLine(soundInterruptLine_);
        sonora_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (sonora_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

    // the cpu id register: read only
    struct CpuIdRegister : Device {
        std::string name_ = "CPU ID";
        uint32_t value = 0;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            const unsigned size = c.size > 4 ? 4u : c.size;
            const unsigned shift = 8u * (4u - (a & 3u) - size);
            const uint64_t mask = (uint64_t(1) << (8u * size)) - 1u;
            c.completeRead(BusData((value >> shift) & mask));
        }
    };

    // the clut chip's control register at +2, as the lc
    class ClutControl : public Device {
    public:
        static constexpr Address kOffset = 2;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::Write) { value_ = uint8_t(c.data); c.completeWrite(); }
            else c.completeRead(value_);
        }
        uint8_t value() const { return value_; }
    private:
        std::string name_ = "CLUT control";
        uint8_t value_ = 0;
    };

    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Ram simm_;
    Rom romDevice_;
    Ram vram_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Sonora sonora_{"Sonora"};
    SonoraVideo sonoraVideo_{sonora_};
    SonoraMemory ramDecode_{sonora_, ram_, simm_, simm_.size()};
    SonoraVram vramDecode_{sonora_, vram_};
    CpuIdRegister cpuId_;
    AppleSoundChip sound_{"Sonora sound"};
    Bt478 clut_{"CLUT", 0};
    ClutControl clutControl_;
    mutable std::array<uint8_t, 256u * 3u> resolved_{};
    std::vector<uint32_t> direct_;
    Egret egret_;
    Dfac dfac_;
    bool dfacClockLevel_ = true;
    bool dfacLatchLevel_ = true;
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive noDrive_{"no drive", false, false, false};
    // sonora's SWIM2 (DN)
    Swim swim_{"SWIM2", machine_, 9, internalDrive_, noDrive_, Swim::Generation::Swim2};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    ViaBusSync viaSync_;
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    // psw: open collector, 470 ohms to +5 V (DN, ADB connector pinout)
    Signal& keyboardPowerLine_ = machine_.addSignal("keyboard power", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    AdbWire adbWire_{machine_, adbLine_};
    Signal& xcvrSessionLine_ = machine_.addSignal("XCVR_SESSION", Combine::WiredAnd, true);
    int xcvrSessionDriver_ = 0;
    Signal& viaFullLine_ = machine_.addSignal("VIA_FULL", Combine::Exclusive, true);
    Signal& sysSessionLine_ = machine_.addSignal("SYS_SESSION", Combine::Exclusive, true);
    Signal& shiftClockLine_ = machine_.addSignal("Egret shift clock", Combine::WiredAnd, true);
    int shiftClockDriver_ = 0;
    Signal& shiftDataLine_ = machine_.addSignal("Egret shift data", Combine::WiredAnd, true);
    int shiftDataDriver_ = 0;
    Signal& sixtyHzLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive, true);
    int sixtyHzDriver_ = sixtyHzLine_.addDriver();
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& soundInterruptLine_ = machine_.addSignal("/ASC IRQ", Combine::WiredAnd, true);
    Signal& slotLine_ = machine_.addSignal("/SLOTIRQ.E", Combine::WiredAnd, true);
    std::unique_ptr<LcEthernetCard> pdsCard_;
    unsigned long long videoFrames_ = 0;
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::Exclusive, true);
    Signal& resetLine_ = machine_.addSignal("/RESET", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    M68000 cpu_;
};

}  // namespace happymac
