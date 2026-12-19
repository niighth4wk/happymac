// macintosh_se.hpp - the macintosh se, se fdhd and classic board
// references: Guide to the Macintosh Family Hardware 2e ch. 3, 4, 8, figure 3-3, tables 4-3, 4-12; Macintosh Classic Developer Note

#pragma once

#include <memory>
#include <vector>

#include "happymac/core/address_decoder.hpp"
#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/sound/classic_sound.hpp"
#include "happymac/devices/sound/analog_signal_generator.hpp"
#include "happymac/devices/video/classic_video.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/floppy/iwm.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/signal.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/system/via_bus_sync.hpp"

namespace happymac {

// the plus's parts around a new board: the BBU and GLU
// the overlay leaves on an access to $400000-$5FFFFF
// new via wiring, adb input, a 256 KB rom
class MacintoshSE {
public:
    // GMFH figure 3-3, the normal map, in blocks
    static constexpr Address kRomBase = 0x400000;
    static constexpr size_t kRomSize = 256 * 1024;
    static constexpr Address kScsiBase = 0x580000;
    static constexpr Address kSccReadBase = 0x900000;
    static constexpr Address kSccWriteBase = 0xB00000;
    static constexpr Address kIwmBase = 0xD00000;
    static constexpr Address kViaBase = 0xE80000;
    static constexpr Address kAutovectorBase = 0xFFFFF0;

    // the BBU leaves the overlay on the first rom-range access
    static constexpr Address kOverlayExitLow = 0x400000;
    static constexpr Address kOverlayExitHigh = 0x5FFFFF;

    // power-up ram at $600000 (figure 3-3)
    static constexpr Address kOverlayRamBase = 0x600000;

    // /DTACK below $E00000, /VPA above (GMFH ch. 3)
    // the text layer's $OFFFFF is read as $DFFFFF
    static constexpr Address kVpaRegionBase = 0xE00000;

    // the BBU makes the cpu and scc clocks (GMFH ch. 3)
    static constexpr Hertz kCpuClock = rate::kCpu68000Plus;
    static constexpr Hertz kDotClock = rate::kDotClock;
    static constexpr Hertz kSccClock = rate::kScc;

    // VIA port A (GMFH table 4-3); bits 4 and 3 are the se's
    enum PortA : unsigned {
        kVSound0 = 0, kVSound1 = 1, kVSound2 = 2,
        kVSync = 3,      ///< "1 = synchronous modem support, channel A"
        kVDriveSel = 4,  ///< "0 = upper internal floppy disk drive, 1 = lower"
        kVHeadSel = 5,
        kVPage2 = 6,
        kVSccWReq = 7,
    };

    // VIA port B (GMFH table 4-12)
    enum PortB : unsigned {
        kRtcData = 0, kRtcClk = 1, kRtcEnb = 2,
        kVFDBInt = 3,   ///< "0 = ADB interrupt"
        kVFDesk1 = 4,   ///< "ADB state input 0 (ST0)"
        kVFDesk2 = 5,   ///< "ADB state input 1 (ST1)"
        kVScsiIrqEnable = 6,  ///< "0 = SCSI IRQ interrupt enabled"
        kVSndEnb = 7,
    };

    // via and iwm registers 512 bytes apart
    static constexpr Address kRegisterStride = 512;

    static constexpr Address scsiRegister(unsigned reg, bool write,
                                          bool dack = false) {
        return kScsiBase + (dack ? 0x200 : 0) +
               (static_cast<Address>(reg & 7u) << 4) + (write ? 1u : 0u);
    }

    // the se has an IWM, the se fdhd a SWIM
    enum class FloppyController { Iwm, Swim };

    // the boards on this design (Classic DN)
    enum class Board { SE, Classic };

    MacintoshSE(RomImage rom, size_t ramBytes,
                FloppyController controller = FloppyController::Iwm,
                const char* name = "Macintosh SE", Board board = Board::SE)
        : controller_(controller),
          board_(board),
          rom_(std::move(rom)),
          machine_(name, AddressDecoder::Unmapped::AcknowledgeUndriven),
          ram_("RAM", ramBytes),
          romDevice_("ROM", rom_.bytes()),
          cpu_(machine_) {
        configureClocks();
        configureDecoder(ramBytes);
        configureWaitStates();
        configureViaWiring();

        // pseudo-dma: the BBU holds /DTACK until DRQ (GMFH ch. 3)
        scsi_.setPseudoDmaHoldoff(true);

        // a cycle not ended in 265 ms gets /BERR
        machine_.setBusWatchdog(machine_.clock().masterRate() / 1000 *
                                kBusWatchdogMilliseconds);

        // the classic has no upper bay (its DN)
        if (board_ == Board::Classic) upperDrive_.setConnected(false);

        // the classic's PA0 reads high released; low means a test fixture
        // an NMOS 6522 has port A pull-ups (W65C22 figure 3-8), or the board
        if (board_ == Board::Classic) sound_.volumeBit(0).setIdleLevel(true);
    }

    // 265 ms (GMFH ch. 3)
    static constexpr unsigned kBusWatchdogMilliseconds = 265;

    const MachineProfile& profile() const {
        // the se fdhd is this board with the swim
        return profileFor(board_ == Board::Classic             ? MachineKind::MacintoshClassic
                          : controller_ == FloppyController::Swim ? MachineKind::MacintoshSeFdhd
                                                                  : MachineKind::MacintoshSE);
    }
    Board board() const { return board_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
    ClassicVideo& video() { return video_; }
    ClassicSound& sound() { return sound_; }
    Via& via() { return via_; }
    Iwm& iwm() { return swim_.iwm(); }
    // the swim, or null on a plain se
    Swim* swim() {
        return controller_ == FloppyController::Swim ? &swim_ : nullptr;
    }
    bool hasSwim() const { return controller_ == FloppyController::Swim; }
    Ncr5380& scsi() { return scsi_; }
    RealTimeClock& clockChip() { return rtc_; }
    Scc& scc() { return scc_; }
    ScsiBus& scsiBus() { return scsiBus_; }
    // the scsi bus a disk attaches to
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    Signal& sccInterrupt() { return sccInterrupt_; }
    Signal& programmersSwitch() { return programmersSwitch_; }
    AdbTransceiver& adb() { return adb_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }

    // vDriveSel chooses between the two internal bays (GMFH table 4-3)
    FloppyDrive& lowerDrive() { return lowerDrive_; }
    FloppyDrive& upperDrive() { return upperDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    // the classic's one extra position is the port
    FloppyDrive* extraFloppyDrive(unsigned i) {
        if (board_ == Board::Classic) return i == 0 ? &externalDrive_ : nullptr;
        return i == 0 ? &upperDrive_ : i == 1 ? &externalDrive_ : nullptr;
    }
    // the drive --floppy means, and the boot drive
    FloppyDrive& internalDrive() { return lowerDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }

    // how often vDriveSel moved, and with a disk turning
    unsigned long long driveSelectChanges() const {
        return driveSelectChanges_;
    }
    unsigned long long driveSelectChangesWhileSpinning() const {
        return driveSelectChangesWhileSpinning_;
    }

    // --- what the user does to it ---

    // an adb keyboard carries the event manager's code: undo the doubling
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    void resetDevices() {
        via_.reset(true);
        via_.reset(false);
        swim_.reset(true);
        swim_.reset(false);
        scsi_.reset(true);
        scsi_.reset(false);
        scc_.reset(true);
        scc_.reset(false);
        adb_.reset();
        // reset puts the BBU in the overlay map (GMFH ch. 6)
        machine_.decoder().setMode(MapMode::Overlay);
    }

    void powerOn() {
        resetDevices();
        // the video generator has no reset input
        video_.start();
        // the clock runs on its own battery
        rtc_.start();
        // the adb transceiver idles in state 3
        adb_.start();
        // the RESET instruction reaches the BBU too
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
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
    }

    // a row of ram: two rows, as the plus
    struct RamRow {
        Address base;
        Address rowSelect;
        size_t bytes;
    };

    std::vector<RamRow> ramRows(size_t bytes) const {
        if (board_ == Board::Classic) return classicRamRows(bytes);
        return seRamRows(bytes);
    }

    // the classic's memory: board, card, then simms from $200000
    // where smaller configurations repeat is not stated
    static std::vector<RamRow> classicRamRows(size_t bytes) {
        std::vector<RamRow> rows;
        switch (bytes) {
            case 1024u * 1024:                      // the board alone
                rows.push_back({0x000000, 0x000000, 1024u * 1024});
                break;
            case 2048u * 1024:                      // board and card
                rows.push_back({0x000000, 0x100000, 1024u * 1024});
                rows.push_back({0x100000, 0x100000, 1024u * 1024});
                break;
            case 2560u * 1024:                      // and two 256 KB SIMMs
                rows.push_back({0x000000, 0x300000, 1024u * 1024});
                rows.push_back({0x100000, 0x300000, 1024u * 1024});
                rows.push_back({0x200000, 0x200000, 512u * 1024});
                break;
            case 4096u * 1024:                      // and two 1 MB SIMMs
                rows.push_back({0x000000, 0x300000, 1024u * 1024});
                rows.push_back({0x100000, 0x300000, 1024u * 1024});
                rows.push_back({0x200000, 0x200000, 2048u * 1024});
                break;
            default:
                rows.push_back({0x000000, 0x000000, bytes});
                break;
        }
        return rows;
    }

    static std::vector<RamRow> seRamRows(size_t bytes) {
        // two simms are one row, four are two (GMFH ch. 5)
        // a one-row board repeats through 4 MB; the rom saves at $3FFC80
        std::vector<RamRow> rows;
        switch (bytes) {
            case 512u * 1024:                       // one row, 256K-bit
                rows.push_back({0x000000, 0x000000, 512u * 1024});
                break;
            case 1024u * 1024:                      // two rows, 256K-bit
                rows.push_back({0x000000, 0x080000, 512u * 1024});
                rows.push_back({0x080000, 0x080000, 512u * 1024});
                break;
            case 2048u * 1024:                      // one row, 1M-bit
                rows.push_back({0x000000, 0x000000, 2048u * 1024});
                break;
            case 2560u * 1024:                      // 1M-bit row, then 256K-bit
                // A21 picks the row; the 512 KB row repeats in its half
                rows.push_back({0x000000, 0x200000, 2048u * 1024});
                rows.push_back({0x200000, 0x200000, 512u * 1024});
                break;
            case 4096u * 1024:
                rows.push_back({0x000000, 0x200000, 2048u * 1024});
                rows.push_back({0x200000, 0x200000, 2048u * 1024});
                break;
            default:
                rows.push_back({0x000000, 0x000000, bytes});
                break;
        }
        return rows;
    }

    // the rom's lines: A17-A0 for the se, A18-A0 for the classic
    Address romSelect() const {
        return static_cast<Address>(rom_.bytes().size() - 1);
    }

    // the scc's 2.2 us recovery from the BBU (GMFH ch. 10)
    static constexpr unsigned kBusCycleClocks68000 = 4;   ///< MC68000UM 8.1
    void configureWaitStates() {
        machine_.setWaitStates([this](const BusCycle& cycle) -> unsigned {
            // a via access is an m6800 cycle: it waits for e (MC68000UM app. B)
            if ((cycle.address & 0xF80000u) == kViaBase && cycle.kind != AccessKind::InterruptAck)
                return viaSync_.holdOff(machine_, kCpuClock, kCpuClock / 10, kBusCycleClocks68000);
            const Address a = cycle.address & 0xF00000u;
            if (a != kSccReadBase && a != kSccWriteBase) return 0u;
            return sccRecovery_.holdOff(machine_, kCpuClock, kBusCycleClocks68000);
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder(size_t ramBytes) {
        auto& d = machine_.decoder();

        // the BBU watches the bus for the overlay exit
        d.leaveOverlayOnAccessWithin(kOverlayExitLow, kOverlayExitHigh);

        // power-up rom image at $000000, repeated to $100000 (figure 3-3)
        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        // A23-A20 zero, A19-A18 not examined
        overlayRom.significant = 0xF00000;
        overlayRom.match = 0x000000;
        overlayRom.select = romSelect();
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // rom at its base in both maps, repeated to $4FFFFF
        // a 256 KB rom has no A17 hole, unlike the plus's
        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xF00000;
        romRule.match = kRomBase;
        romRule.select = romSelect();
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        // $FFFFF0-$FFFFFF asserts /VPA: autovectored interrupts
        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/VPA)";
        autovectorRule.significant = 0xFFFFF0;
        autovectorRule.match = kAutovectorBase;
        autovectorRule.select = 0x00000E;
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);

        // power-up ram at $600000: only the upper row on 2.5 or 4 MB
        // A21 is high there, so a row wanting it low is never selected
        for (const RamRow& row : ramRows(ramBytes)) {
            if (row.rowSelect & kOverlayRamBase & ~row.base) continue;
            DecodeRule overlayRam;
            overlayRam.name = "RAM (overlay)";
            overlayRam.significant = 0xE00000 | row.rowSelect;
            overlayRam.match = kOverlayRamBase | row.base;
            overlayRam.select = static_cast<Address>(row.bytes - 1);
            overlayRam.deviceOffset = row.base;
            overlayRam.modes = MapMode::Overlay;
            overlayRam.device = &ram_;
            d.addRule(overlayRam);
        }

        // the via above $E00000: /VPA
        DecodeRule viaRule;
        viaRule.name = "VIA";
        viaRule.significant = 0xF80000;
        viaRule.match = kViaBase;
        viaRule.select = 0x001E00;
        viaRule.modes = MapMode::Any;
        viaRule.termination = Termination::Vpa;
        viaRule.device = &via_;
        d.addRule(viaRule);

        DecodeRule sccReadRule;
        sccReadRule.name = "SCC (read)";
        sccReadRule.significant = 0xF00000;
        sccReadRule.match = kSccReadBase;
        sccReadRule.select = 0x000006;
        sccReadRule.modes = MapMode::Any;
        sccReadRule.device = &scc_;
        d.addRule(sccReadRule);

        DecodeRule sccWriteRule;
        sccWriteRule.name = "SCC (write)";
        sccWriteRule.significant = 0xF00000;
        sccWriteRule.match = kSccWriteBase;
        sccWriteRule.select = 0x000006;
        sccWriteRule.modes = MapMode::Any;
        sccWriteRule.device = &scc_;
        d.addRule(sccWriteRule);

        // register selects A6-A4, DACK A9
        DecodeRule scsiRule;
        scsiRule.name = "SCSI";
        scsiRule.significant = 0xF80000;
        scsiRule.match = kScsiBase;
        scsiRule.select = 0x000271;
        scsiRule.modes = MapMode::Any;
        scsiRule.device = &scsi_;
        d.addRule(scsiRule);

        DecodeRule iwmRule;
        iwmRule.name = controller_ == FloppyController::Swim ? "SWIM" : "IWM";
        iwmRule.significant = 0xF00000;
        iwmRule.match = kIwmBase;
        iwmRule.select = 0x001E00;
        iwmRule.modes = MapMode::Any;
        iwmRule.device = controller_ == FloppyController::Swim
                             ? static_cast<Device*>(&swim_)
                             : static_cast<Device*>(&swim_.iwm());
        d.addRule(iwmRule);

        for (const RamRow& row : ramRows(ramBytes)) {
            DecodeRule ramRule;
            ramRule.name = "RAM";
            ramRule.significant = 0xC00000 | row.rowSelect;
            ramRule.match = row.base;
            ramRule.select = static_cast<Address>(row.bytes - 1);
            ramRule.deviceOffset = row.base;
            ramRule.modes = MapMode::Normal;
            ramRule.device = &ram_;
            d.addRule(ramRule);
        }
    }

    void configureViaWiring() {
        // table 4-3: classic bits, plus vDriveSel and vSync
        via_.attachPortA(kVSound0, sound_.volumeBit(0));
        via_.attachPortA(kVSound1, sound_.volumeBit(1));
        via_.attachPortA(kVSound2, sound_.volumeBit(2));
        // one sound buffer: no vSndPg2 to select with
        sound_.setHasAlternateBuffer(false);
        via_.attachPortA(kVSync, syncModemLine_);
        via_.attachPortA(kVDriveSel, driveSelLine_);
        via_.attachPortA(kVHeadSel, headSelLine_);
        via_.attachPortA(kVPage2, video_.screenPage());
        via_.attachPortA(kVSccWReq, sccWReqLine_);

        // table 4-12: the rtc's lines survive from the plus
        via_.attachPortB(kRtcData, rtcDataLine_);
        via_.attachPortB(kRtcClk, rtcClockLine_);
        via_.attachPortB(kRtcEnb, rtcEnableLine_);
        via_.attachPortB(kVFDBInt, adbInterruptLine_);
        via_.attachPortB(kVFDesk1, adbState0Line_);
        via_.attachPortB(kVFDesk2, adbState1Line_);
        via_.attachPortB(kVScsiIrqEnable, scsiIrqEnableLine_);
        via_.attachPortB(kVSndEnb, sound_.soundDisable());

        // vbl and one-second as before; CB1/CB2 carry adb
        via_.attachCa1(video_.verticalBlanking());
        via_.attachCa2(oneSecondLine_);
        via_.attachCb1(adbClockLine_);
        via_.attachCb2(adbDataLine_);
        adb_.attachClock(adbClockLine_);
        adb_.attachData(adbDataLine_);
        adb_.attachState0(adbState0Line_);
        adb_.attachState1(adbState1Line_);
        adb_.attachInterrupt(adbInterruptLine_);
        adb_.addDevice(adbKeyboard_);
        adb_.addDevice(adbMouse_);

        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA (GMFH ch. 4)
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        // PCLK and both /RTxC at 3.672 MHz (IM III; GMFH ch. 3)
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachData(rtcDataLine_);
        rtc_.attachOneSecond(oneSecondLine_);
        swim_.attachSelect(headSelLine_);

        // the GLU routes /ENBL1 by vDriveSel (GMFH table 4-3)
        // the classic has one bay and its PA4 is not vDriveSel
        if (board_ == Board::Classic) {
            swim_.setInternalDrive(lowerDrive_);
        } else {
        driveSelLine_.observe([this](bool lower) {
            // counted: switching mid-transfer would strand a read
            if (lowerDrive_.spinning() || upperDrive_.spinning())
                ++driveSelectChangesWhileSpinning_;
            ++driveSelectChanges_;
            swim_.setInternalDrive(lower ? lowerDrive_ : upperDrive_);
        });
        swim_.setInternalDrive(driveSelLine_.level() ? lowerDrive_
                                                     : upperDrive_);
        }

        // the drives regulate their own speed (GMFH ch. 3)
        for (FloppyDrive* drive : {&lowerDrive_, &upperDrive_, &externalDrive_})
            drive->setSelfRegulating(true);
        // a 400 KB drive on the port takes the disk-speed pwm (GMFH ch. 2)
        // not on the se fdhd; 800K mechanisms ignore it
        if (controller_ == FloppyController::Iwm) {
            video_.verticalBlanking().observe([this](bool blanking) {
                if (!blanking) return;
                const unsigned width = AnalogSignalGenerator::level(sound_.diskSpeed());
                for (FloppyDrive* drive : {&lowerDrive_, &upperDrive_, &externalDrive_})
                    drive->setSpeedControl(width);
            });
        }

        // the three interrupt lines, as the BBU combines them
        via_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
        programmersSwitch_.observe([this](bool) { updateInterruptLines(); });
    }

    // the BBU drops /IPL0 while /IPL1 is asserted (GMFH ch. 3)
    void updateInterruptLines() {
        const bool ipl1 = sccInterrupt_.level();
        const bool ipl2 = programmersSwitch_.level();
        const bool ipl0 = via_.interruptRequest().level() && !ipl1;
        cpu_.setInterruptLevel((ipl0 ? 1u : 0u) | (ipl1 ? 2u : 0u) |
                               (ipl2 ? 4u : 0u));
    }

    FloppyController controller_ = FloppyController::Iwm;
    Board board_ = Board::SE;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    ClassicVideo video_{machine_, ram_};
    ClassicSound sound_{machine_, ram_, video_};
    Via via_{"VIA", machine_, kCpuClock / 10, 9};

    // two internal bays and a port; the upper is optional
    unsigned long long driveSelectChanges_ = 0;
    unsigned long long driveSelectChangesWhileSpinning_ = 0;
    // superdrives on the se fdhd (MTN #272 figure 6)
    FloppyDrive lowerDrive_{"lower internal drive", true, true,
                            controller_ == FloppyController::Swim};
    FloppyDrive upperDrive_{"upper internal drive", false, true,
                            controller_ == FloppyController::Swim};
    FloppyDrive externalDrive_{"external drive", false, true};
    // a Swim holds an Iwm; controller_ decides which is on the bus
    Swim swim_{"SWIM", machine_, 9, lowerDrive_, externalDrive_};

    RealTimeClock rtc_{"RTC", machine_};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    ViaBusSync viaSync_;
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    AdbTransceiver adb_{"ADB", machine_};
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;

    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& driveSelLine_ = machine_.addSignal("vDriveSel", Combine::Exclusive);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& sccWReqLine_ =
        machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    // the adb transceiver's lines, pulled up: state 3 at reset (GMFH ch. 8)
    Signal& adbState0Line_ =
        machine_.addSignal("ADB ST0", Combine::Exclusive, true);
    Signal& adbState1Line_ =
        machine_.addSignal("ADB ST1", Combine::Exclusive, true);
    Signal& adbInterruptLine_ =
        machine_.addSignal("ADB interrupt", Combine::WiredAnd, true);
    Signal& adbClockLine_ =
        machine_.addSignal("ADB clock", Combine::WiredAnd, true);
    Signal& adbDataLine_ =
        machine_.addSignal("ADB data", Combine::WiredAnd, true);
    // "0 = SCSI IRQ interrupt enabled": the GLU gate
    Signal& scsiIrqEnableLine_ =
        machine_.addSignal("SCSI IRQ enable", Combine::Exclusive, true);

    Signal& sccInterrupt_ = machine_.addSignal("/IPL1 (SCC)", Combine::WiredOr);
    Signal& programmersSwitch_ =
        machine_.addSignal("/IPL2 (programmer's switch)", Combine::WiredOr);

    M68000 cpu_;
};

}  // namespace happymac
