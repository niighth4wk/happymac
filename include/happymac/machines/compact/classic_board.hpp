// classic_board.hpp - the 128k, 512k, 512ke and plus board
// references: Inside Macintosh Vol III "The Macintosh Hardware", Vol IV ch. 28; Guide to the Macintosh Family Hardware 2e ch. 3, 6

#pragma once

#include <cstdlib>

#include <memory>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/devices/sound/classic_sound.hpp"
#include "happymac/devices/video/classic_video.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/floppy/iwm.hpp"
#include "happymac/devices/adb/mouse.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/sound/analog_signal_generator.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/adb/keyboard.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/devices/system/via_bus_sync.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// one board, four machines: a spec says which parts are fitted
// rom size, ram rows, the 5380 and the drive's second head differ

// a row of dram, which decides the address map
// one row repeats through the ram space (GMFH figure 3-2)
// a plus's two simm rows make sizes like 2.5 MB
struct RamRow {
    size_t bytes = 0;
    Address base = 0;
    // address lines that select this row
    Address rowSelect = 0;
};

// which parts were fitted
struct ClassicBoardSpec {
    const char* name = "classic Macintosh";
    MachineKind kind = MachineKind::Macintosh128K;

    // the rom decode mask: 64 KB mirrors, 128 KB leaves A17 a hole
    size_t romSize = 64u * 1024u;
    Address romSignificant = 0xF00000;

    // an NCR 5380 on the board (the plus onward)
    bool hasScsi = false;

    // a second head; a 400 KB drive has none
    bool doubleSidedDrive = false;

    // the internal drive is a twiggy, stepped by the iwm
    bool twiggyDrive = false;
    // the seed the rom builds the disk-speed buffer from
    uint8_t diskSpeedSeed = AnalogSignalGenerator::kSeed;

    // the rows of dram that produce the installed size
    std::vector<RamRow> ramRows;
};

class ClassicBoard {
public:
    // four 4 MB blocks: ram, rom, scc, iwm+via (IM III)
    static constexpr Address kBlockRam = 0x000000;
    static constexpr Address kBlockRom = 0x400000;
    // the same block on a board with scsi
    static constexpr Address kBlockRomScsi = 0x400000;
    static constexpr Address kBlockScc  = 0x800000;
    static constexpr Address kBlockIwmVia = 0xC00000;

    // device bases (IM IV ch. 28; IM III summary)
    static constexpr Address kScsiRead  = 0x580000;  ///< scsiRd
    static constexpr Address kScsiWrite = 0x580001;  ///< scsiWr
    static constexpr Address kSccRead   = 0x9FFFF8;  ///< sccRBase
    static constexpr Address kSccWrite  = 0xBFFFF9;  ///< sccWBase
    static constexpr Address kIwmBase   = 0xDFE1FF;  ///< dBase, lower byte of the bus
    static constexpr Address kViaBase   = 0xEFE1FE;  ///< vBase, upper byte of the bus

    // scsi registers at $580drn: d DACK, r register, n write (IM IV)
    static constexpr Address scsiRegister(unsigned reg, bool write,
                                          bool dack = false) {
        return kScsiRead
             | (static_cast<Address>(dack) << 9)
             | ((static_cast<Address>(reg) & 7u) << 4)
             | static_cast<Address>(write);
    }

    // scc register offsets from either base (IM III)
    static constexpr Address kSccOffsetChannelBControl = 0;
    static constexpr Address kSccOffsetChannelAControl = 2;
    static constexpr Address kSccOffsetChannelBData    = 4;
    static constexpr Address kSccOffsetChannelAData    = 6;

    // via port assignments (IM III; GMFH table 4-11)
    // IM III's register A table is misaligned; its prose is followed
    enum PortA : unsigned {
        kVSound0 = 0, kVSound1 = 1, kVSound2 = 2,  ///< sound volume, 111 = maximum
        kVSndPg2 = 3,      ///< 0 = alternate sound buffer
        kVOverlay = 4,     ///< ROM low-memory overlay
        kVHeadSel = 5,     ///< disk SEL line
        kVPage2 = 6,       ///< 0 = alternate screen buffer
        kVSccWReq = 7,     ///< SCC wait/request, an input
    };
    enum PortB : unsigned {
        kRtcData = 0, kRtcClk = 1, kRtcEnb = 2,
        kVSw = 3,          ///< 0 = mouse switch down, an input
        kVX2 = 4,          ///< mouse X quadrature, an input
        kVY2 = 5,          ///< mouse Y quadrature, an input
        kVH4 = 6,          ///< 0 = beam in the display portion of a line, an input
        kVSndEnb = 7,      ///< 0 = sound enabled
    };

    // via and iwm registers 512 bytes apart: A12-A9
    static constexpr Address kRegisterStride = 512;
    // the rom's base (GMFH ch. 3)
    static constexpr Address kRomBase = 0x400000;
    static constexpr Address kRamSpaceMask = 0xC00000;  ///< A23-A22 select RAM space

    // the pals: /DTACK below $E00000, /VPA above (GMFH ch. 3)
    static constexpr Address kVpaRegionBase = 0xE00000;

    // 7.8336 MHz (GMFH)
    static constexpr Hertz kCpuClock = rate::kCpu68000Plus;
    // 15.6672 MHz (IM III)
    static constexpr Hertz kDotClock = rate::kDotClock;
    // 3.672 MHz (GMFH)
    static constexpr Hertz kSccClock = rate::kScc;

    // the size comes from the rows, never passed separately
    ClassicBoard(ClassicBoardSpec spec, RomImage rom)
        : spec_(std::move(spec)),
          rom_(std::move(rom)),
          machine_(spec_.name, AddressDecoder::Unmapped::AcknowledgeUndriven),
          ram_("RAM", installedRam(spec_.ramRows)),
          romDevice_("ROM", rom_.bytes()),
          internalDrive_("internal drive", true, spec_.doubleSidedDrive),
          externalDrive_("external drive", false, spec_.doubleSidedDrive),
          cpu_(machine_) {
        if (spec_.twiggyDrive) internalDrive_.fitTwiggy();
        configureClocks();
        configureDecoder();
        configureViaWiring();
    }

    static size_t installedRam(const std::vector<RamRow>& rows) {
        size_t total = 0;
        for (const RamRow& row : rows) total += row.bytes;
        return total;
    }

    const MachineProfile& profile() const { return profileFor(spec_.kind); }
    const ClassicBoardSpec& spec() const { return spec_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
    // the scc's interrupt line
    Signal& sccInterrupt() { return sccInterrupt_; }
    // the programmer's interrupt switch
    Signal& programmersSwitch() { return programmersSwitch_; }

    ClassicVideo& video() { return video_; }
    ClassicSound& sound() { return sound_; }
    Via& via() { return via_; }
    Iwm& iwm() { return iwm_; }
    MacintoshKeyboard& keyboard() { return keyboard_; }
    RealTimeClock& clockChip() { return rtc_; }
    Scc& scc() { return scc_; }
    Mouse& mouse() { return mouse_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    FloppyDrive* extraFloppyDrive(unsigned i) { return i == 0 ? &externalDrive_ : nullptr; }
    // the scsi bus, or null on a board without a 5380
    ScsiBus* scsiBusOrNull() { return spec_.hasScsi ? &scsiBus_ : nullptr; }

    // the parts, built either way; scsiBusOrNull says if decoded
    Ncr5380& scsi() { return scsi_; }
    ScsiBus& scsiBus() { return scsiBus_; }

    // --- what the user does to it ---

    // a key, by the transition code on this machine's wire
    void key(uint8_t transitionCode, bool down) {
        keyboard_.key(transitionCode, down);
    }
    void moveMouse(int dx, int dy) { mouse_.move(dx, dy); }
    void setMouseButton(bool down) { mouse_.setButton(down); }

    // a pulse on the RESET line: every chip on the board sees it
    // drives, mouse, keyboard and clock are not on it
    void resetDevices() {
        via_.reset(true);
        via_.reset(false);
        iwm_.reset(true);
        iwm_.reset(false);
        // a chip not on the board has no reset
        if (spec_.hasScsi) {
            scsi_.reset(true);
            scsi_.reset(false);
        }
        scc_.reset(true);
        scc_.reset(false);
    }

    void powerOn() {
        // the via releases its pins; the pull-up selects the overlay (GMFH ch. 6)
        resetDevices();
        // the video generator has no reset input
        video_.start();
        // the clock runs on its own battery
        rtc_.start();
        // the mouse's wheels turn whenever it is plugged in
        mouse_.start();
        // a keyboard listens as soon as it is plugged in
        keyboard_.reset();
        keyboard_.start();
        // the RESET instruction reaches the chips inside the case
        machine_.setResetOutput([this] { resetDevices(); });
        cpu_.reset();
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kDotClock);
        machine_.clock().addDomain(kSccClock);
        // the cable gets a clock: polled reads need the gap between bytes
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        configureWaitStates();
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
        // no /BERR on the classic macintosh (GMFH ch. 3)
        machine_.setBusWatchdog(Machine::kNoWatchdog);
    }

    // which via port bit is wired to what
    void configureViaWiring() {
        via_.attachPortA(kVSound0, sound_.volumeBit(0));
        via_.attachPortA(kVSound1, sound_.volumeBit(1));
        via_.attachPortA(kVSound2, sound_.volumeBit(2));
        via_.attachPortA(kVSndPg2, sound_.soundPage());
        via_.attachPortA(kVOverlay, overlayLine_);
        via_.attachPortA(kVHeadSel, headSelLine_);
        via_.attachPortA(kVPage2, video_.screenPage());
        via_.attachPortA(kVSccWReq, sccWReqLine_);

        via_.attachPortB(kRtcData, rtcDataLine_);
        via_.attachPortB(kRtcClk, rtcClockLine_);
        via_.attachPortB(kRtcEnb, rtcEnableLine_);
        via_.attachPortB(kVSw, mouseSwitchLine_);
        via_.attachPortB(kVX2, mouseX2Line_);
        via_.attachPortB(kVY2, mouseY2Line_);
        via_.attachPortB(kVH4, video_.horizontalBlanking());
        via_.attachPortB(kVSndEnb, sound_.soundDisable());

        // the pcr's fields: vbl on CA1, one-second CA2, keyboard CB1/CB2 (IM III)
        via_.attachCa1(video_.verticalBlanking());
        via_.attachCa2(oneSecondLine_);
        via_.attachCb1(keyboardClockLine_);
        via_.attachCb2(keyboardDataLine_);
        keyboard_.attachClock(keyboardClockLine_);
        keyboard_.attachData(keyboardDataLine_);

        // mouse X1/Y1 to the scc's DCD inputs, X2/Y2 to the via (IM III)
        scc_.attachDataCarrierDetect(Scc::kChannelA, mouseX1_);
        scc_.attachDataCarrierDetect(Scc::kChannelB, mouseY1_);
        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA (GMFH ch. 4)
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        // PCLK and both /RTxC at 3.672 MHz (IM III; GMFH ch. 3)
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        mouse_.attachXInterrupt(mouseX1_);
        mouse_.attachYInterrupt(mouseY1_);
        mouse_.attachXQuadrature(mouseX2Line_);
        mouse_.attachYQuadrature(mouseY2Line_);
        mouse_.attachButton(mouseSwitchLine_);

        // the rtc: three port B bits and a one-second line (IM III)
        rtc_.attachData(rtcDataLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachOneSecond(oneSecondLine_);

        // the asg reads the disk-speed buffer and sets drive speed (IM III)
        // the drive is handed a frame's mean, once a frame
        video_.verticalBlanking().observe([this](bool blanking) {
            if (!blanking) return;
            // bytes are shift-register states; the asg makes widths
            const unsigned width =
                AnalogSignalGenerator::level(sound_.diskSpeed(), spec_.diskSpeedSeed);
            internalDrive_.setSpeedControl(width);
            externalDrive_.setSpeedControl(width);
        });

        // SEL comes from the via's vHeadSel (IM III)
        iwm_.attachSelect(headSelLine_);

        // VIA on /IPL0, SCC on /IPL1, switch on /IPL2 (GMFH table 3-1)
        via_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
        programmersSwitch_.observe([this](bool) { updateInterruptLines(); });
    }

    // the pals drop /IPL0 while /IPL1 is asserted (GMFH)
    void updateInterruptLines() {
        const bool ipl1 = sccInterrupt_.level();
        const bool ipl2 = programmersSwitch_.level();
        const bool ipl0 = via_.interruptRequest().level() && !ipl1;
        cpu_.setInterruptLevel((ipl0 ? 1u : 0u) | (ipl1 ? 2u : 0u) |
                               (ipl2 ? 4u : 0u));
    }

    // a scsi access costs three wait states
    // from IM IV's 312K bytes/s blind rate: 25 cycles a byte
    static constexpr unsigned kScsiWaitStates = 3;

    // a via access is an m6800 cycle: it waits for e (MC68000UM app. B)
    static constexpr Hertz kEClock = kCpuClock / 10;   // one-tenth of the system clock
    static constexpr unsigned kBusCycleClocks68000 = 4;   // MC68000UM 8.1

    void configureWaitStates() {
        machine_.setWaitStates([this](const BusCycle& cycle) -> unsigned {
            // the via's block, A23-A21 = 111; an autovector is not timed here
            if ((cycle.address & 0x00E00000u) == 0x00E00000u && cycle.kind != AccessKind::InterruptAck)
                return viaSync_.holdOff(machine_, kCpuClock, kEClock, kBusCycleClocks68000);
            return spec_.hasScsi && (cycle.address & 0x00F80000u) == 0x00580000u
                       ? kScsiWaitStates
                       : 0u;
        });
        // wait states pass where they fall, before the device sees it
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();

        // the overlay: rom at 0 for the reset vectors (GMFH ch. 3; IM III)
        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xFE0000;  // A23-A17 must be zero
        overlayRom.match = 0x000000;
        overlayRom.select = static_cast<Address>(spec_.romSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // rom also at $400000 in the overlay map (GMFH ch. 6)
        // a 64 KB rom repeats, so $420000 and $440000 read alike
        DecodeRule romRule;
        romRule.name = "ROM";
        // A23-A20 select; a 128 KB rom also needs A17 low
        romRule.significant = spec_.romSignificant;
        romRule.match = kRomBase;
        romRule.select = static_cast<Address>(spec_.romSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        // $FFFFF0-$FFFFFF asserts /VPA: autovectored interrupts (GMFH ch. 3)
        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/VPA)";
        autovectorRule.significant = 0xFFFFF0;
        autovectorRule.match = 0xFFFFF0;
        autovectorRule.select = 0x00000E;   // A3-A1 carry the interrupt level
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        d.addRule(autovectorRule);

        // in the overlay map ram appears at $600000-$7FFFFF (GMFH figure 3-2)
        // A21 is high there, so 2.5 or 4 MB shows only the upper row
        for (const RamRow& row : spec_.ramRows) {
            if (row.rowSelect & 0x600000 & ~row.base) continue;
            DecodeRule overlayRam;
            overlayRam.name = "RAM (overlay)";
            overlayRam.significant = 0xE00000 | row.rowSelect;
            overlayRam.match = 0x600000 | row.base;
            overlayRam.select = static_cast<Address>(row.bytes - 1);
            overlayRam.deviceOffset = row.base;
            overlayRam.modes = MapMode::Overlay;
            overlayRam.device = &ram_;
            d.addRule(overlayRam);
        }

        // the via: top block, A21 tells it from the iwm; /VPA (GMFH ch. 3)
        DecodeRule viaRule;
        viaRule.name = "VIA";
        viaRule.significant = 0xE00000;      // A23-A21 = 111
        viaRule.match = 0xE00000;
        viaRule.select = 0x001E00;           // A12-A9 carry RS3-RS0
        viaRule.modes = MapMode::Any;
        viaRule.device = &via_;
        viaRule.termination = Termination::Vpa;
        d.addRule(viaRule);

        // the scc: A2-A1 the port, A0 the direction (IM III)
        DecodeRule sccRule;
        sccRule.name = "SCC";
        sccRule.significant = kRamSpaceMask;   // A23-A22 = 10 selects the block
        sccRule.match = kBlockScc;
        sccRule.select = 0x000007;             // A2-A1 the port, A0 the parity
        sccRule.modes = MapMode::Any;
        sccRule.device = &scc_;
        d.addRule(sccRule);

        // the 5380 at $580drn: register A6-A4, DACK A9 (IM IV ch. 28)
        // A0 is the direction; no 5380, no rule
        if (spec_.hasScsi) {
            DecodeRule scsiRule;
            scsiRule.name = "SCSI";
            scsiRule.significant = 0xF80000;   // A23-A19 select the block
            scsiRule.match = 0x580000;
            scsiRule.select = 0x000270;        // DACK in A9, register in A6-A4
            scsiRule.modes = MapMode::Any;
            scsiRule.device = &scsi_;
            d.addRule(scsiRule);
        }

        // the iwm: A21 low, soft switches 512 bytes apart; /DTACK
        DecodeRule iwmRule;
        iwmRule.name = "IWM";
        iwmRule.significant = 0xE00000;      // A23-A21 = 110
        iwmRule.match = 0xC00000;
        iwmRule.select = 0x001E00;           // A12-A9 choose the soft switch
        iwmRule.modes = MapMode::Any;
        iwmRule.device = &iwm_;
        d.addRule(iwmRule);

        // the overlay line drives the pals' map
        overlayLine_.observe([this](bool asserted) {
            machine_.decoder().setMode(asserted ? MapMode::Overlay
                                                : MapMode::Normal);
        });
        // observers fire on change: adopt the present level
        machine_.decoder().setMode(overlayLine_.level() ? MapMode::Overlay
                                                        : MapMode::Normal);

        // one rule per row; a narrower row repeats (GMFH figure 3-2)
        for (const RamRow& row : spec_.ramRows) {
            DecodeRule ramRule;
            ramRule.name = "RAM";
            ramRule.significant = kRamSpaceMask | row.rowSelect;
            ramRule.match = kBlockRam | row.base;
            ramRule.select = static_cast<Address>(row.bytes - 1);
            ramRule.deviceOffset = row.base;
            ramRule.modes = MapMode::Normal;
            ramRule.device = &ram_;
            d.addRule(ramRule);
        }
    }

    ClassicBoardSpec spec_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    ClassicVideo video_{machine_, ram_};
    ClassicSound sound_{machine_, ram_, video_};
    // the via's clock is the 68000's E: cpu clock / 10 (MC68000UM 3.7)
    Via via_{"VIA", machine_, kCpuClock / 10, 9};
    ViaBusSync viaSync_;
    // one internal drive and an empty external port
    FloppyDrive internalDrive_;
    FloppyDrive externalDrive_;
    Iwm iwm_{"IWM", machine_, 9, internalDrive_, externalDrive_};
    RealTimeClock rtc_{"RTC", machine_};
    // built on every board, decoded only where fitted
    ScsiBus scsiBus_;
    // register selects A6-A4, DACK A9 (IM IV ch. 28)
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    // A2-A1 select the port
    Scc scc_{"SCC", 1};
    Mouse mouse_{"mouse", machine_};
    MacintoshKeyboard keyboard_{"keyboard", machine_};
    Signal& mouseX1_ = machine_.addSignal("mouse X1", Combine::Exclusive);
    Signal& mouseY1_ = machine_.addSignal("mouse Y1", Combine::Exclusive);
    // the board holds overlay high until the reset handler pulls it low
    Signal& overlayLine_ = machine_.addSignal("vOverlay", Combine::Exclusive, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    // vSCCWrReq: the scc's /W/REQ lines wired together, idle high (GMFH ch. 4)
    // the disk driver polls it; WR1 resets to request inactive
    Signal& sccWReqLine_ =
        machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& mouseSwitchLine_ = machine_.addSignal("vSW", Combine::Exclusive);
    Signal& mouseX2Line_ = machine_.addSignal("vX2", Combine::Exclusive);
    Signal& mouseY2Line_ = machine_.addSignal("vY2", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    // the keyboard wires: 47 k pull-ups, wired-and (GMFH ch. 7)
    Signal& keyboardClockLine_ =
        machine_.addSignal("keyboard clock", Combine::WiredAnd, true);
    Signal& keyboardDataLine_ =
        machine_.addSignal("keyboard data", Combine::WiredAnd, true);
    // /IPL1, driven by the scc (GMFH)
    Signal& sccInterrupt_ = machine_.addSignal("/IPL1 (SCC)", Combine::WiredOr);
    // /IPL2, the programmer's switch: level 4, maskable (GMFH)
    Signal& programmersSwitch_ =
        machine_.addSignal("/IPL2 (programmer's switch)", Combine::WiredOr);
    M68000 cpu_;
};

}  // namespace happymac
