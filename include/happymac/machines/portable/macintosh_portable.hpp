// macintosh_portable.hpp - the macintosh portable and powerbook 100
// references: Guide to the Macintosh Family Hardware 2e ch. 3, 4, figure 3-4; Macintosh Portable Developer Notes; Macintosh PowerBook 100 Developer Note; M50753 data sheet

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/power/m50753.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/video/portable_display.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {

// a 15.6672 MHz 68HC000, 1 MB sram, one via, swim, scc, 53C80, asc
// the power manager, an M50753, is the clock, pram and adb; its own rom
class MacintoshPortable {
public:
    // --- the map: GMFH figure 3-4 and ch. 3; DN 3.2, 5.6, 5.7 ---
    static constexpr Address kRomBase = 0x900000;
    static constexpr size_t kRomSize = 256 * 1024;
    static constexpr Address kOverlayExitLow = 0x900000;   // "$90 0000 through
    static constexpr Address kOverlayExitHigh = 0x9FFFFF;  //  $9F FFFF"
    static constexpr Address kSwimBase = 0xF60000;
    static constexpr Address kViaBase = 0xF70000;
    static constexpr Address kScsiBase = 0xF90000;
    static constexpr Address kVideoBase = 0xFA0000;
    static constexpr Address kSoundBase = 0xFB0000;
    static constexpr Address kSccReadBase = 0xFD0000;      // Developer Notes
    static constexpr Address kSccWriteBase = 0xFD8000;     // table 5-9
    static constexpr Address kAutovectorBase = 0xFF0000;
    static constexpr Address kIdRegister = 0xFC0200;       // PowerBook 100 only
    static constexpr size_t kPermanentRam = 1024u * 1024u; // "1 MB"

    static constexpr Hertz kCpuClock = 15'667'200;         // "15.6672 MHz"
    // the 68HC000's own bus cycle, four clocks (MC68000UM 8.1)
    static constexpr unsigned kBusCycleClocks68000 = 4;
    // the power manager's 3.9 MHz clock (DN 6.2): 15.6672 MHz / 4
    static constexpr Hertz kPmgrClock = kCpuClock / 4;
    // the 60.15 Hz clock the glu makes for the power manager (GMFH)
    static constexpr unsigned kSixtyHzDivisor = 704u * 370u;
    // the via's clock: unstated; 783.36 kHz as every other mac
    static constexpr Hertz kViaClock = kCpuClock / 20;
    static constexpr Hertz kSccClock = 3'672'000;

    // VIA port B (GMFH table 4-13)
    enum PortB : unsigned {
        kVPmReq = 0,     ///< "Handshake signal for Power Manager IC" (output)
        kVPmAck = 1,     ///< the same, from the Power Manager (input)
        kVTest = 2,      ///< "Test signal"
        kVSync = 3,      ///< "1 = synchronous modem support, channel A"
        kVDriveSel = 4,  ///< "0 = upper internal floppy disk drive, 1 = lower"
        kVHeadSel = 5,   ///< "Floppy disk state-control line SEL"
        kVSndExt = 6,    ///< "0 = plug is inserted in external sound jack"
        kVSccWReq = 7,   ///< input: SCC wait/request; output: vSndEnb
    };

    // the boards on this design: the portable and the powerbook 100 (its DN)
    enum class Board { Portable, PowerBook100 };

    MacintoshPortable(RomImage rom, size_t ramBytes = kPermanentRam,
                      std::vector<uint8_t> pmgrRom = {},
                      unsigned unused = 0)
        : MacintoshPortable(Board::Portable, std::move(rom), ramBytes,
                            std::move(pmgrRom), unused) {}

protected:
    MacintoshPortable(Board board, RomImage rom, size_t ramBytes,
                      std::vector<uint8_t> pmgrRom, unsigned /*unused*/)
        : board_(board),
          rom_(std::move(rom)),
          machine_(board == Board::PowerBook100 ? "Macintosh PowerBook 100"
                                                : "Macintosh Portable",
                   // /VPA for $FF0000-$FFFFFF, /DTACK elsewhere (GMFH ch. 3)
                   AddressDecoder::Unmapped::AcknowledgeUndriven),
          ram_("RAM", ramBytes),
          romDevice_("ROM", rom_.bytes()),
          pmgr_(std::move(pmgrRom)),
          cpu_(machine_) {
        configureClocks();
        configureDecoder(ramBytes);
        configureWiring();
        // the cpu glu handshakes scsi (GMFH ch. 3)
        scsi_.setPseudoDmaHoldoff(true);
    }

public:
    const MachineProfile& profile() const {
        return profileFor(board_ == Board::PowerBook100
                              ? MachineKind::MacintoshPowerBook100
                              : MachineKind::MacintoshPortable);
    }
    Board board() const { return board_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
    Via& via() { return via_; }
    Scc& scc() { return scc_; }
    M50753& powerManager() { return pmgr_; }
    PortableDisplay& lcd() { return lcd_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack: its switch pulls the line low (GMFH ch. 13)
    void plugHeadphones(bool plugged) {
        // on the powerbook 100 that pin is the internal drive's /ID2
        if (board_ == Board::Portable) {
            if (soundJackDriver_ < 0) soundJackDriver_ = soundJackLine_.addDriver();
            soundJackLine_.driveTristate(soundJackDriver_, false, plugged);
        }
        asc_.setJackPlugged(plugged);
    }

    // --- the battery: the power manager's ram keeps clock and pram ---
    // its microcode's layout (both boards run the same microcode): seconds
    // big-endian with their byte sum after, 128 bytes of pram with theirs
    static constexpr unsigned kPmgrTicks = 0x24;         // counts 60 down
    static constexpr uint8_t kPmgrTicksPerSecond = 60;   // its reload, LDM #$3C
    static constexpr unsigned kPmgrSeconds = 0x25;
    static constexpr unsigned kPmgrSecondsSum = 0x29;
    static constexpr unsigned kPmgrParameterRam = 0x2F;
    static constexpr unsigned kPmgrParameterRamBytes = 128;
    static constexpr unsigned kPmgrParameterRamSum = 0xAF;

    // the microcode checks both sums when it starts, and clears what fails;
    // each is one CLC then an ADC chain, so a carry passes to the next byte
    void restoreBattery(uint32_t seconds, const uint8_t* pram) {
        unsigned sum = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const auto b = static_cast<uint8_t>(seconds >> (24 - 8 * i));
            pmgr_.setRam(kPmgrSeconds + i, b);
            sum = (sum & 0xFFu) + b + (sum >> 8);
        }
        pmgr_.setRam(kPmgrSecondsSum, static_cast<uint8_t>(sum));
        // as the instant a second began
        pmgr_.setRam(kPmgrTicks, kPmgrTicksPerSecond);
        if (!pram) return;
        sum = 0;
        for (unsigned i = 0; i < kPmgrParameterRamBytes; ++i) {
            pmgr_.setRam(kPmgrParameterRam + i, pram[i]);
            sum = (sum & 0xFFu) + pram[i] + (sum >> 8);
        }
        pmgr_.setRam(kPmgrParameterRamSum, static_cast<uint8_t>(sum));
    }
    // the clock as the microcode keeps it now
    uint32_t batterySeconds() const {
        uint32_t s = 0;
        for (unsigned i = 0; i < 4; ++i) s = (s << 8) | pmgr_.ram(kPmgrSeconds + i);
        return s;
    }
    // the 256-byte extended pram; this one has the first 128
    uint8_t batteryParameterRam(unsigned i) const {
        return i < kPmgrParameterRamBytes ? pmgr_.ram(kPmgrParameterRam + i) : 0;
    }
    AdbWire& adbWire() { return adbWire_; }
    const Signal& adbLine() const { return adbLine_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    FloppyDrive& internalDrive() { return lowerDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    // the powerbook 100's one drive is the external one
    FloppyDrive* extraFloppyDrive(unsigned i) {
        if (board_ == Board::PowerBook100) return nullptr;
        return i == 0 ? &upperDrive_ : i == 1 ? &externalDrive_ : nullptr;
    }
    Swim* swim() { return &swim_; }
    Iwm& iwm() { return swim_.iwm(); }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }

    // --- the powerbook 100's scsi disk mode ---
    // the adapter cable grounds HDI-30 pin 1 (its DN, "SCSI disk mode")
    void connectScsiDiskAdapter(bool connected) {
        if (board_ == Board::PowerBook100) scsiDiskAdapter_ = connected;
    }
    bool scsiDiskAdapterConnected() const { return scsiDiskAdapter_; }
    // id 0 is the internal drive, on the power manager's P02 plane
    void scsiDiskAttached(ScsiDisk& disk) {
        if (board_ != Board::PowerBook100 || internalDisk_ ||
            disk.deviceId() != kInternalDiskId)
            return;
        internalDisk_ = &disk;
        updateInternalDiskPower();
    }
    // the internal drive's scsi id now, or nothing while off
    std::optional<unsigned> internalDiskId() const {
        if (!internalDisk_ || !internalDisk_->powered()) return std::nullopt;
        return internalDisk_->deviceId();
    }

    // keys by transition code, as the other adb machines
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    void resetDevices() {
        via_.reset(true);  via_.reset(false);
        swim_.reset(true); swim_.reset(false);
        scsi_.reset(true); scsi_.reset(false);
        scc_.reset(true);  scc_.reset(false);
        asc_.reset();
        machine_.decoder().setMode(MapMode::Overlay);
    }

    void powerOn() {
        resetDevices();
        pmgr_.reset();
        pmgrClockStopped_ = false;
        clockStopHigh_ = true;        lcd_.start();
        tickSixtyHz();
        runPowerManager();
        machine_.setResetOutput([this] { resetDevices(); });
        cpu_.reset();
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kPmgrClock);
        machine_.clock().addDomain(kSccClock);
        machine_.clock().addDomain(kViaClock);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
        // no bus error interval is given; a stall limit as on the ii
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        // wait states: one for ram, two for rom (DN 5.6, 5.7)
        // the powerbook 100's ram has none (its DN)
        const unsigned ramWaits = board_ == Board::PowerBook100 ? 0u : 1u;
        machine_.setWaitStates([this, ramWaits](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address & 0xFFFFFFu;
            if (a < 0x900000u) return ramWaits;
            if (a < 0xE00000u) return 2;
            // the scc's 2.2 us recovery (GMFH ch. 3, 10)
            // reads from $FD0000, writes from $FD8000 (DN table 5-9)
            if ((a & 0xFF0000u) == (kSccReadBase & 0xFF0000u))
                return sccRecovery_.holdOff(machine_, kCpuClock, kBusCycleClocks68000);
            return 0;
        });
        // wait states pass where they fall, before the device sees it
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder(size_t ramBytes) {
        auto& d = machine_.decoder();
        // the overlay ends on the first access to $900000-$9FFFFF
        d.leaveOverlayOnAccessWithin(kOverlayExitLow, kOverlayExitHigh);

        // the overlay maps $000000-$0F0000 to rom
        addRule("ROM (overlay)", 0xF00000, 0x000000, kRomSize - 1,
                &romDevice_, MapMode::Overlay);
        // 256 KB rom aliased four times, $90-$9F (DN figure 3-1)
        addRule("ROM", 0xF00000, kRomBase, kRomSize - 1, &romDevice_,
                MapMode::Any);

        // ram from 0: the permanent megabyte, expansion above to $8FFFFF
        // the powerbook 100: no wraparound, the rest /DTACK (its DN)
        DecodeRule ramRule;
        ramRule.name = "RAM";
        ramRule.significant = 0xF00000;
        ramRule.match = 0x000000;
        ramRule.select = static_cast<Address>(kPermanentRam - 1);
        ramRule.modes = MapMode::Normal;
        ramRule.device = &ram_;
        d.addRule(ramRule);
        const Address ramTop = board_ == Board::PowerBook100 ? 0x800000u : 0x900000u;
        for (Address base = 0x100000; base < ramTop && base < ramBytes;
             base += 0x100000) {
            DecodeRule r = ramRule;
            r.name = "RAM (expansion)";
            r.match = base;
            r.deviceOffset = base;
            d.addRule(r);
        }

        // the i/o chips (GMFH figure 3-4); selects from the rom's globals
        addRule("SWIM", 0xFF0000, kSwimBase, 0x001E00, &swim_, MapMode::Any);
        addRule("VIA", 0xFF0000, kViaBase, 0x001E00, &via_, MapMode::Any);
        addRule("SCSI", 0xFF0000, kScsiBase, 0x000271, &scsi_, MapMode::Any);
        // the powerbook 100's id register; only its byte is decoded
        if (board_ == Board::PowerBook100)
            addRule("ID register", 0xFFFFFE, kIdRegister, 0x000001, &idRegister_,
                    MapMode::Any);
        addRule("Video RAM", 0xFF0000, kVideoBase,
                PortableDisplay::kVideoRamBytes - 1, &lcd_.videoRam(),
                MapMode::Any);
        {
            DecodeRule r;
            r.name = "Sound (ASC)";
            r.significant = 0xFF0000;
            r.match = kSoundBase;
            r.select = 0x00001FFF;
            r.modes = MapMode::Any;
            r.device = &asc_;
            r.portBytes = 1;
            d.addRule(r);
        }
        // the scc: byte-only, registers at 0, 2, 4, 6 (DN table 5-9)
        addRule("SCC (read)", 0xFF8000, kSccReadBase, 0x000006, &scc_,
                MapMode::Any);
        addRule("SCC (write)", 0xFF8000, kSccWriteBase, 0x000006, &scc_,
                MapMode::Any);
        {
            DecodeRule r;
            r.name = "autovector (/VPA)";
            r.significant = 0xFF0000;
            r.match = kAutovectorBase;
            r.select = 0x00000E;
            r.modes = MapMode::Any;
            r.device = &autovector_;
            r.termination = Termination::Vpa;
            d.addRule(r);
        }
    }

    void addRule(const char* name, Address significant, Address match,
                 Address select, Device* device, MapMode modes) {
        DecodeRule r;
        r.name = name;
        r.significant = significant;
        r.match = match;
        r.select = select;
        r.modes = modes;
        r.device = device;
        machine_.decoder().addRule(r);
    }

    void configureWiring() {
        // --- the via and the power manager's bus ---
        // port A is an 8-bit bus to the power manager; it idles high
        for (unsigned bit = 0; bit < 8; ++bit) {
            pmBus_[bit] = &machine_.addSignal("PMD" + std::to_string(bit),
                                              Combine::WiredAnd, true);
            pmBusDriver_[bit] = pmBus_[bit]->addDriver();
            via_.attachPortA(bit, *pmBus_[bit]);
        }
        via_.attachPortB(kVPmReq, pmReqLine_);
        via_.attachPortB(kVPmAck, pmAckLine_);
        via_.attachPortB(kVTest, testLine_);
        via_.attachPortB(kVSync, syncModemLine_);
        via_.attachPortB(kVDriveSel, driveSelLine_);
        via_.attachPortB(kVHeadSel, headSelLine_);
        via_.attachPortB(kVSndExt, soundJackLine_);
        via_.attachPortB(kVSccWReq, sccWReqLine_);
        pmAckDriver_ = pmAckLine_.addDriver();
        oneSecondDriver_ = oneSecondLine_.addDriver();
        pmIntDriver_ = pmIntLine_.addDriver();
        adbDriver_ = adbLine_.addDriver();

        // via interrupts: one-second CA2, 60 Hz CA1, scsi CB2, pmgr CB1 (GMFH table 4-26)
        via_.attachCa2(oneSecondLine_);
        via_.attachCa1(sixtyHzLine_);
        via_.attachCb1(pmIntLine_);
        via_.attachCb2(scsiIrqLine_);
        scsi_.attachInterrupt(scsiIrqSource_);
        // the 53C80's IRQ is active high; CB2 sees it inverted
        scsiIrqSource_.observe([this](bool irq) {
            scsiIrqLine_.drive(scsiIrqDriver_, !irq);
        });
        scsiIrqDriver_ = scsiIrqLine_.addDriver();
        // the line follows the IRQ from the start
        scsiIrqLine_.drive(scsiIrqDriver_, !scsiIrqSource_.level());

        M50753::Pins pins;
        pins.portLevel = [this](unsigned port) { return pmgrPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t low) {
            pmgrPortDriven(port, low);
        };
        // IN5 is the powerbook 100's /SCSI Disk Mode (derived from its rom)
        pins.inLevel = [this] {
            return uint8_t(scsiDiskAdapter_ ? 0xFFu & ~kInScsiDiskMode : 0xFFu);
        };
        pins.analog = [this](unsigned channel) { return analogInput(channel); };
        pmgr_.setPins(pins);
        pmReqLine_.observe([this](bool) { pmgr_.portLevelChanged(3); });

        // the 60 Hz clock is also the power manager's INT1
        sixtyHzLine_.observe([this](bool level) { pmgr_.setInt1(level); });

        // --- adb: the power manager is the transceiver ---
        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);

        // --- floppy ---
        // the powerbook 100 has an external drive only, on HDI-20 (its DN)
        if (board_ == Board::PowerBook100) {
            lowerDrive_.setConnected(false);
            upperDrive_.setConnected(false);
            externalDrive_.setConnected(true);
            externalDrive_.setSuperDrive(true);
        }
        swim_.attachSelect(headSelLine_);
        driveSelLine_.observe([this](bool lower) {
            swim_.setInternalDrive(lower ? lowerDrive_ : upperDrive_);
        });
        swim_.setInternalDrive(driveSelLine_.level() ? lowerDrive_ : upperDrive_);
        for (FloppyDrive* drive : {&lowerDrive_, &upperDrive_, &externalDrive_})
            drive->setSelfRegulating(true);

        // --- interrupts ---
        // the cpu glu drops /IPL0 while /IPL1 is asserted (GMFH ch. 3)
        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA (GMFH ch. 4)
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        // PCLK and both /RTxC at 3.672 MHz (IM III; GMFH ch. 3)
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        asc_.attachInterrupt(ascInterrupt_);
        via_.interruptRequest().observe([this](bool) { updateInterrupts(); });
        sccInterrupt_.observe([this](bool) { updateInterrupts(); });
        ascInterrupt_.observe([this](bool) { updateInterrupts(); });
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    void updateInterrupts() {
        // /ASCIRQ is active low
        const bool ipl1 = sccInterrupt_.level() || !ascInterrupt_.level();
        const bool ipl0 = via_.interruptRequest().level() && !ipl1;
        cpu_.setInterruptLevel((ipl0 ? 1u : 0u) | (ipl1 ? 2u : 0u));
    }

    // --- the power manager's pins ---

    uint8_t pmgrPortLevel(unsigned port) {
        switch (port) {
        case 2: {                      // the data bus to the VIA
            uint8_t v = 0;
            for (unsigned bit = 0; bit < 8; ++bit)
                if (pmBus_[bit]->level()) v = static_cast<uint8_t>(v | (1u << bit));
            return v;
        }
        case 3: {
            // P37 /PMREQ, P36 /PMACK, P35 /PMINT, P34 the one-second line
            uint8_t v = 0xFF;
            if (!pmReqLine_.level()) v &= 0x7F;
            if (!pmAckLine_.level()) v &= 0xBF;
            if (!pmIntLine_.level()) v &= 0xDF;
            if (!oneSecondLine_.level()) v &= 0xEF;
            return v;
        }
        case 4: {
            // P41 reads the adb line
            uint8_t v = 0x0F;
            if (!adbLine_.level()) v &= uint8_t(~0x02u);
            return v;
        }
        case 1: {
            // P1.1 is high while a key is held: it wakes the machine (DN 6.2)
            uint8_t v = 0xFF;
            if (!adbKeyboard_.anyKeyDown()) v &= uint8_t(~0x02u);
            return v;
        }
        default:
            return 0xFF;  // other ports' wiring not derived
        }
    }

    void pmgrPortDriven(unsigned port, uint8_t low) {
        switch (port) {
        case 0:
            // the microcode pulls the pin low to switch the drive on
            hardDiskPlane_ = (low & kP0HardDisk) != 0;
            updateInternalDiskPower();
            break;
        case 2:
            for (unsigned bit = 0; bit < 8; ++bit)
                pmBus_[bit]->drive(pmBusDriver_[bit], (low & (1u << bit)) == 0);
            break;
        case 1: {
            driveIdLow_ = low;
            // P1.4 is the 68HC000's /RESET
            cpuResetReleased_ = (low & 0x10u) == 0;
            updateCpuPower();
            // P1.2 toggled low then high stops the power manager's own
            // clock (DN 6.2, "two instructions that toggle")
            const bool clockStopHigh = (low & 0x04u) == 0;
            if (clockStopHigh && !clockStopHigh_) pmgrClockStopped_ = true;
            clockStopHigh_ = clockStopHigh;
            break;
        }
        case 3:
            // P3.1 is main power
            systemPowered_ = (low & 0x02u) == 0;
            updateCpuPower();
            pmAckLine_.drive(pmAckDriver_, (low & 0x40u) == 0);   // P36
            pmIntLine_.drive(pmIntDriver_, (low & 0x20u) == 0);   // P35
            oneSecondLine_.drive(oneSecondDriver_, (low & 0x10u) == 0);  // P34
            break;
        case 4:
            // P40 released pulls the adb line low
            adbLine_.drive(adbDriver_, (low & 0x01u) != 0);
            break;
        default:
            break;  // power and clock enables, not modelled
        }
    }

    // the cpu runs only powered and out of reset
    // /RESET resets the devices too, so wake starts in the overlay
    void updateCpuPower() {
        const bool held = !(systemPowered_ && cpuResetReleased_);
        if (held == cpu_.heldInReset()) return;
        if (!held) resetDevices();
        cpu_.holdInReset(held);
    }

    // the internal drive takes its id from the /ID lines as it comes up
    // /ID0 is P1.0, /ID1 is P1.7, /ID2 is via port B bit 6 (the rom's disk mode)
    void updateInternalDiskPower() {
        if (!internalDisk_) return;
        if (!hardDiskPlane_) { internalDisk_->powerDown(scsiBus_); return; }
        if (internalDisk_->powered()) return;
        unsigned id = kInternalDiskId;
        if (driveIdLow_ & 0x01u) id |= 1u;
        if (driveIdLow_ & 0x80u) id |= 2u;
        if (!soundJackLine_.level()) id |= 4u;
        internalDisk_->powerUp(id, scsiBus_.seconds());
    }

    uint8_t analogInput(unsigned channel) {
        // the a-d's scaling is not documented: half scale is returned
        (void)channel;
        return 0x80;
    }

    // --- clocks the board generates ---

    void tickSixtyHz() {
        sixtyHzLevel_ = !sixtyHzLevel_;
        sixtyHzLine_.drive(sixtyHzDriver_, sixtyHzLevel_);
        // its rising edge restarts a stopped power manager clock (DN 6.2)
        if (sixtyHzLevel_ && pmgrClockStopped_) {
            pmgrClockStopped_ = false;
            runPowerManager();
        }
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kCpuClock) * (kSixtyHzDivisor / 2),
            [this] { tickSixtyHz(); }, "60.15 Hz");
    }

    // the power manager runs an instruction at a time on the machine's clock
    void runPowerManager() {
        const unsigned phi = pmgr_.run(1);
        if (pmgrClockStopped_) return;  // until the 60 Hz rises
        const Tick perPhi = machine_.clock().ticksPerCycle(kPmgrClock) * 4;
        machine_.scheduler().scheduleAfter(perPhi * phi,
                                           [this] { runPowerManager(); },
                                           "Power Manager");
    }

    Board board_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    // the powerbook 100's id register: $AD at $FC0200 (derived from system 7.0.1)
    struct IdRegister : Device {
        static constexpr uint8_t kPowerBook100 = 0xAD;
        std::string n = "ID register";
        const std::string& name() const override { return n; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            if (c.size == 1) c.completeRead((a & 1u) ? 0u : kPowerBook100);
            else c.completeRead(unsigned(kPowerBook100) << 8);
        }
    } idRegister_;
    M50753 pmgr_;
    PortableDisplay lcd_{machine_};
    Via via_{"VIA", machine_, kViaClock, 9};

    FloppyDrive lowerDrive_{"lower internal drive", true, true, true};
    FloppyDrive upperDrive_{"upper internal drive", false, true, true};
    FloppyDrive externalDrive_{"external drive", false, true};
    Swim swim_{"SWIM", machine_, 9, lowerDrive_, externalDrive_};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    AppleSoundChip asc_{"ASC"};
    AdbKeyboard adbKeyboard_{AdbKeyboard::kStandard};
    AdbMouse adbMouse_;

    std::array<Signal*, 8> pmBus_{};
    std::array<int, 8> pmBusDriver_{};
    Signal& pmReqLine_ = machine_.addSignal("/PMREQ", Combine::WiredAnd, true);
    Signal& pmAckLine_ = machine_.addSignal("/PMACK", Combine::WiredAnd, true);
    Signal& pmIntLine_ = machine_.addSignal("/PMINT", Combine::WiredAnd, true);
    Signal& oneSecondLine_ =
        machine_.addSignal("one-second", Combine::WiredAnd, true);
    Signal& sixtyHzLine_ = machine_.addSignal("C.60HZ", Combine::Exclusive, true);
    int sixtyHzDriver_ = sixtyHzLine_.addDriver();
    bool sixtyHzLevel_ = true;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    AdbWire adbWire_{machine_, adbLine_};
    int pmAckDriver_ = 0, pmIntDriver_ = 0, oneSecondDriver_ = 0, adbDriver_ = 0;
    // a released open drain reads high
    bool systemPowered_ = true;
    bool cpuResetReleased_ = true;
    // the clock-stop circuit: P1.2's last level, and whether it has fired
    bool clockStopHigh_ = true;
    bool pmgrClockStopped_ = false;
    Signal& testLine_ = machine_.addSignal("vTest", Combine::Exclusive, true);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& driveSelLine_ = machine_.addSignal("vDriveSel", Combine::Exclusive, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    // nothing in the external sound jack
    Signal& soundJackLine_ = machine_.addSignal("vSndExt", Combine::Exclusive, true);
    int soundJackDriver_ = -1;
    // port IN bit 5 and port P0 bit 2 of the power manager
    static constexpr uint8_t kInScsiDiskMode = 0x20;
    static constexpr uint8_t kP0HardDisk = 0x04;
    static constexpr unsigned kInternalDiskId = 0;
    bool scsiDiskAdapter_ = false;
    bool hardDiskPlane_ = false;
    uint8_t driveIdLow_ = 0;
    ScsiDisk* internalDisk_ = nullptr;
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWrReq", Combine::WiredAnd, true);
    Signal& scsiIrqSource_ = machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    Signal& scsiIrqLine_ = machine_.addSignal("/SCSI IRQ", Combine::WiredAnd, true);
    int scsiIrqDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("/IPL1 (SCC)", Combine::WiredOr);
    Signal& ascInterrupt_ = machine_.addSignal("/ASCIRQ", Combine::WiredAnd, true);

    M68000 cpu_;
};

// the powerbook 100 (october 1991): the portable's board made smaller (DN)
// 2 MB, an external floppy, an id register, the combo, the same pmgr
class MacintoshPowerBook100 : public MacintoshPortable {
public:
    static constexpr size_t kPermanentRam = 2u * 1024u * 1024u;  // "2 MB"

    MacintoshPowerBook100(RomImage rom, size_t ramBytes = kPermanentRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPortable(Board::PowerBook100, std::move(rom), ramBytes,
                            std::move(pmgrRom), unused) {}
};

}  // namespace happymac
