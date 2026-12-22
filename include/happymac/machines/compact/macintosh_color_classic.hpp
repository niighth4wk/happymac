// macintosh_color_classic.hpp - the color classic and macintosh tv
// references: Macintosh Color Classic Developer Note and schematic; Macintosh LC II Developer Note; Macintosh TV Service Source; the machines' ROMs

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
#include "happymac/devices/sound/dfac2.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/system/via_bus_sync.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/expansion/lc_ethernet_card.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/controllers/v8.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {

// the lc ii's design: a 68030, spice, combo, dfac ii, ariel, cuda (DN)
class MacintoshColorClassic {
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
    // the pwms, $50F18000-$50F19FFF (DN figure 2-3)
    static constexpr Address kPwmBase = 0x50F18000;
    static constexpr size_t kPwmBytes = 0x2000;
    static constexpr Address kClutBase = 0x50F24000;
    static constexpr Address kV8Base = 0x50F26000;
    // vram $50F40000-$50FBFFFF (DN)
    static constexpr Address kVramBase = 0x50F40000;
    static constexpr Address kIoSelect = 0xFFFFE000;

    // 15.6672 MHz; the via's E clock as every ii-family board
    static constexpr Hertz kCpuClock = 15'667'200;
    static constexpr Hertz kViaClock = kCpuClock / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB built in (DN)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    // 256 KB of vram soldered, 256 KB more on a simm (DN)
    static constexpr size_t kVramSoldered = 256u * 1024u;
    static constexpr size_t kVramSimm = 256u * 1024u;
    static constexpr size_t kVramBytes = kVramSoldered;
    static constexpr size_t kVramSizes[] = {kVramSoldered, kVramSoldered + kVramSimm};
    // one screen line per vram row: 1024 bytes with the simm
    // the rom picks its 1024-byte parameter set; the row per line is inferred
    static constexpr unsigned kVramRowBytes = 1024;
    static constexpr unsigned kVramRowBytesSoldered = 512;
    // the sound's version $E0; the revision nibble is not derived
    static constexpr uint8_t kSoundVersion = 0xE0;
    // egret's fast clock: 64 x 32.768 kHz
    static constexpr Hertz kEgretClock = Egret::kFastHz;

    // VIA1 port B: cuda's /TREQ, /BYTEACK, /TIP (schematic sheet 11)
    enum Via1PortB : unsigned {
        kTreq = 3,     ///< in: Cuda's /TREQ, low when it has something to send
        kByteAck = 4,  ///< out: /BYTEACK, toggled once per byte
        kTip = 5,      ///< out: /TIP, low while a transaction is in progress
    };
    // VIA1 port A: PA0 a test fixture; id lines on PA1/2/4/6
    // the rom's record matches mask $56, value $02 (GMFH table 4-8)
    enum Via1PortA : unsigned {
        kTestFixture = 0, kCpuId0 = 1, kCpuId1 = 2, kCpuId2 = 4, kVHeadSel = 5,
        kCpuId3 = 6,
    };
    // cuda's pins (schematic sheet 11)
    enum CudaPortA : unsigned {
        kCudaShutdownEnable = 0, kCudaPowerKey = 2, kCudaFastReset = 3, kCudaPa4 = 4,
        kCudaAdbIn = 6, kCudaAdbOut = 7,
    };
    enum CudaPortB : unsigned {
        kCudaPowerSense = 0, kCudaTreq = 1, kCudaByteAck = 2, kCudaTip = 3,
        kCudaViaClock = 4, kCudaViaData = 5, kCudaIicData = 6, kCudaIicClock = 7,
    };
    enum CudaPortC : unsigned { kCudaTrickleDetect = 1, kCudaNmi = 2, kCudaReset = 3 };

    // the boards on this design; the tv's rom uses this address table
    enum class Board { ColorClassic, MacTV };

    // the macintosh tv's id code: $04
    static constexpr uint8_t kIdLinesColorClassic = 0x02;
    static constexpr uint8_t kIdLinesMacTv = 0x04;
    static constexpr uint8_t idLinesFor(Board b) {
        return b == Board::MacTV ? kIdLinesMacTv : kIdLinesColorClassic;
    }
    // the tv's 32 MHz 68030 (Service Source); the via chain unchanged
    static constexpr Hertz kCpuClockMacTv = 32'000'000;
    static constexpr Hertz cpuClockFor(Board b) {
        return b == Board::MacTV ? kCpuClockMacTv : kCpuClock;
    }
    static const char* nameFor(Board b) {
        return b == Board::MacTV ? "Macintosh TV" : "Macintosh Color Classic";
    }

    // egretRom: cuda 341S0417, chosen in settings; vram 256 or 512 KB
    explicit MacintoshColorClassic(RomImage rom, size_t ramBytes = 4u * 1024u * 1024u,
                                   size_t vramBytes = kVramSoldered,
                                   std::vector<uint8_t> egretRom = {},
                                   Board board = Board::ColorClassic)
        : board_(board),
          cpuClock_(cpuClockFor(board)),
          rom_(std::move(rom)),
          machine_(nameFor(board), AddressDecoder::Unmapped::BusError),
          ram_("RAM (soldered)", kSolderedRam),
          simms_("RAM (SIMMs)", simmsFor(ramBytes)),
          romDevice_("ROM", rom_.bytes()),
          vram_("VRAM", vramBytes),
          egret_(std::move(egretRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        scsi_.setPseudoDmaHoldoff(true);
        v8_.setSmallSolderedBank(kSolderedRam);
        v8_.enableSpiceRegisters();
        configureClocks();
        configureDecoder();
        configureWaitStates();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(board_ == Board::MacTV ? MachineKind::MacintoshTV
                                                 : MachineKind::MacintoshColorClassic);
    }
    Board board() const { return board_; }
    Hertz cpuClock() const { return cpuClock_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Ram& ram() { return ram_; }
    Ram& vram() { return vram_; }
    Via& via() { return via1_; }
    V8& v8() { return v8_; }
    AppleSoundChip& sound() { return sound_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { sound_.setJackPlugged(plugged); }
    Bt478& clut() { return clut_; }

    // what the V8 scans out: vram from its first byte, a row a line
    const uint8_t* screenPixels() { return vram_.data(); }
    unsigned screenWidth() const { return v8_.timing().visibleDots; }
    unsigned screenHeight() const { return v8_.timing().visibleLines; }
    // the depth: the clut control register's bits 2-0
    unsigned bitsPerPixel() const {
        const unsigned code = clutControl_.value() & 7u;
        return code > 4 ? 1u : 1u << code;
    }
    // a vram row: 16 bits wide alone, 32 with the simm (DN)
    unsigned rowBytes() const {
        return vram_.size() > kVramSoldered ? kVramRowBytes : kVramRowBytesSoldered;
    }
    // a shallow pixel drives the clut's high lines; null at 16 bits
    const uint8_t* paletteForDepth() const {
        const unsigned depth = bitsPerPixel();
        if (depth > 8) return nullptr;
        const unsigned below = 8u - depth;
        const uint8_t unused = uint8_t((1u << below) - 1u);
        for (unsigned pixel = 0; pixel < (1u << depth); ++pixel) {
            const uint32_t c = screenPowered()
                ? clut_.colour(uint8_t((pixel << below) | unused)) : 0u;
            resolved_[pixel * 3 + 0] = uint8_t(c >> 16);
            resolved_[pixel * 3 + 1] = uint8_t(c >> 8);
            resolved_[pixel * 3 + 2] = uint8_t(c);
        }
        return resolved_.data();
    }
    // thousands: each five-bit component addresses its clut column
    // pixels are x RRRRR GGGGG BBBBB; returned as 0xFFRRGGBB
    const uint32_t* directFrame() {
        const unsigned w = screenWidth(), h = screenHeight();
        direct_.resize(size_t(w) * h);
        const uint8_t* vram = vram_.data();
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const size_t at = (size_t(y) * rowBytes() + size_t(x) * 2u) % vram_.size();
                const unsigned px = (unsigned(vram[at]) << 8) | vram[(at + 1) % vram_.size()];
                const bool lit = screenPowered();
                const uint32_t r = lit ? clut_.colour(uint8_t((px >> 10) & 0x1Fu)) : 0u;
                const uint32_t g = lit ? clut_.colour(uint8_t((px >> 5) & 0x1Fu)) : 0u;
                const uint32_t b = lit ? clut_.colour(uint8_t(px & 0x1Fu)) : 0u;
                direct_[size_t(y) * w + x] = 0xFF000000u | (r & 0xFF0000u) |
                                             (g & 0x00FF00u) | (b & 0x0000FFu);
            }
        return direct_.data();
    }
    // the screen's power: spice register $09 bit 2, set = tube off
    // the rom's on/off routines agree; its status call says the opposite
    static constexpr Address kRegScreenPower = 0x09;
    static constexpr uint8_t kScreenOffBit = 1u << 2;
    bool screenPowered() const {
        return (v8_.registerValue(kRegScreenPower) & kScreenOffBit) == 0;
    }
    // brightness and contrast pwms at +0 and +1 (the rom's .BCScreen)
    // what the analog board does with them is not modelled
    uint8_t brightnessLevel() const { return pwms_.level(kBrightnessPwm); }
    uint8_t contrastLevel() const { return pwms_.level(kContrastPwm); }
    static constexpr size_t kBrightnessPwm = 0;
    static constexpr size_t kContrastPwm = 1;

    // the front panel's four buttons, into the spice (DN)
    static constexpr std::array<const char*, V8::kPushbuttons> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Contrast Down", "Contrast Up"};
    void frontPanelButton(unsigned button, bool down) { v8_.setPushbutton(button, down); }

    // the fpu card: an MC68882 as coprocessor 1, or none
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }

    // the pds card: the lc ethernet card, slot $E; one card only
    bool fitPdsCard(std::vector<uint8_t> rom, const std::array<uint8_t, 6>& address) {
        if (pdsCard_) return false;
        pdsCard_ = std::make_unique<LcEthernetCard>(std::move(rom), address);
        pdsCard_->fit(machine_, slotLine_);
        return true;
    }
    LcEthernetCard* pdsCard() { return pdsCard_.get(); }
    // whether the supply is on: off 2 ms after SHUTDOWN_ENABLE* goes low
    bool supplyOn() const { return supply_.on(); }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void pressKeyboardPower(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }
    // the keyboard's power key grounds adb pin 2 while held
    void powerKey(bool down) { pressKeyboardPower(down); }
    Egret& egret() { return egret_; }
    // cuda runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { egret_.setRunAhead(on); }
    const Dfac2& dfac() const { return dfac_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return upperDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    // the lc ii has none (its DN)
    FloppyDrive* extraFloppyDrive(unsigned i) {
        return (void)i, nullptr;
    }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }

    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        v8_.reset(true);    v8_.reset(false);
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
        // the processor waits for the adb controller's reset (DN)
        cpu_.holdInReset(true);
        fpu_.reset();
        egret_.reset();
        runEgret();
        tickSixtyHz();
        v8_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
                       [this] { ++videoFrames_; });
    }
    unsigned long long frameCount() const { return videoFrames_; }

    // what the battery kept goes in after the cold start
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
        if (cpuClock_ != kCpuClock) machine_.clock().addDomain(cpuClock_);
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
    Address translate(Address a) const {
        // the lc ii holds FC3 high: always the 32-bit map (its DN)
        if ((a & 0xFF000000u) != 0) return slotImageOfRom(a);
        return lowSixteenMegabytes(a);
    }

    // the scc's 2.2 us recovery (GMFH ch. 10); VIA1 waits for E
    void configureWaitStates() {
        const unsigned busCycleClocks = 2u;   // the processor's own cycle
        machine_.setWaitStates([this, busCycleClocks](const BusCycle& cycle) -> unsigned {
            // the processor's address; in 24-bit mode the low image
            const Address select = translate(cycle.address) & kIoSelect;
            if (select == kVia1Base)
                return viaSync_.holdOff(machine_, cpuClock_, kViaClock, busCycleClocks);
            if (select != kSccBase) return 0u;
            return sccRecovery_.holdOff(machine_, cpuClock_, busCycleClocks);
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

        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xFFC00000;
        romRule.match = 0x40800000;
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
            ramRule.device = board_ == Board::MacTV ? static_cast<Device*>(&tvRamDecode_)
                                                    : static_cast<Device*>(&ramDecode_);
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
        // the spice streams its fifo with no mode to set
        variant.alwaysStreams = true;
        variant.recordRateBitInverted = true;
        sound_.setVariant(variant);
        sound_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        // the microphone reaches the converter only as the dfac ii's source
        sound_.setMicrophoneGate([this] { return dfac_.microphoneSelected(); });
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        io("PWMs (Spice)", kPwmBase, &pwms_, kPwmBytes - 1, Termination::Dtack);
        // the clut's control register first, so it wins its address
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
        io("V8", kV8Base, &v8_, 0x1FFF, Termination::Dtack);

        DecodeRule vramRule;
        vramRule.name = "VRAM";
        vramRule.significant = 0xFFFC0000;
        vramRule.match = kVramBase;
        vramRule.select = 0x0003FFFF;
        vramRule.modes = MapMode::Any;
        vramRule.device = &vram_;
        // the vram window, placed 256 KB at a time
        for (Address base = kVramBase; base < 0x50FC0000; base += 0x40000) {
            vramRule.match = base;
            vramRule.deviceOffset = (base - kVramBase) % vram_.size();
            d.addRule(vramRule);
        }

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

    // cuda runs an instruction at a time on the machine's clock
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
            put(kCudaAdbIn, adbLine_.level());
            // R1 pulls SHUTDOWN_ENABLE* to +5 V, there only with the supply on
            put(kCudaShutdownEnable, pfwLine_.level());
            put(kCudaPowerKey, keyboardPowerLine_.level());
            put(kCudaPa4, false);  // R84 pulls it down
            break;
        case 1:
            // PB0 senses the main +5 V
            put(kCudaPowerSense, supply_.on());
            // the via's PB4 and PB5, straight through the spice
            put(kCudaByteAck, byteAckLine_.level());
            put(kCudaTip, tipLine_.level());
            put(kCudaViaClock, shiftClockLine_.level());
            put(kCudaViaData, shiftDataLine_.level());
            put(kCudaIicData, iicDataLine_.level());
            put(kCudaIicClock, iicClockLine_.level());
            break;
        case 2:
            put(kCudaReset, resetLine_.level());
            break;
        }
        return v;
    }

    void egretDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
        auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
        switch (port) {
        case 0:
            // PA7 high pulls adb low through Q1: the attention pulse
            adbLine_.drive(adbDriver_, !(out(kCudaAdbOut) && high(kCudaAdbOut)));
            pfwLine_.driveTristate(pfwDriver_, high(kCudaShutdownEnable), out(kCudaShutdownEnable));
            break;
        case 1:
            treqLine_.driveTristate(treqDriver_, high(kCudaTreq),
                                           out(kCudaTreq));
            shiftClockLine_.driveTristate(shiftClockDriver_, high(kCudaViaClock),
                                          out(kCudaViaClock));
            shiftDataLine_.driveTristate(shiftDataDriver_, high(kCudaViaData),
                                         out(kCudaViaData));
            // the iic bus is open-drain
            iicDataLine_.driveTristate(iicDataDriver_, high(kCudaIicData),
                                       out(kCudaIicData));
            iicClockLine_.driveTristate(iicClockDriver_, high(kCudaIicClock),
                                        out(kCudaIicClock));
            break;
        case 2:
            // PC3 is /RESET: driven low, released to the pull-up
            resetLine_.driveTristate(resetDriver_, high(kCudaReset), out(kCudaReset));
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
        // a pin cuda reads changing first rewinds its run-ahead (the supply: its power sense)
        supply_.observe([this](bool) { egret_.inputChanged(); });
        for (Signal* line : {&adbLine_, &pfwLine_, &keyboardPowerLine_, &byteAckLine_, &tipLine_,
                             &shiftClockLine_, &shiftDataLine_, &iicDataLine_, &iicClockLine_, &resetLine_})
            line->observe([this](bool) { egret_.inputChanged(); });
        egret_.setRunAhead(true);
        // the adb wire is the chip's alone: its traffic is quiet
        egret_.setUnseenBits(0, uint8_t(1u << kCudaAdbIn | 1u << kCudaAdbOut));
        adbWire_.setQuiet(true);
        adbDriver_ = adbLine_.addDriver();
        adbLine_.drive(adbDriver_, true);
        treqDriver_ = treqLine_.addDriver();
        shiftClockDriver_ = shiftClockLine_.addDriver();
        shiftDataDriver_ = shiftDataLine_.addDriver();
        resetDriver_ = resetLine_.addDriver();
        pfwDriver_ = pfwLine_.addDriver();
        pfwLine_.driveTristate(pfwDriver_, true, false);
        // SHUTDOWN_ENABLE*'s pull-up follows the supply (sheet 11)
        // released low, it holds the supply off until cuda drives it
        pfwLine_.setIdleLevel(supply_.on());
        supply_.observe([this](bool on) { pfwLine_.setIdleLevel(on); });
        supply_.attachPowerFailWarning(pfwLine_);
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);
        // PA0 reads high released; low means a test fixture
        via1_.attachPortA(kTestFixture, testFixtureLine_);
        // vHeadSel on PA5, as the iici (GMFH table 4-6)
        via1_.attachPortA(kVHeadSel, headSelLine_);
        // the cpu id lines; the rom chooses its record by them
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        swim_.attachSelect(headSelLine_);
        via1_.attachPortB(kTreq, treqLine_);
        via1_.attachPortB(kByteAck, byteAckLine_);
        via1_.attachPortB(kTip, tipLine_);
        via1_.attachCa1(sixtyHzLine_);
        // the 12-inch rgb monitor; the tv's 640 x 480 tube, code 6
        v8_.setMonitorSense(board_ == Board::MacTV ? kSenseMacTv : V8::kSense12InchRgb);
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

    // simms: a pair of 1, 2 or 4 MB (DN figure 1-3)
    static constexpr size_t simmsFor(size_t total) {
        constexpr size_t mb = 1024u * 1024u;
        if (total == 10u * mb) return 8u * mb;
        return total > kSolderedRam ? total - kSolderedRam : 0;
    }
    static constexpr uint8_t kSenseMacTv = 6;
    Board board_;
    Hertz cpuClock_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Ram simms_;
    Rom romDevice_;
    Ram vram_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    V8 v8_{"V8"};
    V8Memory ramDecode_{v8_, ram_, ram_.size(),
                        simms_.size() ? &simms_ : nullptr, simms_.size()};
    // the tv's ram: soldered 4 MB at $000000, the simm at $400000
    // derived from its rom's sizing; no held source describes the board
    class TvMemory : public Device {
    public:
        static constexpr Address kBank = 4u * 1024u * 1024u;
        static constexpr uint8_t kSolderedSizeMask = 0xC0;
        static constexpr uint8_t kSoldered4Mb = 0xC0;
        TvMemory(const V8& v8, Device& soldered, Device* simm, size_t simmBytes)
            : v8_(v8), soldered_(soldered), simm_(simm), simmBytes_(simmBytes) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address address) override {
            if (address < kBank) {
                if ((v8_.registerValue(V8::kRamConfig) & kSolderedSizeMask) == kSoldered4Mb) {
                    soldered_.access(c, address);
                    return;
                }
            } else if (address < 2 * kBank && simm_ != nullptr && simmBytes_ != 0) {
                simm_->access(c, (address - kBank) % Address(simmBytes_));
                return;
            }
            c.termination = Termination::Dtack;
        }
    private:
        std::string name_ = "RAM (Macintosh TV)";
        const V8& v8_;
        Device& soldered_;
        Device* simm_;
        size_t simmBytes_;
    };
    TvMemory tvRamDecode_{v8_, ram_, simms_.size() ? &simms_ : nullptr, simms_.size()};
    // the V8's sound: fifo, monaural, no wave tables (DN)
    AppleSoundChip sound_{"V8 sound"};
    // the clut, as a Bt478 with registers a byte apart (the rom's loads)
    Bt478 clut_{"CLUT", 0};
    // the clut chip's control register at +2: the depth code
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
    ClutControl clutControl_;
    // the spice's pwms: bytes kept and read back
    // the rom writes them early; what they drive is not modelled
    class SpicePwms : public Device {
    public:
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            const size_t at = size_t(offset) % kPwmBytes;
            if (c.kind == AccessKind::Write) { bytes_[at] = uint8_t(c.data); c.completeWrite(); }
            else c.completeRead(bytes_[at]);
        }
        uint8_t level(size_t at) const { return bytes_[at % kPwmBytes]; }
    private:
        std::string name_ = "PWMs (Spice)";
        std::array<uint8_t, kPwmBytes> bytes_{};
    };
    SpicePwms pwms_;
    mutable std::array<uint8_t, 256u * 3u> resolved_{};
    std::vector<uint32_t> direct_;
    Egret egret_;
    // the iic bus, open-drain with pull-ups
    Signal& iicDataLine_ = machine_.addSignal("IIC_DATA", Combine::WiredAnd, true);
    int iicDataDriver_ = iicDataLine_.addDriver();
    Signal& iicClockLine_ = machine_.addSignal("IIC_CLK", Combine::WiredAnd, true);
    int iicClockDriver_ = iicClockLine_.addDriver();
    // the dfac ii, the bus's only slave, at $6F (from apple's code)
    static constexpr uint8_t kDfacIicAddress = 0x6F;
    Dfac2 dfac_{iicDataLine_, iicClockLine_, kDfacIicAddress};
    // one superdrive standard, a second optional (DN)
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive upperDrive_{"second internal drive", false, true, true};
    Swim swim_{"SWIM", machine_, 9, internalDrive_, upperDrive_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    ViaBusSync viaSync_;
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    // adb: open collector, 470 ohm pull-up (DN table 1-6)
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    AdbWire adbWire_{machine_, adbLine_};
    Signal& treqLine_ = machine_.addSignal("/TREQ", Combine::WiredAnd, true);
    int treqDriver_ = 0;
    // both idle high: cuda's idle is /TIP and /BYTEACK negated
    Signal& byteAckLine_ = machine_.addSignal("/BYTEACK", Combine::Exclusive, true);
    Signal& tipLine_ = machine_.addSignal("/TIP", Combine::Exclusive, true);
    // cuda's shift clock, VIA1 CB1
    Signal& shiftClockLine_ = machine_.addSignal("Cuda shift clock", Combine::WiredAnd, true);
    int shiftClockDriver_ = 0;
    Signal& shiftDataLine_ = machine_.addSignal("Egret shift data", Combine::WiredAnd, true);
    int shiftDataDriver_ = 0;
    Signal& sixtyHzLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive, true);
    int sixtyHzDriver_ = sixtyHzLine_.addDriver();
 Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    // the model id under mask $56: $02, the tv's $04
    bool idLine(unsigned bit) const { return ((idLinesFor(board_) >> bit) & 1u) != 0; }
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, idLine(kCpuId0));
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, idLine(kCpuId1));
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, idLine(kCpuId2));
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, idLine(kCpuId3));
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& soundInterruptLine_ = machine_.addSignal("/ASC IRQ", Combine::WiredAnd, true);
    Signal& slotLine_ = machine_.addSignal("/SLOTIRQ", Combine::WiredAnd, true);
    std::unique_ptr<LcEthernetCard> pdsCard_;
    unsigned long long videoFrames_ = 0;
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::Exclusive, true);
    // /RESET, pulled up; cuda drives it low
    Signal& resetLine_ = machine_.addSignal("/RESET", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    // SHUTDOWN_ENABLE*: high on, low off (sheet 12); cuda PA0
    Signal& pfwLine_ = machine_.addSignal("SHUTDOWN_ENABLE", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    // plugged in, off: the power key starts it (DN)
    PowerSupply supply_{machine_, false};
    // adb pin 2, the keyboard's power key
    Signal& keyboardPowerLine_ = machine_.addSignal("keyboard power", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    // on a card when fitted
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    M68000 cpu_;
};

// the macintosh tv: this design, its own rom, 32 MHz, 640 x 480
// its tuner and infrared receiver are not modelled
class MacintoshTV : public MacintoshColorClassic {
public:
    static constexpr size_t kVramBytes = kVramSoldered + kVramSimm;
    static constexpr size_t kVramSizes[] = {kVramBytes};
    // the tv's front-panel controls are not mapped: none offered
    static constexpr std::array<const char*, 0> kFrontPanelButtons = {};
    explicit MacintoshTV(RomImage rom, size_t ramBytes = kSolderedRam,
                         size_t vramBytes = kVramBytes, std::vector<uint8_t> cudaRom = {})
        : MacintoshColorClassic(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                Board::MacTV) {}
};

}  // namespace happymac
