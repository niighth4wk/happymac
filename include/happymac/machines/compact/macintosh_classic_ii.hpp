// macintosh_classic_ii.hpp - the macintosh classic ii, october 1991
// references: Macintosh Classic II Developer Note; Macintosh LC Developer Note; Guide to the Macintosh Family Hardware 2e; the machine's ROM

#pragma once

#include <array>
#include <memory>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/sound/dfac.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/controllers/v8.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {

// a cycle the decode ends with a bus error
class BusErrorResponder : public Device {
public:
    explicit BusErrorResponder(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }
    void access(BusCycle& c, Address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        c.termination = Termination::Berr;
    }

private:
    std::string name_;
};

// eagle's brightness buffer: 370 entries, two bytes apart
// the rom's driver writes one per scan line; the post reads back
// odd bytes and the entries' width are not derived
class EagleBrightness : public Device {
public:
    static constexpr unsigned kEntries = 370;
    static constexpr Address kStride = 2;
    const std::string& name() const override { return name_; }
    void access(BusCycle& c, Address offset) override {
        for (unsigned i = 0; i < c.size; ++i) {
            const Address a = offset + i;
            const unsigned shift = (c.size - 1 - i) * 8;
            const bool held = (a % kStride) == 0 && a / kStride < kEntries;
            if (c.kind == AccessKind::Write) {
                if (held) entries_[a / kStride] = uint8_t(c.data >> shift);
            } else if (c.kind == AccessKind::Read && held) {
                c.data = (c.data & ~(BusData(0xFF) << shift)) |
                         (BusData(entries_[a / kStride]) << shift);
                c.undriven = false;
            }
        }
        c.termination = Termination::Dtack;
    }
    uint8_t entry(unsigned line) const { return entries_[line % kEntries]; }

private:
    std::string name_ = "EAGLE brightness";
    std::array<uint8_t, kEntries> entries_{};
};

// the lc's board with a 68030, no vram and no colour table (DN)
// eagle is modelled by the V8 where the note says it matches
class MacintoshClassicII {
public:
    // --- the 32-bit map (DN table 1-1; the rom's base table) ---
    static constexpr Address kRomBase = 0x40A00000;
    static constexpr Address kVia1Base = 0x50F00000;
    static constexpr Address kSccBase = 0x50F04000;
    static constexpr Address kScsiHandshakeBase = 0x50F06000;
    static constexpr Address kScsiBase = 0x50F10000;
    static constexpr Address kScsiDackBase = 0x50F12000;
    static constexpr Address kSoundBase = 0x50F14000;
    static constexpr Address kSwimBase = 0x50F16000;
    // eagle's pseudo-VIA2 at $50F26000, as in the rom's table
    static constexpr Address kV8Base = 0x50F26000;
    // the brightness buffer, the table's seventh entry
    static constexpr Address kBrightnessBase = 0x50F18000;
    static constexpr Address kIoSelect = 0xFFFFE000;

    // 15.6672 MHz; the via's E clock as every ii-family board
    static constexpr Hertz kCpuClock = 15'667'200;
    static constexpr Hertz kViaClock = kCpuClock / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr size_t kRomSize = 512u * 1024u;
    // 2 MB soldered (DN)
    static constexpr size_t kSolderedRam = 2u * 1024u * 1024u;
    // 512 x 342 x 1 from main memory at $9F9A80 (DN table 1-1)
    static constexpr unsigned kScreenWidth = 512;
    static constexpr unsigned kScreenHeight = 342;
    static constexpr unsigned kScreenRowBytes = kScreenWidth / 8;
    static constexpr Address kVideoMainPage = 0x009F9A80;
    // the sound's version $E0; the revision nibble is not derived
    static constexpr uint8_t kSoundVersion = 0xE0;
    // egret's fast clock: 64 x 32.768 kHz
    static constexpr Hertz kEgretClock = Egret::kFastHz;

    // VIA1 port B: the egret link (from the rom and firmware)
    enum Via1PortB : unsigned {
        kXcvrSession = 3,  ///< in: Egret's session, active low (Egret PB1)
        kViaFull = 4,      ///< out: the shift register is loaded (Egret PB2)
        kSysSession = 5,   ///< out: the Mac's session, active high (Egret PB3)
    };
    // VIA1 port A: PA0 a test fixture; id lines on PA1/2/4/6
    // the record matches mask $56, value $12 (GMFH table 4-8)
    enum Via1PortA : unsigned {
        kTestFixture = 0, kCpuId0 = 1, kCpuId1 = 2, kCpuId2 = 4, kVHeadSel = 5,
        kCpuId3 = 6,
    };
    // egret's port pins, as its firmware uses them
    // PA2: adb pin 2, psw, the keyboard power key (DN; lc ii 820-0327 sheet 2)
    enum EgretPortA : unsigned { kEgretKeyboardPower = 2, kEgretDfacLatch = 4, kEgretAdbIn = 6, kEgretAdbOut = 7 };
    enum EgretPortB : unsigned {
        kEgretPowerSense = 0, kEgretXcvrSession = 1, kEgretViaFull = 2,
        kEgretSysSession = 3, kEgretShiftClock = 4, kEgretShiftData = 5,
        kEgretDfacData = 6, kEgretDfacClock = 7,
    };
    enum EgretPortC : unsigned { kEgretReset = 3 };

    // egretRom: 341S0851, chosen in settings; no pds slot (DN)
    explicit MacintoshClassicII(RomImage rom, size_t ramBytes = 2u * 1024u * 1024u,
                                std::vector<uint8_t> egretRom = {}, unsigned unused = 0)
        : rom_(std::move(rom)),
          machine_("Macintosh Classic II", AddressDecoder::Unmapped::BusError),
          ram_("RAM (soldered)", kSolderedRam),
          simms_("RAM (SIMMs)", ramBytes > kSolderedRam ? ramBytes - kSolderedRam : 0),
          romDevice_("ROM", rom_.bytes()),
          egret_(std::move(egretRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        (void)unused;
        scsi_.setPseudoDmaHoldoff(true);
        configureClocks();
        configureDecoder();
        configureWaitStates();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshClassicII);
    }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Ram& ram() { return ram_; }
    Via& via() { return via1_; }
    V8& v8() { return v8_; }
    AppleSoundChip& sound() { return sound_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { sound_.setJackPlugged(plugged); }
    const EagleBrightness& brightness() const { return brightness_; }

    // what eagle scans out: 342 rows of 64 bytes, 1 = black
    const uint8_t* screenPixels() {
        for (size_t i = 0; i < frame_.size(); ++i) {
            BusCycle c;
            c.kind = AccessKind::Read;
            c.size = 1;
            c.address = kVideoMainPage + Address(i);
            ramDecode_.access(c, kVideoMainPage + Address(i));
            frame_[i] = c.undriven ? 0 : uint8_t(c.data);
        }
        return frame_.data();
    }
    unsigned screenWidth() const { return kScreenWidth; }
    unsigned screenHeight() const { return kScreenHeight; }
    unsigned bitsPerPixel() const { return 1; }
    unsigned rowBytes() const { return kScreenRowBytes; }
    // none: one bit a pixel
    const uint8_t* paletteForDepth() const { return nullptr; }
    const uint32_t* directFrame() { return nullptr; }
    // the fpu card: an MC68882 as coprocessor 1, or none
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }
    Egret& egret() { return egret_; }
    // egret runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { egret_.setRunAhead(on); }
    const Dfac& dfac() const { return dfac_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return upperDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    FloppyDrive* extraFloppyDrive(unsigned i) { return i == 0 ? &upperDrive_ : nullptr; }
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
        v8_.reset(true);    v8_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        sound_.reset();
    }

    void powerOn() {
        resetDevices();
        routeSound();   // the dfac selects nothing until the rom latches it
        // rom at 0 until the first access to the rom range (DN)
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        // the processor waits for egret's reset (DN)
        cpu_.holdInReset(true);
        fpu_.reset();
        egret_.reset();
        runEgret();
        tickSixtyHz();
        v8_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
                       [this] { ++videoFrames_; });
    }
    unsigned long long frameCount() const { return videoFrames_; }

    // what the battery kept goes into egret after its cold start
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
        if (pram) {
            pendingPram_.assign(pram, pram + 256);
        }
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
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

    // two maps (DN table 1-1); vFC3 chooses; rules in the 32-bit map
    static Address lowSixteenMegabytes(Address a) {
        if (a < 0x00A00000u) return a;
        if (a < 0x00E00000u) return 0x40000000u | a;
        if (a < 0x00F00000u) return 0xFE000000u | (a & 0x000FFFFFu);
        return 0x50000000u | a;
    }
    // the rom's generic 24-to-32 translation puts rom at $FA0x xxxx
    // the V8's 32-bit map answers there with the rom
    static Address slotImageOfRom(Address a) {
        const Address top = a >> 24;
        if (top >= 0xFA && top <= 0xFD && (a & 0x00F00000u) == 0)
            return 0x40000000u | ((top & 0x0Fu) << 20) | (a & 0x000FFFFFu);
        return a;
    }
    // eagle sees A31 and A23-A0 only (DN figure 1-1): with A31 low,
    // A24-A30 select nothing and the 24-bit map answers
    static constexpr Address kA31 = 0x80000000u;
    Address translate(Address a) const {
        if (!v8_.wideAddressing() || (a & kA31) == 0) return lowSixteenMegabytes(a & 0x00FFFFFFu);
        return slotImageOfRom(a);
    }

    // the scc's 2.2 us recovery (GMFH ch. 10)
    void configureWaitStates() {
        const unsigned busCycleClocks = 2u;   // the processor's own cycle
        machine_.setWaitStates([this, busCycleClocks](const BusCycle& cycle) -> unsigned {
            if ((cycle.address & kIoSelect) != kSccBase) return 0u;
            return sccRecovery_.holdOff(machine_, kCpuClock, busCycleClocks);
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        d.setAddressTranslation([this](Address a) { return translate(a); });
        d.leaveOverlayOnAccessWithin(0x40A00000, 0x40DFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xFF000000;
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // main rom's 1 MB, the 512 KB twice; $40B0 0000-$40DF FFFF is the
        // fpu/rom card's, and none is fitted (DN table 1-2, no jumper)
        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xFFF00000;
        romRule.match = kRomBase;
        romRule.select = static_cast<Address>(kRomSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        // ram through the V8: two banks, 1 MB steps (the rom's table)
        for (Address base : {Address(0x00000000), Address(0x00800000)}) {
            DecodeRule ramRule;
            ramRule.name = "RAM";
            ramRule.significant = 0xFF800000;
            ramRule.match = base;
            ramRule.select = 0x007FFFFF;
            ramRule.deviceOffset = base;
            ramRule.modes = MapMode::Normal;
            ramRule.device = &ramDecode_;
            // the V8 answers ram as a 16-bit port (DN figure 1-1)
            ramRule.portBytes = 2;
            if (base == 0x00800000) {
                ramRule.significant = 0xFFE00000;   // $80 0000-$9F FFFF only
                ramRule.select = 0x001FFFFF;
            }
            d.addRule(ramRule);
        }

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
        io("SCSI handshake", kScsiHandshakeBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0200);
        io("Sound (V8)", kSoundBase, &sound_, 0x1FFF, Termination::Dtack);
        AppleSoundChip::Variant variant;
        variant.version = kSoundVersion;
        variant.waveTables = false;
        variant.fifoLevelBits = true;
        // sound input through the same fifo
        variant.soundInput = true;
        variant.recordRateBitInverted = true;
        sound_.setVariant(variant);
        sound_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        io("EAGLE", kV8Base, &v8_, 0x1FFF, Termination::Dtack);
        io("EAGLE brightness", kBrightnessBase, &brightness_, 0x1FFF,
           Termination::Dtack);

        // eagle acknowledges its i/o space except $50FFFFFF (DN)
        // the rom writes $50FFABBA at startup and boots, so it ends
        DecodeRule topOfIo;
        topOfIo.name = "EAGLE (bus error at the top of the map)";
        topOfIo.significant = 0xFFFFFFFF;
        topOfIo.match = 0x50FFFFFF;
        topOfIo.select = 0;
        topOfIo.modes = MapMode::Any;
        topOfIo.device = &busError_;
        topOfIo.termination = Termination::Berr;
        topOfIo.portBytes = 1;
        d.addRule(topOfIo);
        DecodeRule restOfIo;
        restOfIo.name = "EAGLE (nothing fitted)";
        restOfIo.significant = 0xFFF00000;
        restOfIo.match = 0x50F00000;
        restOfIo.select = 0;
        restOfIo.modes = MapMode::Any;
        restOfIo.device = &eagleAck_;
        restOfIo.portBytes = 1;
        d.addRule(restOfIo);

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

    // the 60.15 Hz interrupt: 704 cycles a line, 370 lines (DN; IM III)
    // on VIA1 CA1, low for one sample each frame
    static constexpr unsigned kSampleCycles = 704;
    static constexpr unsigned kSamplesPerTick = 370;
    void tickSixtyHz() {
        const Tick sample = machine_.clock().ticksPerCycle(kCpuClock) * kSampleCycles;
        sixtyHzLine_.drive(sixtyHzDriver_, false);
        machine_.scheduler().scheduleAfter(sample, [this] {
            sixtyHzLine_.drive(sixtyHzDriver_, true);
        }, "60.15 Hz end");
        machine_.scheduler().scheduleAfter(sample * kSamplesPerTick,
                                           [this] { tickSixtyHz(); }, "60.15 Hz");
    }

    void applyBattery() {
        if (hasPendingSeconds_) {
            // the firmware's counter, most significant first
            for (unsigned i = 0; i < 4; ++i)
                egret_.poke(uint16_t(0xAB + i),
                            uint8_t(pendingSeconds_ >> (24 - 8 * i)));
            hasPendingSeconds_ = false;
        }
        for (size_t i = 0; i < pendingPram_.size(); ++i)
            egret_.setParameterRam(unsigned(i), pendingPram_[i]);
        pendingPram_.clear();
    }

    // egret runs an instruction at a time on the machine's clock
    void runEgret() {
        // each instruction's read and write at their own cycles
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
            // main power is on while the machine runs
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

    // elsie sound: playback reaches the speaker as the dfac's auxiliary
    // input, through its playthrough (Apple's ElsieInputSelect)
    void routeSound() { sound_.setOutputRouted(dfac_.input() == Dfac::kSelectAuxiliary); }

    void egretDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
        auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
        switch (port) {
        case 0: {
            // the dfac's latch strobe on PA4; released taken as high
            const bool latch = !out(kEgretDfacLatch) || high(kEgretDfacLatch);
            if (latch && !dfacLatchLevel_) {
                dfac_.latch();
                routeSound();
            }
            dfacLatchLevel_ = latch;
        }
            // PA7 high pulls adb low: the attention pulse
            adbLine_.drive(adbDriver_, !(out(kEgretAdbOut) && high(kEgretAdbOut)));
            break;
        case 1: {
            // the dfac's data on PB6, clocked by PB7
            const bool clock = !out(kEgretDfacClock) || high(kEgretDfacClock);
            const bool data = !out(kEgretDfacData) || high(kEgretDfacData);
            if (clock && !dfacClockLevel_) dfac_.clock(data);
            dfacClockLevel_ = clock;
        }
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
            // PC3 is /RESET: driven low, released to the pull-up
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
        // PA0 reads high released; low means a test fixture
        via1_.attachPortA(kTestFixture, testFixtureLine_);
        // vHeadSel on PA5, as the iici (GMFH table 4-6)
        via1_.attachPortA(kVHeadSel, headSelLine_);
        // the cpu identification lines
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        swim_.attachSelect(headSelLine_);
        via1_.attachPortB(kXcvrSession, xcvrSessionLine_);
        via1_.attachPortB(kViaFull, viaFullLine_);
        via1_.attachPortB(kSysSession, sysSessionLine_);
        via1_.attachCa1(sixtyHzLine_);
        // the apple 12-inch rgb monitor is plugged in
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
        for (FloppyDrive* drive : {&internalDrive_, &upperDrive_})
            drive->setSelfRegulating(true);
        v8_.attachSlotLine(slotLine_);
        // the sound's request is VIA2 CB1, as a level
        sound_.attachInterrupt(soundInterruptLine_);
        v8_.attachSoundLine(soundInterruptLine_);
        v8_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        // level 2 when the V8's enable bit is set (DN)
        if (v8_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Ram simms_;
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    V8 v8_{"V8"};
    V8Memory ramDecode_{v8_, ram_, kSolderedRam,
                        simms_.size() ? &simms_ : nullptr, simms_.size()};
    // the V8's sound: fifo, monaural, no wave tables (DN)
    AppleSoundChip sound_{"V8 sound"};
    std::array<uint8_t, kScreenRowBytes * kScreenHeight> frame_{};
    EagleBrightness brightness_;
    DsackResponder eagleAck_{"EAGLE /DSACK (nothing fitted)"};
    BusErrorResponder busError_{"EAGLE bus error"};
    Egret egret_;
    // the dfac, fed by egret's PB6/PB7/PA4
    Dfac dfac_;
    bool dfacClockLevel_ = true;
    bool dfacLatchLevel_ = true;    // released at power-up, taken as high
    // one internal superdrive; the external port empty (DN tables 1-5, 1-6)
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive upperDrive_{"external drive", false, true};
    Swim swim_{"SWIM", machine_, 9, internalDrive_, upperDrive_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    // adb: open collector, pulled up on the board (DN)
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
    // the model id, strapped: $12
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, true);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, false);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, true);
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, false);
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& soundInterruptLine_ = machine_.addSignal("/ASC IRQ", Combine::WiredAnd, true);
    Signal& slotLine_ = machine_.addSignal("/SLOTIRQ", Combine::WiredAnd, true);
    unsigned long long videoFrames_ = 0;
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::Exclusive, true);
    // /RESET, pulled up; egret drives it low
    Signal& resetLine_ = machine_.addSignal("/RESET", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    // on a card when fitted
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    M68000 cpu_;
};

}  // namespace happymac
