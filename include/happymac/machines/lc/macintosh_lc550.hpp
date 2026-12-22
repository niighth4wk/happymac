// macintosh_lc550.hpp - the lc 520, lc 550 and color classic ii
// references: Macintosh LC 520 Developer Note ("DN"); Apple Service Module Identification Manual (072-8124) 1.5.8; LC 520/550/575 and Color Classic II Service Sources; the ROM EDE66CBD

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
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/expansion/lc_ethernet_card.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/power/power_supply.hpp"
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

// the three machines of rom EDE66CBD, on the lc iii's design (DN)
// ardbeg, ariel, combo, dfac ii and cuda; a built-in display
// two boards: the lc 520's at 25 MHz, the 550/cc ii's at 33 MHz
// the rom tells them by cpu id and the display's sense lines
class MacintoshLC520Family {
public:
    enum class Board { Lc520, Lc550, ColorClassicII };
    Board board() const { return board_; }

    // --- the rom's base table: the lc iii's, address for address (DN) ---
    static constexpr Address kRomBase = 0x40800000;
    static constexpr Address kVia1Base = 0x50F00000;
    static constexpr Address kSccBase = 0x50F04000;
    static constexpr Address kScsiHandshakeBase = 0x50F06000;
    static constexpr Address kScsiBase = 0x50F10000;
    static constexpr Address kScsiDackBase = 0x50F12000;
    static constexpr Address kSoundBase = 0x50F14000;
    static constexpr Address kSwimBase = 0x50F16000;
    // the pwms, where the color classic's spice has them
    static constexpr Address kPwmBase = 0x50F18000;
    static constexpr size_t kPwmBytes = 0x2000;
    static constexpr Address kClutBase = 0x50F24000;
    static constexpr Address kArdbegBase = 0x50F26000;
    static constexpr Address kArdbegVideoBase = 0x50F28000;
    static constexpr Address kIoSelect = 0xFFFFE000;
    static constexpr Address kVramBase = 0x60B00000;
    // the cpu id register: $0100 the lc 520, $0101 the other two
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    static constexpr uint32_t kCpuId = 0xA55A0101;
    static constexpr uint32_t kCpuIdLc520 = 0xA55A0100;
    static uint32_t cpuIdFor(Board b) { return b == Board::Lc520 ? kCpuIdLc520 : kCpuId; }

    // 33.33 MHz: the board's MC68030FE33B (service manual 1.5.8)
    static constexpr Hertz kCpuClock = 33333333;
    // the lc 520's 25 MHz (its Service Source)
    static constexpr Hertz kCpuClockLc520 = 25000000;
    static Hertz cpuClockFor(Board b) { return b == Board::Lc520 ? kCpuClockLc520 : kCpuClock; }
    Hertz cpuClock() const { return cpuClock_; }
    // the via's E clock from omega's 31.3344 MHz (DN table 3-4)
    static constexpr Hertz kSixteenMegahertz = 15'667'200;
    static constexpr Hertz kViaClock = kSixteenMegahertz / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB built in (DN)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    // 512 KB of vram soldered, a simm to 768 KB (DN)
    static constexpr size_t kVramSoldered = 512u * 1024u;
    static constexpr size_t kVramSimm = 256u * 1024u;
    static constexpr size_t kVramBytes = kVramSoldered;
    static constexpr size_t kVramSizes[] = {kVramSoldered, kVramSoldered + kVramSimm};
    static constexpr uint8_t kSoundVersion = 0xE0;
    static constexpr Hertz kEgretClock = Egret::kFastHz;

    // VIA1 port B: the cuda link, as the color classic
    enum Via1PortB : unsigned { kTreq = 3, kByteAck = 4, kTip = 5 };
    enum Via1PortA : unsigned { kTestFixture = 0, kVHeadSel = 5 };
    // cuda's pins, taken to be the color classic's
    enum CudaPortA : unsigned {
        kCudaShutdownEnable = 0, kCudaPowerKey = 2, kCudaPa4 = 4,
        kCudaAdbIn = 6, kCudaAdbOut = 7,
    };
    enum CudaPortB : unsigned {
        kCudaPowerSense = 0, kCudaTreq = 1, kCudaByteAck = 2, kCudaTip = 3,
        kCudaViaClock = 4, kCudaViaData = 5, kCudaIicData = 6, kCudaIicClock = 7,
    };
    enum CudaPortC : unsigned { kCudaReset = 3 };

    static const char* nameFor(Board b) {
        switch (b) {
        case Board::Lc520: return "Macintosh LC 520";
        case Board::Lc550: return "Macintosh LC 550";
        case Board::ColorClassicII: return "Macintosh Color Classic II";
        }
        return "Macintosh LC 550";
    }

    MacintoshLC520Family(RomImage rom, size_t ramBytes, size_t vramBytes,
                         std::vector<uint8_t> cudaRom, Board board)
        : board_(board),
          cpuClock_(cpuClockFor(board)),
          rom_(std::move(rom)),
          machine_(nameFor(board), AddressDecoder::Unmapped::BusError),
          ram_("RAM", kSolderedRam),
          simm_("RAM (SIMM)", ramBytes > kSolderedRam ? ramBytes - kSolderedRam : 0),
          romDevice_("ROM", rom_.bytes()),
          vram_("VRAM", vramBytes),
          egret_(std::move(cudaRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        scsi_.setPseudoDmaHoldoff(true);
        // the front-panel buttons and screen power, as the spice's (DN)
        ardbeg_.enableSpiceRegisters();
        cpuId_.value = cpuIdFor(board);
        // the lc 520's 14-inch display: the 13-inch rgb's timing and sense
        // the color classic ii's 512 x 384: sense 010
        ardbegVideo_.connectMonitor(board == Board::ColorClassicII ? kMonitor12InchRgb
                                                                  : kMonitor13InchRgb);
        configureClocks();
        configureDecoder();
        configureWaitStates();
        configureWiring();
    }

    const MachineProfile& profile() const {
        switch (board_) {
        case Board::Lc520: return profileFor(MachineKind::MacintoshLC520);
        case Board::ColorClassicII: return profileFor(MachineKind::MacintoshColorClassicII);
        case Board::Lc550: break;
        }
        return profileFor(MachineKind::MacintoshLC550);
    }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Ram& ram() { return ram_; }
    Ram& vram() { return vram_; }
    Via& via() { return via1_; }
    // ardbeg, as the sonora it is modelled as
    Sonora& sonora() { return ardbeg_; }
    AppleSoundChip& sound() { return sound_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { sound_.setJackPlugged(plugged); }
    Bt478& clut() { return clut_; }

    // nothing while ardbeg blanks the picture or the tube is off
    const uint8_t* screenPixels() {
        return ardbegVideo_.blanked() ? nullptr : vram_.data();
    }
    unsigned screenWidth() const { return ardbeg_.timing().visibleDots; }
    unsigned screenHeight() const { return ardbeg_.timing().visibleLines; }
    unsigned bitsPerPixel() const { return ardbegVideo_.bitsPerPixel(); }
    unsigned rowBytes() const { return ardbegVideo_.rowBytes(); }
    SonoraVideo& ardbegVideo() { return ardbegVideo_; }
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
    const uint32_t* directFrame() {
        const unsigned w = screenWidth(), h = screenHeight();
        direct_.resize(size_t(w) * h);
        const uint8_t* vram = vram_.data();
        const bool lit = screenPowered();
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const size_t at = (size_t(y) * rowBytes() + size_t(x) * 2u) % vram_.size();
                const unsigned px = (unsigned(vram[at]) << 8) | vram[(at + 1) % vram_.size()];
                const uint32_t r = lit ? clut_.colour(uint8_t((px >> 10) & 0x1Fu)) : 0u;
                const uint32_t g = lit ? clut_.colour(uint8_t((px >> 5) & 0x1Fu)) : 0u;
                const uint32_t b = lit ? clut_.colour(uint8_t(px & 0x1Fu)) : 0u;
                direct_[size_t(y) * w + x] = 0xFF000000u | (r & 0xFF0000u) |
                                             (g & 0x00FF00u) | (b & 0x0000FFu);
            }
        return direct_.data();
    }
    // the tube's power: register $09 bit 2, set for off (DN)
    static constexpr Address kRegScreenPower = 0x09;
    static constexpr uint8_t kScreenOffBit = 1u << 2;
    bool screenPowered() const {
        return (ardbeg_.registerValue(kRegScreenPower) & kScreenOffBit) == 0;
    }
    uint8_t brightnessLevel() const { return pwms_.level(0); }
    uint8_t contrastLevel() const { return pwms_.level(1); }

    // the four front-panel buttons, in the color classic's order (DN)
    static constexpr std::array<const char*, V8::kPushbuttons> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Contrast Down", "Contrast Up"};
    void frontPanelButton(unsigned button, bool down) { ardbeg_.setPushbutton(button, down); }

    // an fpu socket (DN)
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }
    // the pds: an lc-style card in slot $E (DN)
    bool fitPdsCard(std::vector<uint8_t> rom, const std::array<uint8_t, 6>& address) {
        if (pdsCard_) return false;
        pdsCard_ = std::make_unique<LcEthernetCard>(std::move(rom), address);
        pdsCard_->fit(machine_, slotLine_);
        return true;
    }
    LcEthernetCard* pdsCard() { return pdsCard_.get(); }
    // whether the supply is on: off after SHUTDOWN_ENABLE* goes low
    bool supplyOn() const { return supply_.on(); }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void pressKeyboardPower(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }
    // the keyboard's power key (DN)
    void powerKey(bool down) { pressKeyboardPower(down); }
    Egret& egret() { return egret_; }
    // cuda runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { egret_.setRunAhead(on); }
    const Dfac2& dfac() const { return dfac_; }
    // the cd's sound always reaches the output (derived from apple's code)
    // the sound input does not hear it
    CodecCdPath cdThroughCodec() const { return {true, false}; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return noDrive_; }
    // one internal superdrive (DN)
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
        via1_.reset(true);  via1_.reset(false);
        ardbeg_.reset(true); ardbeg_.reset(false);
        ardbegVideo_.reset(true); ardbegVideo_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        sound_.reset();
        if (pdsCard_) pdsCard_->reset();
    }

    void powerOn() {
        resetDevices();
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        cpu_.holdInReset(true);
        fpu_.reset();
        egret_.reset();
        runCuda();
        tickSixtyHz();
        ardbeg_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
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
        machine_.clock().addDomain(kSixteenMegahertz);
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

    void configureWaitStates() {
        const unsigned busCycleClocks = 2u;
        machine_.setWaitStates([this, busCycleClocks](const BusCycle& cycle) -> unsigned {
            const Address select = cycle.address & kIoSelect;
            if (select == kVia1Base)
                return viaSync_.holdOff(machine_, cpuClock_, kViaClock, busCycleClocks);
            if (select != kSccBase) return 0u;
            return sccRecovery_.holdOff(machine_, cpuClock_, busCycleClocks);
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    // the lc iii's decoder, with the pwms added
    void configureDecoder() {
        auto& d = machine_.decoder();
        d.leaveOverlayOnAccessWithin(0x40800000, 0x40BFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xFF000000;
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // 1 MB rom repeating in its 4 MB (DN)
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
        io("Sound (Ardbeg)", kSoundBase, &sound_, 0x1FFF, Termination::Dtack);
        AppleSoundChip::Variant variant;
        variant.version = kSoundVersion;
        variant.waveTables = false;
        variant.fifoLevelBits = true;
        variant.soundInput = true;
        variant.recordRateBitInverted = true;
        // as the lc iii and the color classic's spice
        variant.alwaysStreams = true;
        // the lc 520's stereo speakers (DN: "internal stereo speakers")
        variant.stereoSpeakers = board_ == Board::Lc520;
        sound_.setVariant(variant);
        sound_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        // the microphone reaches the converter only as the dfac ii's source
        sound_.setMicrophoneGate([this] { return dfac_.microphoneSelected(); });
        io("SWIM2 (Ardbeg)", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        io("PWMs (Ardbeg)", kPwmBase, &pwms_, kPwmBytes - 1, Termination::Dtack);
        DecodeRule control;
        control.name = "CLUT control";
        control.significant = 0xFFFFFFFF;
        control.match = kClutBase + ClutControl::kOffset;
        control.select = 0;
        control.modes = MapMode::Any;
        control.device = &clutControl_;
        control.portBytes = 1;
        d.addRule(control);
        io("CLUT (Ariel)", kClutBase, &clut_, 0x1FFF, Termination::Dtack);
        io("Ardbeg", kArdbegBase, &ardbeg_, 0x1FFF, Termination::Dtack);
        io("Ardbeg video", kArdbegVideoBase, &ardbegVideo_, 0x1FFF, Termination::Dtack);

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

    // the 60.15 Hz interrupt from the sound chain, as the lc iii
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

    void runCuda() {
        egret_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kEgretClock));
    }

    // cuda's pins as the color classic's
    uint8_t cudaPortLevel(unsigned port) const {
        uint8_t v = 0xFF;
        auto put = [&](unsigned bit, bool level) {
            if (!level) v = static_cast<uint8_t>(v & ~(1u << bit));
        };
        switch (port) {
        case 0:
            put(kCudaAdbIn, adbLine_.level());
            put(kCudaShutdownEnable, pfwLine_.level());
            put(kCudaPowerKey, keyboardPowerLine_.level());
            put(kCudaPa4, false);
            break;
        case 1:
            put(kCudaPowerSense, supply_.on());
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

    void cudaDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
        auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
        switch (port) {
        case 0:
            adbLine_.drive(adbDriver_, !(out(kCudaAdbOut) && high(kCudaAdbOut)));
            pfwLine_.driveTristate(pfwDriver_, high(kCudaShutdownEnable),
                                   out(kCudaShutdownEnable));
            break;
        case 1:
            treqLine_.driveTristate(treqDriver_, high(kCudaTreq), out(kCudaTreq));
            shiftClockLine_.driveTristate(shiftClockDriver_, high(kCudaViaClock),
                                          out(kCudaViaClock));
            shiftDataLine_.driveTristate(shiftDataDriver_, high(kCudaViaData),
                                         out(kCudaViaData));
            iicDataLine_.driveTristate(iicDataDriver_, high(kCudaIicData), out(kCudaIicData));
            iicClockLine_.driveTristate(iicClockDriver_, high(kCudaIicClock),
                                        out(kCudaIicClock));
            break;
        case 2:
            resetLine_.driveTristate(resetDriver_, high(kCudaReset), out(kCudaReset));
            break;
        }
    }

    void configureWiring() {
        Egret::Pins pins;
        pins.portLevel = [this](unsigned port) { return cudaPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            cudaDriven(port, driven, level);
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
        // the pull-up is on the main +5 V: high only with the supply on
        pfwLine_.setIdleLevel(supply_.on());
        supply_.observe([this](bool on) { pfwLine_.setIdleLevel(on); });
        supply_.attachPowerFailWarning(pfwLine_);
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);
        via1_.attachPortA(kTestFixture, testFixtureLine_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        swim_.attachSelect(headSelLine_);
        via1_.attachPortB(kTreq, treqLine_);
        via1_.attachPortB(kByteAck, byteAckLine_);
        via1_.attachPortB(kTip, tipLine_);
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
        ardbeg_.attachSlotLine(slotLine_);
        sound_.attachInterrupt(soundInterruptLine_);
        ardbeg_.attachSoundLine(soundInterruptLine_);
        ardbeg_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (ardbeg_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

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

    // the clut chip's control register at +2, as the lc iii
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

    // the pwms as the color classic's: bytes kept as written
    class ArdbegPwms : public Device {
    public:
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address offset) override {
            const size_t at = size_t(offset) % kPwmBytes;
            if (c.kind == AccessKind::Write) { bytes_[at] = uint8_t(c.data); c.completeWrite(); }
            else c.completeRead(bytes_[at]);
        }
        uint8_t level(size_t at) const { return bytes_[at % kPwmBytes]; }
    private:
        std::string name_ = "PWMs (Ardbeg)";
        std::array<uint8_t, kPwmBytes> bytes_{};
    };

    Board board_;
    Hertz cpuClock_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Ram simm_;
    Rom romDevice_;
    Ram vram_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    // ardbeg, modelled as sonora with the spice's registers (DN)
    Sonora ardbeg_{"Ardbeg"};
    SonoraVideo ardbegVideo_{ardbeg_};
    SonoraMemory ramDecode_{ardbeg_, ram_, simm_, simm_.size()};
    // the color classic ii's soldered 256 KB
    SonoraVram vramDecode_{ardbeg_, vram_,
                           board_ == Board::ColorClassicII ? SonoraVram::kSolderedSmall
                                                           : SonoraVram::kSoldered};
    CpuIdRegister cpuId_;
    AppleSoundChip sound_{"Ardbeg sound"};
    // ariel, compatible with the AC843, driven as the lc iii's clut (DN)
    Bt478 clut_{"CLUT", 0};
    ClutControl clutControl_;
    ArdbegPwms pwms_;
    mutable std::array<uint8_t, 256u * 3u> resolved_{};
    std::vector<uint32_t> direct_;
    // cuda, a version of the 68HC05 (DN)
    Egret egret_;
    Signal& iicDataLine_ = machine_.addSignal("IIC_DATA", Combine::WiredAnd, true);
    int iicDataDriver_ = iicDataLine_.addDriver();
    Signal& iicClockLine_ = machine_.addSignal("IIC_CLK", Combine::WiredAnd, true);
    int iicClockDriver_ = iicClockLine_.addDriver();
    // the dfac ii at the color classic's address, $6F
    static constexpr uint8_t kDfacIicAddress = 0x6F;
    Dfac2 dfac_{iicDataLine_, iicClockLine_, kDfacIicAddress};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive noDrive_{"no drive", false, false, false};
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
    AdbWire adbWire_{machine_, adbLine_};
    Signal& treqLine_ = machine_.addSignal("/TREQ", Combine::WiredAnd, true);
    int treqDriver_ = 0;
    Signal& byteAckLine_ = machine_.addSignal("/BYTEACK", Combine::Exclusive, true);
    Signal& tipLine_ = machine_.addSignal("/TIP", Combine::Exclusive, true);
    Signal& shiftClockLine_ = machine_.addSignal("Cuda shift clock", Combine::WiredAnd, true);
    int shiftClockDriver_ = 0;
    Signal& shiftDataLine_ = machine_.addSignal("Cuda shift data", Combine::WiredAnd, true);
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
    Signal& pfwLine_ = machine_.addSignal("SHUTDOWN_ENABLE", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    // plugged in, off: the power key starts it (DN)
    PowerSupply supply_{machine_, false};
    Signal& keyboardPowerLine_ = machine_.addSignal("keyboard power", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    M68000 cpu_;
};

// the lc 520 (1993): its own 25 MHz board, cpu id $0100
class MacintoshLC520 : public MacintoshLC520Family {
public:
    explicit MacintoshLC520(RomImage rom, size_t ramBytes = kSolderedRam,
                            size_t vramBytes = kVramSoldered, std::vector<uint8_t> cudaRom = {})
        : MacintoshLC520Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                               Board::Lc520) {}
};

// the lc 550 (1994): the color classic ii's board in the 520's case
class MacintoshLC550 : public MacintoshLC520Family {
public:
    explicit MacintoshLC550(RomImage rom, size_t ramBytes = kSolderedRam,
                            size_t vramBytes = kVramSoldered, std::vector<uint8_t> cudaRom = {})
        : MacintoshLC520Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                               Board::Lc550) {}
};

// the color classic ii (1993): 512 x 384, 256 KB vram plus a simm
class MacintoshColorClassicII : public MacintoshLC520Family {
public:
    static constexpr size_t kVramSoldered = 256u * 1024u;
    static constexpr size_t kVramBytes = kVramSoldered;
    static constexpr size_t kVramSizes[] = {kVramSoldered, kVramSoldered + kVramSimm};
    explicit MacintoshColorClassicII(RomImage rom, size_t ramBytes = kSolderedRam,
                                     size_t vramBytes = kVramSoldered,
                                     std::vector<uint8_t> cudaRom = {})
        : MacintoshLC520Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                               Board::ColorClassicII) {}
};

}  // namespace happymac
