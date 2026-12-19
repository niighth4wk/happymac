// macintosh_iici.hpp - the macintosh iici, september 1989
// references: Macintosh IIci Developer Notes ch. 1-3, 5, appendix A; Guide to the Macintosh Family Hardware 2e ch. 3, 4, 12, figure 3-8

#pragma once

#include <array>
#include <memory>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/bt478.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/controllers/rbv.hpp"
#include "happymac/devices/system/dsack_responder.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {


// the mdu and rbv board: a 25 MHz 68030, one via, three slots (DN ch. 1)
class MacintoshIIci {
public:
    // --- the physical map (DN figure 2-1; GMFH figure 3-8) ---
    static constexpr Address kBankA = 0x00000000;
    static constexpr Address kBankB = 0x04000000;
    // two fixed 64 MB banks (DN)
    static constexpr Address kBankSelect = 0xFC000000;
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;

    // --- i/o selects (GMFH figure 3-8) ---
    static constexpr Address kVia1Base = 0x50000000;
    static constexpr Address kVia2Select = 0x50002000;       // "Reserved"
    static constexpr Address kSccBase = 0x50004000;
    static constexpr Address kScsiDrqBase = 0x50006000;      // "pseudo-DMA with DRQ"
    static constexpr Address kScsiBase = 0x50010000;         // "normal mode"
    static constexpr Address kScsiNoDrqBase = 0x50012000;    // "pseudo-DMA, no DRQ"
    static constexpr Address kAscBase = 0x50014000;
    static constexpr Address kSwimBase = 0x50016000;
    static constexpr Address kVdacBase = 0x50024000;
    static constexpr Address kRbvBase = 0x50026000;
    // the $40000 block repeats: A23-A18 do not select
    static constexpr Address kIoDeviceSelect = 0xFF03E000;
    // the rbv's second block: chip select only
    static constexpr Address kRbvSecondBlock = 0x51000000;

    // 25 MHz (DN; GMFH table 5-3)
    static constexpr Hertz kCpuClock = 25'000'000;
    // the rbv's 15.6672 MHz and the mdu's E clock (GMFH ch. 3)
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr size_t kRomSize = 512u * 1024u;

    // VIA1 port A (GMFH table 4-6); no vOverlay
    enum Via1PortA : unsigned {
        kCpuId0 = 1, kCpuId1 = 2, kVSync = 3, kCpuId2 = 4, kVHeadSel = 5,
        kCpuId3 = 6, kVSccWReq = 7,
    };
    // VIA1 port B (GMFH table 4-14), with the parity bits
    enum Via1PortB : unsigned {
        kRtcData = 0, kRtcClk = 1, kRtcEnb = 2, kVFDBInt = 3, kVFDesk1 = 4,
        kVFDesk2 = 5,
        kParEn = 6,      ///< "/Par.En 0 = parity-checking enabled (Macintosh IIci only)"
        kParErr = 7,     ///< "/Par.Err 0 = parity error (Macintosh IIci only)"
    };

    explicit MacintoshIIci(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u)
        : rom_(std::move(rom)),
          // an unacknowledged address ends in a bus error (GMFH ch. 3)
          machine_("Macintosh IIci", AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          fpu_(Mc68881::Variant::Mc68882),
          cpu_(machine_, M68000::Model::Mc68030) {
        cpu_.attachFloatingPoint(fpu_);
        scsi_.setPseudoDmaHoldoff(true);
        scsi_.setHandshakeAddressBit(10);
        splitRam(ramBytes);
        configureClocks();
        configureWaitStates();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshIIci);
    }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Via& via() { return via1_; }
    Rbv& rbv() { return rbv_; }
    // fit cards in slots $C-$E before power-on; /NMRQ to rbv bits 3-5
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        cards_.fit(machine_, fits, kFirstSlot, kSlots,
                   [this](unsigned i) -> Signal& { return *slotLines_[i]; });
    }
    NuBusCardSet& slotCards() { return cards_; }
    // the parity option: CPU.ID2 reads 1 with it (GMFH table 4-8); before power-on
    // its 9-bit simms hold good parity, so /Par.Err stays high
    void fitParityOption(bool fitted) {
        cpuId2Line_.drive(parityIdDriver_, fitted);
        parityFitted_ = fitted;
    }
    bool parityFitted() const { return parityFitted_; }
    // the built-in connector's monitor, by sense code (DN table 5-1)
    void connectMonitor(const Monitor& m) {
        monitor_ = &m;
        rbv_.setMonitorId(m.standard);
    }
    // whether the supply is on: off 2 ms after /POWEROFF
    bool supplyOn() const { return supply_.on(); }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    RealTimeClock& clockChip() { return rtc_; }
    AdbTransceiver& adb() { return adb_; }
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
    Ram& bankA() { return *bankA_; }
    // bank A, which holds the screen
    Ram& ram() { return *bankA_; }
    Bt478& vdac() { return vdac_; }
    // what the rbv scans out: bank A from 0; null while halted
    const uint8_t* screenPixels() const {
        return rbv_.timing() ? bankA_->data() : nullptr;
    }
    unsigned bitsPerPixel() const { return 1u << (rbv_.monitorRegister() & 3u); }
    unsigned rowBytes() const { return kScreenWidth * bitsPerPixel() / 8; }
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
    // the screen as 0xRRGGBB pixels; empty while halted
    std::vector<uint32_t> frame() const {
        std::vector<uint32_t> out;
        const unsigned height = screenHeight();
        if (height == 0) return out;
        const unsigned depth = bitsPerPixel();
        const size_t stride = rowBytes();
        const uint8_t* palette = paletteForDepth();
        const uint8_t* ram = bankA_->data();
        const size_t size = bankA_->size();
        const unsigned perByte = 8 / depth;
        const uint8_t mask = uint8_t((1u << depth) - 1u);
        out.resize(size_t(kScreenWidth) * height);
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < kScreenWidth; ++x) {
                const size_t at = (size_t(y) * stride + x / perByte) % size;
                const unsigned shift = (perByte - 1 - x % perByte) * depth;
                const unsigned px = (ram[at] >> shift) & mask;
                out[size_t(y) * kScreenWidth + x] =
                    (uint32_t(palette[px * 3]) << 16) |
                    (uint32_t(palette[px * 3 + 1]) << 8) | palette[px * 3 + 2];
            }
        return out;
    }
    unsigned screenWidth() const { return kScreenWidth; }
    unsigned screenHeight() const {
        const Rbv::Timing* t = rbv_.timing();
        return t ? t->visibleLines : 0;
    }
    unsigned long long frameCount() const { return videoFrames_; }
    Ram* bankB() { return bankB_.get(); }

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
        adb_.reset();
    }

    void powerOn() {
        resetDevices();
        // rom at 0 until the first rom-block access (DN ch. 2)
        machine_.decoder().setMode(MapMode::Overlay);
        rtc_.start();
        adb_.start();
        cards_.start();
        tickVerticalBlank();
        rbv_.startVideo(machine_.scheduler(), machine_.clock().masterRate(),
                        [this] { scanOut(); });
        machine_.setResetOutput([this] { resetDevices(); });
        fpu_.reset();
        cpu_.reset();
    }

private:
    // simms per bank: none, or four alike; the smaller in bank A (DN ch. 3)
    void splitRam(size_t total) {
        const size_t mb = 1024u * 1024u;
        static constexpr size_t kBanks[] = {1, 4, 16, 64};
        size_t a = 0, b = 0;
        for (size_t x : kBanks)
            for (size_t y : {size_t(0), size_t(1), size_t(4), size_t(16),
                             size_t(64)})
                if ((x + y) * mb == total && (y == 0 || y >= x) && a == 0) {
                    a = x;
                    b = y;
                }
        if (a == 0) a = total / mb;  // not a real configuration: bank A
        bankA_ = std::make_unique<Ram>("RAM bank A", a * mb);
        if (b != 0) bankB_ = std::make_unique<Ram>("RAM bank B", b * mb);
    }

    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kSystemClock);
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

    // the mdu's cycle lengths (DN appendix A); no burst modelled
    // i/o is /DSACK0; a via access averages 0.5 us (GMFH ch. 4)
    void configureWaitStates() {
        machine_.setWaitStates([this](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            if (block == 0x00000000u)
                return cycle.kind == AccessKind::Write ? 2u : 3u;
            if (block == kBlockRom) return 3u;
            if (block != kBlockIo) return 1u;
            if ((a & kIoDeviceSelect) == kVia1Base) return 13u - 2u;
            // the scc's 2.2 us recovery (GMFH ch. 3, 10)
            if ((a & kIoDeviceSelect) == kSccBase)
                return 1u + sccRecovery_.holdOff(machine_, kCpuClock, 2u + 1u);
            return 1u;
        });
        // wait states pass where they fall, before the device sees it
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        d.leaveOverlayOnAccessWithin(0x40000000, 0x4FFFFFFF);

        // power-up: rom at $00000000-$3FFFFFFF (DN ch. 2)
        DecodeRule overlayRom;
        overlayRom.name = "ROM (power-up map)";
        overlayRom.significant = 0xC0000000;
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // rom through the whole $4xxxxxxx block
        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xF0000000;
        romRule.match = kBlockRom;
        romRule.select = static_cast<Address>(kRomSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        // each bank's simms repeat through its 64 MB (DN ch. 3)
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
        bank("RAM bank A", kBankA, bankA_.get(), bankA_->size());
        // an empty bank: the cycle runs, nothing answers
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
        io("SCC", kSccBase, &scc_, 0x0007, Termination::Dtack);
        // one 53C80 behind three selects; the pseudo-dma ones are /DACK
        io("SCSI", kScsiBase, &scsi_, 0x0270, Termination::Dtack);
        // the handshake window is /DACK plus line 10; only it waits for DRQ
        io("SCSI pseudo-DMA (DRQ)", kScsiDrqBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0600);
        io("SCSI pseudo-DMA", kScsiNoDrqBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0200);
        io("Sound (ASC)", kAscBase, &asc_, 0x1FFF, Termination::Dtack);
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        io("RBV", kRbvBase, &rbv_, 0x1FFF, Termination::Dtack);
        // the Bt478: RS0-RS2 on A2-A4; on D24-D31 (GMFH figure 1-2)
        io("VDAC (Bt478)", kVdacBase, &vdac_, 0x1FFF, Termination::Dtack);

        // the rest of the i/o block is acknowledged with nothing driven
        // the rom reads $50F21C00 before its vectors exist
        DecodeRule rest;
        rest.name = "MDU /DSACK0 (nothing fitted)";
        rest.significant = 0xFF000000;
        rest.match = kBlockIo;
        rest.select = 0;
        rest.modes = MapMode::Any;
        rest.device = &mduAck_;
        rest.portBytes = 1;
        d.addRule(rest);
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    // the monitor on the video connector; the 13-inch rgb unless chosen
    const Monitor* monitor_ = &kMonitor13InchRgb;
    // every supported monitor is 640 wide (DN table 5-2)
    static constexpr unsigned kScreenWidth = 640;

    // the rbv's scan-out: contiguous rows from 0 (DN ch. 3; GMFH ch. 12)
    // unused pixel lines read 1: the driver loads $FE/$FF at one bit
    void scanOut() { ++videoFrames_; }
    static constexpr unsigned kVerticalBlankDivisor = 704u * 370u;
    void tickVerticalBlank() {
        verticalBlankLine_.drive(verticalBlankDriver_, true);
        verticalBlankLine_.drive(verticalBlankDriver_, false);
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kSystemClock) * kVerticalBlankDivisor,
            [this] { tickVerticalBlank(); }, "60.15 Hz");
    }

    void configureWiring() {
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kVSync, syncModemLine_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        via1_.attachPortA(kVSccWReq, sccWReqLine_);
        via1_.attachPortB(kRtcData, rtcDataLine_);
        via1_.attachPortB(kRtcClk, rtcClockLine_);
        via1_.attachPortB(kRtcEnb, rtcEnableLine_);
        via1_.attachPortB(kVFDBInt, adbInterruptLine_);
        via1_.attachPortB(kVFDesk1, adbState0Line_);
        via1_.attachPortB(kVFDesk2, adbState1Line_);
        via1_.attachPortB(kParEn, parityEnableLine_);
        via1_.attachPortB(kParErr, parityErrorLine_);
        via1_.attachCb1(adbClockLine_);
        via1_.attachCb2(adbDataLine_);
        via1_.attachCa1(verticalBlankLine_);
        via1_.attachCa2(oneSecondLine_);
        adb_.attachClock(adbClockLine_);
        adb_.attachData(adbDataLine_);
        adb_.attachState0(adbState0Line_);
        adb_.attachState1(adbState1Line_);
        adb_.attachInterrupt(adbInterruptLine_);
        adb_.addDevice(adbKeyboard_);
        adb_.addDevice(adbMouse_);
        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachData(rtcDataLine_);
        rtc_.attachOneSecond(oneSecondLine_);
        swim_.attachSelect(headSelLine_);
        for (FloppyDrive* drive : {&internalDrive_, &externalDrive_})
            drive->setSelfRegulating(true);
        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA (GMFH ch. 4)
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        // PCLK and both /RTxC at 3.672 MHz (IM III; GMFH ch. 3)
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        rbv_.attachSoundJack(soundJackLine_);
        // v2PowerOff: off 2 ms after /POWEROFF (GMFH table 4-15, ch. 9)
        rbv_.attachPowerOff(powerOffLine_);
        supply_.attachPowerOff(powerOffLine_);
        scsi_.attachInterrupt(scsiInterruptLine_);
        rbv_.attachScsiInterrupt(scsiInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        rbv_.attachSoundInterrupt(ascInterruptLine_);
        // the monitor's sense lines (DN table 5-1)
        rbv_.setMonitorId(monitor_->standard);
        rbv_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        // slots $C-$E are bits 3-5; $9-$B have no connector (GMFH ch. 4)
        for (unsigned i = 0; i < 3; ++i)
            rbv_.attachSlotLine(3 + i, *slotLines_[i]);

        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
        programmersSwitch_.observe([this](bool) { updateInterruptLines(); });
    }

    // VIA1 1, rbv 2, scc 4, switch 7 (GMFH table 3-4)
    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (rbv_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        if (programmersSwitch_.level()) level = 7;
        cpu_.setInterruptLevel(level);
    }

    RomImage rom_;
    Machine machine_;
    std::unique_ptr<Ram> bankA_;
    std::unique_ptr<Ram> bankB_;
    DsackResponder emptyBank_{"RAM bank B (no SIMMs)"};
    DsackResponder mduAck_{"MDU /DSACK0"};
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Rbv rbv_{"RBV"};
    Signal& powerOffLine_ = machine_.addSignal("/POWEROFF", Combine::Exclusive, true);
    PowerSupply supply_{machine_};
    Bt478 vdac_{"VDAC", 2};
    mutable std::array<uint8_t, 256u * 3u> resolved_{};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    // one external drive port, empty (DN ch. 1)
    FloppyDrive externalDrive_{"external drive", false, true};
    Swim swim_{"SWIM", machine_, 9, internalDrive_, externalDrive_};
    RealTimeClock rtc_{"RTC", machine_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    AdbTransceiver adb_{"ADB", machine_};
    AppleSoundChip asc_{"ASC"};
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;

    // the iici's id code; no parity feature (GMFH table 4-8)
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, true);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, true);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, false);
    int parityIdDriver_ = cpuId2Line_.addDriver();
    bool parityFitted_ = false;
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    int verticalBlankDriver_ = verticalBlankLine_.addDriver();
    Signal& adbClockLine_ = machine_.addSignal("ADB clock", Combine::WiredAnd, true);
    Signal& adbDataLine_ = machine_.addSignal("ADB data", Combine::WiredAnd, true);
    Signal& adbState0Line_ = machine_.addSignal("ADB.ST0", Combine::Exclusive, true);
    Signal& adbState1Line_ = machine_.addSignal("ADB.ST1", Combine::Exclusive, true);
    Signal& adbInterruptLine_ = machine_.addSignal("/ADB.INT", Combine::WiredAnd, true);
    // /Par.En idles high: parity off; /Par.Err high
    Signal& parityEnableLine_ = machine_.addSignal("/Par.En", Combine::Exclusive, true);
    Signal& parityErrorLine_ = machine_.addSignal("/Par.Err", Combine::WiredAnd, true);
    // v2SNDEXT: no plug
    Signal& soundJackLine_ = machine_.addSignal("v2SNDEXT", Combine::Exclusive, true);
    int soundJackDriver_ = -1;
    // slots $C-$E (GMFH ch. 4)
    static constexpr unsigned kFirstSlot = 0xC;
    static constexpr unsigned kSlots = 3;
    NuBusCardSet cards_;
    // /NMRQ for $C-$E, idle high
    Signal* slotLines_[3] = {
        &machine_.addSignal("/NMRQ.C", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.D", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.E", Combine::WiredAnd, true),
    };
    unsigned long long videoFrames_ = 0;
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    Signal& ascInterruptLine_ = machine_.addSignal("ASC IRQ", Combine::WiredAnd, true);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& programmersSwitch_ = machine_.addSignal("interrupt switch", Combine::WiredOr);
    Mc68881 fpu_;
    M68000 cpu_;
};

}  // namespace happymac
