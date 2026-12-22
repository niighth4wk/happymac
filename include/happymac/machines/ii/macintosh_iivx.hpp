// macintosh_iivx.hpp - the macintosh iivx and iivi, october 1992
// references: Macintosh IIvx Developer Note; Guide to the Macintosh Family Hardware 2e ch. 4, tables 3-4, 4-9; the machine's ROM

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
#include "happymac/devices/video/monitor.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/controllers/vasp.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// a 31.3344 MHz 68030 with the vasp, combo, swim and egret (DN)
// the lc's board with the iisi's soft power and the iici's nubus
class MacintoshIIvx {
public:
    // the 32-bit map (DN table 1-2)
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kVia1Base = 0x50F00000;
    static constexpr Address kSccBase = 0x50F04000;
    static constexpr Address kScsiHandshakeBase = 0x50F06000;
    static constexpr Address kScsiBase = 0x50F10000;
    static constexpr Address kScsiDackBase = 0x50F12000;
    static constexpr Address kSoundBase = 0x50F14000;
    static constexpr Address kSwimBase = 0x50F16000;
    static constexpr Address kClutBase = 0x50F24000;
    static constexpr Address kVaspBase = 0x50F26000;
    static constexpr Address kVramBase = 0x60B00000;
    static constexpr Address kMachineIdAddress = 0x5FFFFFFC;
    // machine-id codes, from the rom's table: the iivx is code 5
    // the iivi's box flag appears at 0, 4 and 6; which is strapped is unknown
    static constexpr uint8_t kMachineIdIIvx = 5;
    static constexpr uint8_t kMachineIdIIvi = 0;
    // the performa 600's box flag, $27, is index 1 alone
    static constexpr uint8_t kMachineIdPerforma600 = 1;
    static constexpr Address kIoSelect = 0xFFFFE000;

    // 31.3344 MHz; the iivi 15.6672 MHz (DN)
    static constexpr Hertz kCpuClock = 31'334'400;
    static constexpr Hertz kCpuClockVi = 15'667'200;
    // the vasp's 15.6672 MHz chain; the vias' E clock / 20 (GMFH ch. 4)
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr Hertz kEgretClock = Egret::kFastHz;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB soldered, four simm sockets (DN)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;

    // 512 KB of vram in two simms, or 1 MB (DN)
    static constexpr size_t kVramBytes = 512u * 1024u;
    static constexpr size_t kVramSizes[] = {512u * 1024u, 1024u * 1024u};
    static constexpr auto& kMonitors = kIIvxMonitors;
    // the row stride: 1024 or 2048, from the declaration rom
    static constexpr unsigned kVramRowBytesHalfMeg = 1024;
    static constexpr unsigned kVramRowBytesOneMeg = 2048;
    static constexpr uint8_t kSoundVersion = 0xE0;

    enum class Board { IIvx, IIvi, Performa600 };

    enum Via1PortB : unsigned {
        kXcvrSession = 3, kViaFull = 4, kSysSession = 5,
    };
    enum Via1PortA : unsigned {
        kTestFixture = 0, kCpuId0 = 1, kCpuId1 = 2, kVSync = 3, kCpuId2 = 4,
        kVHeadSel = 5, kCpuId3 = 6, kVSccWReq = 7,
    };
    // egret's pins: PFW, the power key, the dfac's latch
    enum EgretPortA : unsigned {
        kEgretPfw = 0, kEgretKeyboardPower = 2, kEgretDfacLatch = 4,
        kEgretAdbIn = 6, kEgretAdbOut = 7,
    };
    enum EgretPortB : unsigned {
        kEgretPowerSense = 0, kEgretXcvrSession = 1, kEgretViaFull = 2,
        kEgretSysSession = 3, kEgretShiftClock = 4, kEgretShiftData = 5,
        kEgretDfacData = 6, kEgretDfacClock = 7,
    };
    enum EgretPortC : unsigned { kEgretReset = 3 };

    // egretRom: 341S0851, chosen in settings
    explicit MacintoshIIvx(RomImage rom, size_t ramBytes = kSolderedRam,
                           size_t vramBytes = kVramBytes,
                           std::vector<uint8_t> egretRom = {},
                           Board board = Board::IIvx)
        : board_(board),
          cpuClock_(board == Board::IIvi ? kCpuClockVi : kCpuClock),
          rom_(std::move(rom)),
          machine_(board == Board::IIvi          ? "Macintosh IIvi"
                   : board == Board::Performa600 ? "Macintosh Performa 600"
                                                 : "Macintosh IIvx",
                   AddressDecoder::Unmapped::BusError),
          ram_("RAM", ramBytes),
          romDevice_("ROM", rom_.bytes()),
          vram_("VRAM", vramBytes),
          egret_(std::move(egretRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        // an MC68882; optional on the iivi and performa 600 (DN)
        if (board == Board::IIvx) cpu_.attachFloatingPoint(fpu_);
        scsi_.setPseudoDmaHoldoff(true);
        machineId_.setCode(board == Board::IIvi          ? kMachineIdIIvi
                           : board == Board::Performa600 ? kMachineIdPerforma600
                                                         : kMachineIdIIvx);
        configureClocks();
        configureDecoder();
        configureWaitStates();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(board_ == Board::IIvi          ? MachineKind::MacintoshIIvi
                          : board_ == Board::Performa600 ? MachineKind::MacintoshPerforma600
                                                         : MachineKind::MacintoshIIvx);
    }
    Hertz cpuClock() const { return cpuClock_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Ram& ram() { return ram_; }
    Ram& vram() { return vram_; }
    Via& via() { return via1_; }
    Vasp& vasp() { return vasp_; }
    // fit cards in slots $C-$E before power-on; /NMRQ into the vasp
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        cards_.fit(machine_, fits, kFirstSlot, kSlots,
                   [this](unsigned i) -> Signal& { return *slotLines_[i]; });
    }
    NuBusCardSet& slotCards() { return cards_; }
    AppleSoundChip& sound() { return sound_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { sound_.setJackPlugged(plugged); }
    Bt478& clut() { return clut_; }
    void connectMonitor(const Monitor& m) { vasp_.setMonitor(m); }

    // what the vasp scans out: vram from its first byte
    const uint8_t* screenPixels() { return vram_.data(); }
    unsigned screenWidth() const { return vasp_.timing().visibleDots; }
    unsigned screenHeight() const { return vasp_.timing().visibleLines; }
    unsigned bitsPerPixel() const {
        const unsigned code = clutControl_.value() & 7u;
        return code > 4 ? 1u : 1u << code;
    }
    unsigned rowBytes() const {
        return vram_.size() > kVramBytes ? kVramRowBytesOneMeg : kVramRowBytesHalfMeg;
    }
    const uint8_t* paletteForDepth() const {
        const unsigned depth = bitsPerPixel();
        if (depth > 8) return nullptr;
        const unsigned below = 8u - depth;
        const uint8_t unused = uint8_t((1u << below) - 1u);
        for (unsigned pixel = 0; pixel < (1u << depth); ++pixel) {
            const uint32_t c = clut_.colour(uint8_t((pixel << below) | unused));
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
        const size_t bytes = vram_.size();
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const size_t at = (size_t(y) * rowBytes() + size_t(x) * 2u) % bytes;
                const unsigned px = (unsigned(vram[at]) << 8) | vram[(at + 1) % bytes];
                const uint32_t r = clut_.colour(uint8_t((px >> 10) & 0x1Fu));
                const uint32_t g = clut_.colour(uint8_t((px >> 5) & 0x1Fu));
                const uint32_t b = clut_.colour(uint8_t(px & 0x1Fu));
                direct_[size_t(y) * w + x] = 0xFF000000u | (r & 0xFF0000u) |
                                             (g & 0x00FF00u) | (b & 0x0000FFu);
            }
        return direct_.data();
    }
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }
    bool supplyOn() const { return supply_.on(); }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void pressKeyboardPower(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }
    void powerKey(bool down) { pressKeyboardPower(down); }
    Egret& egret() { return egret_; }
    // egret runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { egret_.setRunAhead(on); }
    const Dfac& dfac() const { return dfac_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }
    FloppyDrive* extraFloppyDrive(unsigned) { return nullptr; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }

    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    void resetDevices() {
        cards_.reset();
        via1_.reset(true);  via1_.reset(false);
        vasp_.reset(true);  vasp_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        sound_.reset();
    }

    void powerOn() {
        resetDevices();
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        // the processor waits for egret's /RESET (DN)
        cpu_.holdInReset(true);
        fpu_.reset();
        egret_.reset();
        runEgret();
        tickSixtyHz();
        cards_.start();
        vasp_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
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
        machine_.clock().addDomain(cpuClock_);
        machine_.clock().addDomain(kSystemClock);
        machine_.clock().addDomain(kEgretClock);
        machine_.clock().addDomain(kSccClock);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(cpuClock_));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // wait states (DN): rom and ram misses, vram, writes
    // the iivx's cache is not modelled: reads charged as misses
    // the performa 600 has no cache: always 8 clocks (DN)
    void configureWaitStates() {
        const unsigned memoryWaits = board_ == Board::IIvi ? 1u : 5u;
        const unsigned viaClocks = unsigned(cpuClock_ / 2'000'000u);  // 0.5 us
        // other i/o on the vasp's 15.6672 MHz side: three clocks plus one
        // the ism's reader bounds it: 30 passes for an mfm byte
        const unsigned ratio = unsigned(cpuClock_ / kSystemClock);
        const unsigned ioWaits = ratio * 4u - 3u;
        machine_.setWaitStates([this, memoryWaits, viaClocks, ioWaits](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            if (block == 0x00000000u || block == kBlockRom || block == 0x60000000u)
                return memoryWaits;
            if (block != 0x50000000u) return 0u;
            if ((a & kIoSelect) == kVia1Base) return viaClocks - 2u;
            if ((a & kIoSelect) == kSccBase)
                return sccRecovery_.holdOff(machine_, cpuClock_, 3u);
            return ioWaits;
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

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

        // ram space is acknowledged whether or not ram answers (as the V8)
        DecodeRule ramRule;
        ramRule.name = "RAM";
        ramRule.significant = 0xFC000000;
        ramRule.match = 0x00000000;
        ramRule.select = 0x03FFFFFF;
        ramRule.modes = MapMode::Normal;
        ramRule.device = &ramSpace_;
        d.addRule(ramRule);
        DecodeRule ramRule2 = ramRule;
        ramRule2.significant = 0xFFC00000;
        ramRule2.match = 0x04000000;
        ramRule2.select = 0x003FFFFF;
        ramRule2.deviceOffset = 0x04000000;
        d.addRule(ramRule2);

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
        io("Sound (VASP)", kSoundBase, &sound_, 0x1FFF, Termination::Dtack);
        AppleSoundChip::Variant variant;
        variant.version = kSoundVersion;
        variant.waveTables = false;
        variant.fifoLevelBits = true;
        variant.soundInput = true;
        variant.recordRateBitInverted = true;
        sound_.setVariant(variant);
        sound_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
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
        io("VASP", kVaspBase, &vasp_, 0x1FFF, Termination::Dtack);

        // the machine-id register at $5FFFFFFC: the low three bits
        DecodeRule idRule;
        idRule.name = "machine ID";
        idRule.significant = 0xFFFFFFFC;
        idRule.match = kMachineIdAddress;
        idRule.select = 0x3;
        idRule.modes = MapMode::Any;
        idRule.device = &machineId_;
        d.addRule(idRule);

        DecodeRule vramRule;
        vramRule.name = "VRAM";
        vramRule.significant = 0xFFF00000;
        vramRule.match = kVramBase;
        vramRule.select = 0x000FFFFF;
        vramRule.modes = MapMode::Any;
        vramRule.device = &vramWindow_;
        d.addRule(vramRule);
        // vram also at $60000000, as the rom's 24-bit table maps it
        DecodeRule vramLow = vramRule;
        vramLow.name = "VRAM (24-bit map)";
        vramLow.match = kVramBase & 0xFF0FFFFF;
        d.addRule(vramLow);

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

    // the 60.15 Hz interrupt: 704 x 370 of 15.6672 MHz, on VIA1 CA1
    static constexpr unsigned kSampleCycles = 704;
    static constexpr unsigned kSamplesPerTick = 370;
    void tickSixtyHz() {
        const Tick sample = machine_.clock().ticksPerCycle(kSystemClock) * kSampleCycles;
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
                egret_.poke(uint16_t(0xAB + i),
                            uint8_t(pendingSeconds_ >> (24 - 8 * i)));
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
        case 0: {
            const bool latch = !out(kEgretDfacLatch) || high(kEgretDfacLatch);
            if (latch && !dfacLatchLevel_) dfac_.latch();
            dfacLatchLevel_ = latch;
        }
            adbLine_.drive(adbDriver_, !(out(kEgretAdbOut) && high(kEgretAdbOut)));
            pfwLine_.driveTristate(pfwDriver_, high(kEgretPfw), out(kEgretPfw));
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
        pfwDriver_ = pfwLine_.addDriver();
        pfwLine_.driveTristate(pfwDriver_, true, false);
        supply_.attachPowerFailWarning(pfwLine_);
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);

        via1_.attachPortA(kTestFixture, testFixtureLine_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        swim_.attachSelect(headSelLine_);
        via1_.attachPortB(kXcvrSession, xcvrSessionLine_);
        via1_.attachPortB(kViaFull, viaFullLine_);
        via1_.attachPortB(kSysSession, sysSessionLine_);
        via1_.attachCa1(sixtyHzLine_);
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
        // the 13-inch rgb until another is chosen
        vasp_.setMonitor(kMonitor13InchRgb);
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
        for (FloppyDrive* drive : {&internalDrive_, &externalDrive_})
            drive->setSelfRegulating(true);
        sound_.attachInterrupt(soundInterruptLine_);
        vasp_.attachSoundLine(soundInterruptLine_);
        // slots $C-$E at the slot register's bits 3-5, as the iici
        for (unsigned i = 0; i < 3; ++i) vasp_.attachSlotLine(3 + i, *slotLines_[i]);
        vasp_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    // VIA1 1, pseudo-VIA2 2, scc 4 (GMFH table 3-4)
    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (vasp_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

    // the vram window: 1 MB, a 512 KB pair repeats
    class VramWindow : public Device {
    public:
        explicit VramWindow(Ram& vram) : vram_(vram) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            vram_.access(c, a % Address(vram_.size()));
        }
    private:
        std::string name_ = "VRAM window";
        Ram& vram_;
    };

    // ram space: fitted ram from 0, the rest acknowledged
    class RamSpace : public Device {
    public:
        explicit RamSpace(Ram& ram) : ram_(ram) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            if (a + c.size <= ram_.size()) { ram_.access(c, a); return; }
            c.termination = Termination::Dtack;
        }
    private:
        std::string name_ = "RAM space (VASP)";
        Ram& ram_;
    };

    // the machine-id register: reads its code, ignores writes
    class MachineId : public Device {
    public:
        const std::string& name() const override { return name_; }
        void setCode(uint8_t code) { code_ = code; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            // the code sits in the low three bits of the last byte
            uint32_t v = 0;
            for (unsigned i = 0; i < c.size; ++i)
                v = (v << 8) | (a + i == 3u ? code_ : 0u);
            c.completeRead(v);
        }
    private:
        std::string name_ = "machine ID";
        uint8_t code_ = 0;
    };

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

    Board board_;
    Hertz cpuClock_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    Ram vram_;
    VramWindow vramWindow_{vram_};
    RamSpace ramSpace_{ram_};
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Vasp vasp_{"VASP"};
    AppleSoundChip sound_{"VASP sound"};
    Bt478 clut_{"CLUT", 0};
    ClutControl clutControl_;
    MachineId machineId_;
    mutable std::array<uint8_t, 256u * 3u> resolved_{};
    std::vector<uint32_t> direct_;
    Egret egret_;
    Dfac dfac_;
    bool dfacClockLevel_ = true;
    bool dfacLatchLevel_ = true;
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive externalDrive_{"external drive", false, true, true};
    Swim swim_{"SWIM", machine_, 9, internalDrive_, externalDrive_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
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
    // the model straps: $54 under mask $56, as the lc's
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, false);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, true);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, true);
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, true);
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& soundInterruptLine_ = machine_.addSignal("/ASC IRQ", Combine::WiredAnd, true);
    // /NMRQ for $C-$E, idle high
    static constexpr unsigned kFirstSlot = 0xC;
    static constexpr unsigned kSlots = 3;
    NuBusCardSet cards_;
    Signal* slotLines_[3] = {
        &machine_.addSignal("/NMRQ.C", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.D", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.E", Combine::WiredAnd, true),
    };
    unsigned long long videoFrames_ = 0;
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::Exclusive, true);
    Signal& resetLine_ = machine_.addSignal("/RESET", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    Signal& pfwLine_ = machine_.addSignal("PFW", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    PowerSupply supply_{machine_, false};
    Signal& keyboardPowerLine_ = machine_.addSignal("keyboard power", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    M68000 cpu_;
};

}  // namespace happymac
