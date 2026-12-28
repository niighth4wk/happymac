// macintosh_powerbook140.hpp - the powerbook 140, 145, 145b, 170, 160, 165, 165c, 180, 180c
// references: Macintosh PowerBook 140 and 170 Developer Note ("DN"); the 145, 145B, 160/180, 165, 165c and 180c Developer Notes; Guide to the Macintosh Family Hardware 2e; the ROM 420DBFF3

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/sound/dfac.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/video/external_video_controller.hpp"
#include "happymac/devices/video/gray_scale_controller.hpp"
#include "happymac/devices/power/m50753.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/video/pangola.hpp"
#include "happymac/devices/video/wd90c26.hpp"
#include "happymac/devices/video/portable_display.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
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

// a 16 MHz 68030, cpu glu, misc glu, ddc, combo, enhanced asc, dfac (DN)
// the power manager keeps the clock and pram; its microcode is a second image
class MacintoshPowerBook140 {
public:
    // --- the map: DN figure 1-2 and the rom's base table ---
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;
    static constexpr size_t kRomSize = 1024u * 1024u;          // "1 MB"
    static constexpr Address kVia1Base = MacintoshIIci::kVia1Base;
    static constexpr Address kVia2Base = 0x50002000;           // base table bit 11
    static constexpr Address kSccBase = MacintoshIIci::kSccBase;
    static constexpr Address kScsiDrqBase = MacintoshIIci::kScsiDrqBase;
    static constexpr Address kScsiBase = MacintoshIIci::kScsiBase;
    static constexpr Address kScsiNoDrqBase = MacintoshIIci::kScsiNoDrqBase;
    static constexpr Address kAscBase = MacintoshIIci::kAscBase;
    static constexpr Address kSwimBase = MacintoshIIci::kSwimBase;
    static constexpr Address kGscBase = 0x50020000;            // type 12 base table bit 14
    // the rom uses $50F00000; the DN draws $50000000: A25-A20 not decoded
    static constexpr Address kIoDeviceSelect = 0xFC0FE000;
    // the cpu glu's registers (DN figure 1-2)
    static constexpr Address kCpuGluBase = 0x50080000;
    // reached from $50F80000 to $50FB4000
    static constexpr Address kCpuGluSelect = 0xFC0C0000;
    // the 32 KB video sram, from $FEE00000 (DN)
    static constexpr Address kVideoBase = 0xFEE00000;
    // the 160's frame buffer at $60000000; 16 MB of ram space decoded
    static constexpr Address kLcdFrameBuffer = 0x60000000;
    // the colour boards' panel: slot $C, $FC000000 (their DNs)
    static constexpr Address kSlotCBase = 0xFC000000;
    static constexpr Address kBoardRamSpace = 0x01000000;
    // ram is contiguous from 0 (DN)
    static constexpr size_t kPermanentRam = 2u * 1024u * 1024u;
    static constexpr size_t kMaximumRam = 8u * 1024u * 1024u;

    // 16 MHz; the 170 25 MHz (DN)
    static constexpr Hertz kCpuClock = 16'000'000;
    static constexpr Hertz kCpuClock170 = 25'000'000;
    // the 180's 33 MHz, taken as printed (its DN)
    static constexpr Hertz kCpuClock180 = 33'000'000;
    // the second design's 16 MHz power-saving mode (its DN)
    static constexpr Hertz kReducedSpeedClock = 16'000'000;
    // a via access: about half a microsecond (GMFH ch. 4)
    static constexpr Hertz kViaAccessRate = 2'000'000;
    // the via clock: unstated; 783.36 kHz as every other mac
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kSccClock = rate::kScc;
    // the power manager's 4 MHz crystal, as the portable's
    static constexpr Hertz kPmgrClock = kSystemClock / 4;

    // VIA1 port A: cpu id, head select, the scc's wait/request on PA7
    enum Via1PortA : unsigned {
        kViaTest = 0, kCpuId0 = 1, kCpuId1 = 2, kCpuId2 = 4, kVHeadSel = 5, kCpuId3 = 6,
        kVSccWReq = 7,
    };
    // VIA1 port B: the rtc on PB0-PB2 (DN)
    // PB3 /SCSI Disk Mode, held high until the adapter grounds it (160/180 DN)
    // PB4-PB6 the internal drive's /ID0-/ID2, active low (derived from the rom)
    enum Via1PortB : unsigned { kRtcData = 0, kRtcClk = 1, kRtcEnb = 2, kScsiDiskMode = 3,
                                kDriveId0 = 4, kDriveId1 = 5, kDriveId2 = 6 };
    // VIA2 port B: PB2 /PMREQ out, PB1 /PMACK in (the rom's send)
    enum Via2PortB : unsigned {
        kDfacLatch = 0, kPmAck = 1, kPmReq = 2, kDfacData = 3, kDfacClock = 4,
    };

    // the boards: 140, 145, 145b, 170 on the first design
    // 160, 165, 180 and the colour 165c, 180c on the second (their DNs)
    enum class Board { PowerBook140, PowerBook145, PowerBook145B, PowerBook170, PowerBook160,
                       PowerBook180, PowerBook165, PowerBook165c, PowerBook180c };
    // every board but the 140 runs faster than 16 MHz
    static constexpr bool fastBoard(Board b) { return b != Board::PowerBook140; }
    // the colour boards: slot $C's WD90C26A and pangola, no gsc
    static constexpr bool colourPanel(Board b) {
        return b == Board::PowerBook165c || b == Board::PowerBook180c;
    }
    // the second design: the 160's board and its relatives
    static constexpr bool secondDesign(Board b) {
        return b == Board::PowerBook160 || b == Board::PowerBook180 || b == Board::PowerBook165 ||
               colourPanel(b);
    }
    // the second design at 33 MHz
    static constexpr bool thirtyThreeMegahertz(Board b) {
        return b == Board::PowerBook180 || b == Board::PowerBook165 || colourPanel(b);
    }
    // the processor's clock at full speed
    static constexpr Hertz boardClock(Board b) {
        return b == Board::PowerBook140 ? kCpuClock : thirtyThreeMegahertz(b) ? kCpuClock180
                                                                               : kCpuClock170;
    }
    // the 68882: the 170, 180 and colour boards (their DNs)
    static constexpr bool hasFpu(Board b) {
        return b == Board::PowerBook170 || b == Board::PowerBook180 || colourPanel(b);
    }

    MacintoshPowerBook140(RomImage rom, size_t ramBytes = kPermanentRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook140, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}

protected:
    MacintoshPowerBook140(Board board, RomImage rom, size_t ramBytes,
                          std::vector<uint8_t> pmgrRom, unsigned unused)
        : board_(board),
          cpuClock_(boardClock(board)),
          rom_(std::move(rom)),
          machine_(boardName(board), AddressDecoder::Unmapped::BusError),
          ram_("RAM", ramBytes < permanentRam(board) ? permanentRam(board) : ramBytes),
          romDevice_("ROM", rom_.bytes()),
          pmgr_(std::move(pmgrRom)),
          cpu_(machine_, M68000::Model::Mc68030) {
        (void)unused;
        scsi_.setPseudoDmaHoldoff(true);
        scsi_.setHandshakeAddressBit(10);
        configureClocks();
        configureWaitStates();
        configureDecoder();
        configureWiring();
        cpuGlu_.powerCycle = [this] { powerCycle(); };
        // the 25 MHz boards set the strap; the 170 alone has the fpu
        cpuGlu_.fastBoard = fastBoard(board_);
        cpuGlu_.hasVideoPowerDown = secondDesign(board_);
        cpuGlu_.videoPowerChanged = [this] { updateDisplayPower(); };
        cpuGlu_.secondDesign = secondDesign(board_);
        cpuGlu_.speedCode = CpuGluRegisters::speedCodeFor(cpuClock_);
        cpuGlu_.clockSlowedChanged = [this] { updateCpuClock(); };
        if (hasFpu(board_)) cpu_.attachFloatingPoint(fpu_);
    }

    static const char* boardName(Board b) {
        switch (b) {
            case Board::PowerBook145: return "Macintosh PowerBook 145";
            case Board::PowerBook145B: return "Macintosh PowerBook 145B";
            case Board::PowerBook170: return "Macintosh PowerBook 170";
            case Board::PowerBook160: return "Macintosh PowerBook 160";
            case Board::PowerBook180: return "Macintosh PowerBook 180";
            case Board::PowerBook165: return "Macintosh PowerBook 165";
            case Board::PowerBook165c: return "Macintosh PowerBook 165c";
            case Board::PowerBook180c: return "Macintosh PowerBook 180c";
            default: return "Macintosh PowerBook 140";
        }
    }
    // soldered ram: 2 MB, or 4 MB on the 145b and second design
    static constexpr size_t permanentRam(Board b) {
        return b == Board::PowerBook145B || secondDesign(b) ? 2u * kPermanentRam : kPermanentRam;
    }

public:
    const MachineProfile& profile() const {
        switch (board_) {
            case Board::PowerBook145: return profileFor(MachineKind::MacintoshPowerBook145);
            case Board::PowerBook145B: return profileFor(MachineKind::MacintoshPowerBook145B);
            case Board::PowerBook170: return profileFor(MachineKind::MacintoshPowerBook170);
            case Board::PowerBook160: return profileFor(MachineKind::MacintoshPowerBook160);
            case Board::PowerBook180: return profileFor(MachineKind::MacintoshPowerBook180);
            case Board::PowerBook165: return profileFor(MachineKind::MacintoshPowerBook165);
            case Board::PowerBook165c: return profileFor(MachineKind::MacintoshPowerBook165c);
            case Board::PowerBook180c: return profileFor(MachineKind::MacintoshPowerBook180c);
            default: return profileFor(MachineKind::MacintoshPowerBook140);
        }
    }
    Board board() const { return board_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
    Via& via() { return via1_; }
    Via& via2() { return via2_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    M50753& powerManager() { return pmgr_; }
    PortableDisplay& lcd() { return lcd_; }
    GrayScaleController& gsc() { return gsc_; }
    ExternalVideoController& externalVideo() { return video_; }
    // the external monitor, chosen before power-on: the rom senses it
    void connectMonitor(const Monitor& m) { video_.connectMonitor(m); }
    // what the panel shows: ddc 1 bit, gsc 4 bits, or colour words
    const uint8_t* panelPixels() const {
        if (colourPanel(board_)) return litColourFrame();
        return secondDesign(board_) ? gsc_.frame() : lcd_.frame();
    }
    unsigned panelWidth() const {
        return colourPanel(board_) ? wd_.frameWidth() : PortableDisplay::kWidth;
    }
    unsigned panelHeight() const {
        return colourPanel(board_) ? wd_.frameHeight() : PortableDisplay::kHeight;
    }
    unsigned panelBytesPerLine() const {
        if (colourPanel(board_)) return wd_.frameWidth() * 4u;
        return secondDesign(board_) ? gsc_.bytesPerLine() : PortableDisplay::kBytesPerLine;
    }
    unsigned panelBitsPerPixel() const {
        return colourPanel(board_) ? 32u : secondDesign(board_) ? 8u : 1u;
    }
    unsigned long long panelFrames() const {
        if (colourPanel(board_)) return wd_.frameCount();
        return secondDesign(board_) ? gsc_.frameCount() : lcd_.frameCount();
    }
    // the colour boards' slot $C controller and bridge
    Wd90c26& panelController() { return wd_; }
    Pangola& pangola() { return pangola_; }
    // the colour panel's 32 KB declaration rom (their DNs)
    void fitPanelDeclarationRom(std::vector<uint8_t> image) {
        pangola_.fitDeclarationRom(std::move(image));
    }
    RealTimeClock& clockChip() { return rtc_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { asc_.setJackPlugged(plugged); }
    const Dfac& dfac() const { return dfac_; }
    AdbWire& adbWire() { return adbWire_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }

    // an instrument: each access to the cpu glu's registers
    using GluHook = std::function<void(Address offset, AccessKind, uint32_t value)>;
    void onCpuGluAccess(GluHook h) { cpuGlu_.hook = std::move(h); }

    // powered: the power manager's /SYS_PWR and its own supply
    bool supplyOn() const { return supply_.on() && !shutDown_; }
    // the hdi-30 scsi disk adapter (second design); counts at start-up
    void connectScsiDiskAdapter(bool connected) {
        if (!secondDesign(board_)) return;
        // fitted, the cable grounds the pin
        scsiDiskModeLine_.driveTristate(scsiDiskModeDriver_, false, connected);
    }
    bool scsiDiskAdapterConnected() const { return !scsiDiskModeLine_.level(); }
    // id 0 is the internal drive, on the power manager's P02 plane
    void scsiDiskAttached(ScsiDisk& disk) {
        if (internalDisk_ || disk.deviceId() != kInternalDiskId) return;
        internalDisk_ = &disk;
        // ready within 5 s of power-on (160/180 DN, internal hard disk)
        if (secondDesign(board_)) internalDisk_->setSpinUpSeconds(kSecondDesignDriveReadySeconds);
        updateInternalDiskPower();
    }
    const ScsiDisk* internalDisk() const { return internalDisk_; }
    // the internal drive's scsi id now, or nothing while off
    std::optional<unsigned> internalDiskId() const {
        if (!internalDisk_ || !internalDisk_->powered()) return std::nullopt;
        return internalDisk_->deviceId();
    }
    // the processor's clock now, reduced speed included
    Hertz processorClock() const { return currentCpuClock(); }
    // asleep: system off, the power manager running (DN)
    bool asleep() const { return !shutDown_ && !supply_.on(); }
    // the power button on IN4: low while pressed; acts when let go
    void powerKey(bool down) {
        powerButtonDown_ = down;
        if (down && shutDown_) {
            shutDown_ = false;
            pmgr_.reset();
            runPowerManager();
        }
    }
    // the charger (P13): fitted, a press sleeps rather than shuts down
    void setChargerConnected(bool connected) { chargerAttached_ = connected; }
    bool chargerConnected() const { return chargerAttached_; }
    // the brightness slider, as the a-d reads it: $00-$FF
    void setBrightnessSlider(uint8_t position) { brightnessSlider_ = position; }
    uint8_t brightnessSlider() const { return brightnessSlider_; }

    // the backlight, 0 dark to 1 full: the pwm's low part lights it
    double backlight() const {
        if (!supply_.on() || shutDown_ || !displayEnabled_) return 0.0;
        if (!(pmgr_.portLatch(1) & kP1Backlight)) return 0.0;
        if (!pmgr_.pwmEnabled()) return 0.0;
        const double high = pmgr_.pwmHighClocks(), low = pmgr_.pwmLowClocks();
        if (high + low <= 0) return 0.0;
        const double drive = low / (high + low);
        const double full = 44.0 / 66.0;  // level $0A
        return drive >= full ? 1.0 : drive / full;
    }
    // a lit pixel as bright as the backlight; unlit shows nothing
    const uint8_t* panelPalette() {
        const double lamp = backlight();
        if (colourPanel(board_)) return nullptr;  // resolved: litColourFrame()
        if (secondDesign(board_)) {
            // 16 greys, 0 the lamp at full and 15 black
            for (unsigned g = 0; g < 16; ++g) {
                const uint8_t level = uint8_t(255.0 * lamp * double(15 - g) / 15.0 + 0.5);
                grays_[g * 3 + 0] = grays_[g * 3 + 1] = grays_[g * 3 + 2] = level;
            }
            return grays_.data();
        }
        const uint8_t light = uint8_t(255.0 * lamp + 0.5);
        palette_ = {light, light, light, 0, 0, 0};
        return palette_.data();
    }

    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        asc_.reset();
        // the slot $E video controller is reset with the board
        if (secondDesign(board_)) video_.reset();
        machine_.decoder().setMode(MapMode::Overlay);
    }

    void powerOn() {
        resetDevices();
        pmgr_.reset();
        lcd_.setPowered(false);
        gsc_.setPowered(false);
        video_.setPowered(false);
        if (secondDesign(board_)) {
            if (colourPanel(board_)) pangola_.reset();
            else gsc_.start();
            video_.start();
        } else {
            lcd_.start();
        }
        rtc_.start();
        tickVerticalBlank();
        runPowerManager();
        machine_.setResetOutput([this] { resetDevices(); });
        // the board comes up at full speed
        cpuGlu_.clockSlowed = false;
        updateCpuClock();
        fpu_.reset();
        cpu_.reset();
        cpu_.holdInReset(true);
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(cpuClock_);
        if (secondDesign(board_)) machine_.clock().addDomain(kReducedSpeedClock);
        machine_.clock().addDomain(kSystemClock);
        machine_.clock().addDomain(kPmgrClock);
        machine_.clock().addDomain(kSccClock);
        machine_.clock().addDomain(kViaClock);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        updateCpuClock();
    }

    // 16 MHz while the glu's slowed-clock bit is set (second design)
    Hertz currentCpuClock() const {
        return cpuGlu_.secondDesign && cpuGlu_.clockSlowed ? kReducedSpeedClock : cpuClock_;
    }
    void updateCpuClock() {
        const Hertz clock = currentCpuClock();
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(clock));
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // wait states beyond the two-clock cycle (their DNs; MC68030UM sec. 11)
    // 140: rom 3, ram 2; 170: rom 4, ram 3; 160/180: rom 4/5, ram 3
    void configureWaitStates() {
        const bool fast = fastBoard(board_);
        const unsigned ram = fast ? 3u : 2u;
        // rom: 5 at 33 MHz, 4 at 25, 3 at 16 (160/180 DN)
        const unsigned rom = thirtyThreeMegahertz(board_) ? 5u : fast ? 4u : 3u;
        machine_.setWaitStates([this, ram, rom](const BusCycle& cycle) -> unsigned {
            const Hertz clock = currentCpuClock();
            // half a microsecond, less the two clocks of the cycle
            const unsigned via = unsigned(clock / kViaAccessRate) - 2u;
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            if (block == 0x00000000u) return ram;
            if (block == kBlockRom) return rom;
            if (block != kBlockIo) return 1u;
            const Address select = a & ioSelect_ & ~ioPrefix_;
            if (select == kVia1Base || select == kVia2Base) return via;
            // the scc's 2.2 us recovery (GMFH ch. 3, 10)
            if (select == kSccBase)
                return 1u + sccRecovery_.holdOff(machine_, clock, 2u + 1u);
            return 1u;
        });
        // wait states pass where they fall, before the device sees it
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        // the overlay ends on the first access to the rom range (DN)
        d.leaveOverlayOnAccessWithin(0x40000000, 0x4FFFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xF0000000;
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // rom $40000000-$44000000; the 1 MB repeats through the block
        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xFC000000;
        romRule.match = kBlockRom;
        romRule.select = static_cast<Address>(kRomSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        // ram from 0, by the megabyte; the rest acknowledged (DN)
        for (Address base = 0; base < ram_.size(); base += 0x100000) {
            DecodeRule r;
            r.name = "RAM";
            r.significant = 0xFFF00000u;
            r.match = base;
            r.select = 0x000FFFFF;
            r.deviceOffset = base;
            r.modes = MapMode::Normal;
            r.device = &ram_;
            d.addRule(r);
        }
        if (secondDesign(board_)) {
            // second design: acknowledged to $00FFFFFF, as the rom's ram test needs
            // bus errors from $01000000; the expansion cards are 2 MB banks
            for (Address base = Address(ram_.size()); base < kBoardRamSpace; base += 0x200000) {
                DecodeRule rest;
                rest.name = "RAM space (nothing fitted)";
                rest.significant = 0xFFE00000;
                rest.match = base;
                rest.select = 0;
                rest.modes = MapMode::Normal;
                rest.device = &gluAck_;
                d.addRule(rest);
            }
        } else {
            DecodeRule rest;
            rest.name = "RAM space (nothing fitted)";
            rest.significant = 0xF0000000;
            rest.match = 0x00000000;
            rest.select = 0;
            rest.modes = MapMode::Normal;
            rest.device = &gluAck_;
            d.addRule(rest);
        }

        // the 32 KB video sram repeats through $FEE00000-$FEFFFFFF
        if (colourPanel(board_)) {
            // slot $C, the colour panel; pangola decodes it (their DNs)
            DecodeRule slotC;
            slotC.name = "Slot C (Pangola)";
            slotC.significant = 0xFF000000u;
            slotC.match = kSlotCBase;
            slotC.select = 0x00FFFFFFu;
            slotC.modes = MapMode::Any;
            slotC.device = &pangola_;
            d.addRule(slotC);
        } else if (secondDesign(board_)) {
            // the 128 KB frame buffer wraps through $60000000-$70000000 (DN)
            DecodeRule frameBuffer;
            frameBuffer.name = "LCD frame buffer (GSC)";
            frameBuffer.significant = 0xF0000000;
            frameBuffer.match = kLcdFrameBuffer;
            frameBuffer.select = static_cast<Address>(GrayScaleController::kVideoRamBytes - 1);
            frameBuffer.modes = MapMode::Any;
            frameBuffer.device = &gsc_.videoRam();
            d.addRule(frameBuffer);
        } else {
            DecodeRule video;
            video.name = "Video SRAM (DDC)";
            video.significant = 0xFFE00000;
            video.match = kVideoBase;
            video.select = static_cast<Address>(PortableDisplay::kVideoRamBytes - 1);
            video.modes = MapMode::Any;
            video.device = &lcd_.videoRam();
            d.addRule(video);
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

        auto io = [&](const char* name, Address base, Device* device,
                      Address select, Termination how, Address deviceOffset = 0) {
            DecodeRule r;
            r.deviceOffset = deviceOffset;
            r.name = name;
            r.significant = ioSelect_;
            r.match = base | ioPrefix_;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        // the misc glu's via2: register n at n x $200
        io("VIA2 (Misc GLU)", kVia2Base, &via2_, 0x1E00, Termination::Dtack);
        io("SCC (Combo)", kSccBase, &scc_, 0x0007, Termination::Dtack);
        io("SCSI (Combo)", kScsiBase, &scsi_, 0x0270, Termination::Dtack);
        // the handshake window is /DACK plus line 10; only it waits for DRQ
        io("SCSI pseudo-DMA (DRQ)", kScsiDrqBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0600);
        io("SCSI pseudo-DMA", kScsiNoDrqBase, &scsi_, 0x0270,
           Termination::Dtack, 0x0200);
        io("Sound (ASC)", kAscBase, &asc_, 0x1FFF, Termination::Dtack);
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        // the gsc: only the 160's product record presents it
        if (secondDesign(board_) && !colourPanel(board_))
            io("GSC", kGscBase, &gsc_.registers(), 0x1FFF, Termination::Dtack);
        if (secondDesign(board_)) {
            // slot $E, the external video controller; the rest bus-errors (DN)
            auto slotE = [&](const char* name, Address base, Address significant, Address select,
                             Device* device, Termination how) {
                DecodeRule r;
                r.name = name;
                r.significant = significant;
                r.match = base;
                r.select = select;
                r.modes = MapMode::Any;
                r.device = device;
                r.termination = how;
                r.portBytes = 1;
                d.addRule(r);
            };
            // its registers also answer at $FEE00000, for the 32-bit code
            for (const Address alias : {ExternalVideoController::kSlotBase,
                                        ExternalVideoController::kRegisterBase}) {
                slotE("Video controller", alias, 0xFFFF0000u,
                      static_cast<Address>(ExternalVideoController::kRegisterBytes - 1),
                      &video_.registers(), Termination::Dtack);
                slotE("Video controller (control)", alias | ExternalVideoController::kControlOffset,
                      0xFFFFE000u, static_cast<Address>(ExternalVideoController::kControlBytes - 1),
                      &video_.control(), Termination::Dtack);
            }
            DecodeRule vram;
            vram.name = "Video RAM (slot E)";
            vram.significant = 0xFFF80000u;
            vram.match = ExternalVideoController::kVideoRamBase;
            vram.select = static_cast<Address>(ExternalVideoController::kVideoRamBytes - 1);
            vram.modes = MapMode::Any;
            vram.device = &video_.videoRam();
            d.addRule(vram);
        }
        {
            DecodeRule r;
            r.name = "CPU GLU";
            r.significant = gluSelect_;
            r.match = kCpuGluBase | ioPrefix_;
            r.select = 0x0003FFFF;
            r.modes = MapMode::Any;
            r.device = &cpuGlu_;
            r.portBytes = 1;
            d.addRule(r);
        }

        // the rest of the i/o space is acknowledged; above $54000000 bus-errors
        if (!secondDesign(board_)) {
            DecodeRule ioRest;
            ioRest.name = "I/O (nothing fitted)";
            ioRest.significant = 0xFC000000;
            ioRest.match = kBlockIo;
            ioRest.select = 0;
            ioRest.modes = MapMode::Any;
            ioRest.device = &gluAck_;
            ioRest.portBytes = 1;
            d.addRule(ioRest);
        }

        // the enhanced asc: $B0, the quadra's batman (derived from the rom)
        AppleSoundChip::Variant sound;
        sound.version = 0xB0;
        sound.waveTables = false;
        sound.fifoLevelBits = true;
        sound.secondFifoLevelBits = true;
        sound.soundInput = true;
        sound.recordRateBitInverted = true;
        // both channels to the speaker (apple's ProductInfo and the 160's rom:
        // SoundStereoMixing)
        sound.speakerMixesChannels = true;
        asc_.setVariant(sound);
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    void configureWiring() {
        // --- VIA2 and the power manager's bus ---
        // the misc glu's via2: a port access does not clear flags (DN)
        via2_.setPortAccessClearsFlags(false);
        // the power manager's 8-bit bus idles high (DN)
        for (unsigned bit = 0; bit < 8; ++bit) {
            pmBus_[bit] = &machine_.addSignal("PMD" + std::to_string(bit),
                                              Combine::WiredAnd, true);
            pmBusDriver_[bit] = pmBus_[bit]->addDriver();
            via2_.attachPortA(bit, *pmBus_[bit]);
        }
        via2_.attachPortB(kPmReq, pmReqLine_);
        via2_.attachPortB(kPmAck, pmAckLine_);
        pmAckDriver_ = pmAckLine_.addDriver();
        pmIntDriver_ = pmIntLine_.addDriver();
        adbDriver_ = adbLine_.addDriver();
        // the power manager's interrupt on VIA1 CB1 (GMFH table 4-26)
        via1_.attachCb1(pmIntLine_);
        // VIA TEST, PA0 to P32: low powers everything; released high
        via1_.attachPortA(kViaTest, viaTestLine_);

        M50753::Pins pins;
        pins.portLevel = [this](unsigned port) { return pmgrPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t low) {
            pmgrPortDriven(port, low);
        };
        // port IN: analog inputs as levels, IN4 the power button
        pins.inLevel = [this] { return inLevels(); };
        pins.analog = [this](unsigned channel) { return analogInput(channel); };
        pmgr_.setPins(pins);
        pmReqLine_.observe([this](bool) { pmgr_.portLevelChanged(3); });
        // /SYS_PWR, P07, switches the supply; 2 ms to settle
        powerPlaneDriver_ = powerPlaneLine_.addDriver();
        powerPlaneLine_.drive(powerPlaneDriver_, false);
        supply_.attachPowerFailWarning(powerPlaneLine_);
        supply_.observe([this](bool) {
            updateDisplayPower();
            updateSoundPower();
            updateInternalDiskPower();
            updateCpuPower();
        });
        // INT1 is the 60 Hz clock; this microcode never enables it
        verticalBlankLine_.observe([this](bool level) { pmgr_.setInt1(level); });

        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);

        // --- VIA1 ---
        // cpu id $12 under mask $56: PA4 and PA1 high
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        via1_.attachPortA(kVSccWReq, sccWReqLine_);
        via1_.attachPortB(kRtcData, rtcDataLine_);
        via1_.attachPortB(kRtcClk, rtcClockLine_);
        via1_.attachPortB(kRtcEnb, rtcEnableLine_);
        if (secondDesign(board_)) {
            via1_.attachPortB(kScsiDiskMode, scsiDiskModeLine_);
            via1_.attachPortB(kDriveId0, *driveIdLine_[0]);
            via1_.attachPortB(kDriveId1, *driveIdLine_[1]);
            via1_.attachPortB(kDriveId2, *driveIdLine_[2]);
        }
        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachData(rtcDataLine_);
        rtc_.attachOneSecond(oneSecondLine_);
        via1_.attachCa2(oneSecondLine_);
        via1_.attachCa1(verticalBlankLine_);

        // --- floppy: one internal superdrive, no external port (DN) ---
        externalDrive_.setConnected(false);
        internalDrive_.setSelfRegulating(true);
        swim_.attachSelect(headSelLine_);

        // --- the dfac on VIA2's sound volume outputs (DN) ---
        // PB3 data, PB4 clock, PB0 latch (the rom's dfac routine)
        via2_.attachPortB(kDfacData, dfacDataLine_);
        via2_.attachPortB(kDfacClock, dfacClockLine_);
        via2_.attachPortB(kDfacLatch, dfacLatchLine_);
        dfacClockLine_.observe([this](bool level) {
            if (level) dfac_.clock(dfacDataLine_.level());
        });
        dfacLatchLine_.observe([this](bool level) {
            if (level) dfac_.latch();
        });

        // --- VIA2's interrupts (GMFH table 4-20): CB1 the asc, CB2 scsi ---
        via2_.attachCb1(ascInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        via2_.attachCb2(scsiIrqLine_);
        scsi_.attachInterrupt(scsiIrqSource_);
        scsiIrqDriver_ = scsiIrqLine_.addDriver();
        scsiIrqSource_.observe([this](bool irq) {
            scsiIrqLine_.drive(scsiIrqDriver_, !irq);
        });
        scsiIrqLine_.drive(scsiIrqDriver_, !scsiIrqSource_.level());

        // slot $E's /IRQ is VIA2's CA1
        if (secondDesign(board_)) {
            via2_.attachCa1(slotEIrqLine_);
            video_.attachInterrupt(slotEIrqLine_);
        }

        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    // VIA1 1, VIA2 2, scc 4 (GMFH table 3-4)
    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (via2_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
        if (level && cpuPoweredDown_) restoreCpuPower();  // an interrupt ends a power cycle
    }

    // --- the power manager's pins (read from its microcode) ---
    // P0 the power planes, active low: bit 7 /SYS_PWR, 5 sound, 2 hard disk
    // P31 /SYS_RST, P30 PWR OFF, P14 keyboard reset, P42 display
    // P10 backlight power, P11 key down, P13 charger, P32 VIA TEST

    enum : uint8_t {
        kP0SysPower = 1u << 7, kP0Sound = 1u << 5, kP0HardDisk = 1u << 2,
        kP3PowerOff = 1u << 0, kP3SysReset = 1u << 1, kP3SoundOff = 1u << 3,
        kP4Display = 1u << 2,
        kP1Backlight = 1u << 0,
    };

    // the a-d: 0 slider, 1 battery, 5 temperature, 7 a table selector
    uint8_t analogInput(unsigned channel) const {
        switch (channel) {
        case 0: return brightnessSlider_;
        case 1: return kBatteryCharged;
        case 5: return kBatteryTemperature;
        case 7: return kThresholdTable;
        default: return 0x80;
        }
    }
    // a charged battery's reading, between the microcode's limits
    static constexpr uint8_t kBatteryCharged = 0xC0;
    // room temperature: the middle of the microcode's window
    static constexpr uint8_t kBatteryTemperature = 0x80;
    static constexpr uint8_t kThresholdTable = 0x80;

    // IN6 set: the nicad pack (DN); IN3 /MODEM.BUSY released
    uint8_t inLevels() const {
        uint8_t v = 0xFF;
        for (unsigned channel : {0u, 1u, 5u, 7u})
            if (analogInput(channel) < 0x80) v = static_cast<uint8_t>(v & ~(1u << channel));
        if (powerButtonDown_) v = static_cast<uint8_t>(v & ~0x10u);
        return v;
    }

    uint8_t pmgrPortLevel(unsigned port) {
        switch (port) {
        case 2: {
            uint8_t v = 0;
            for (unsigned bit = 0; bit < 8; ++bit)
                if (pmBus_[bit]->level()) v = static_cast<uint8_t>(v | (1u << bit));
            return v;
        }
        case 3: {
            uint8_t v = 0xFF;
            if (!pmReqLine_.level()) v &= 0x7F;
            if (!pmAckLine_.level()) v &= 0xBF;
            if (!pmIntLine_.level()) v &= 0xDF;
            if (!oneSecondLine_.level()) v &= 0xEF;  // P34, never read
            if (!viaTestLine_.level()) v &= 0xFB;  // P32 VIA TEST
            return v;
        }
        case 4: {
            uint8_t v = 0x0F;
            if (!adbLine_.level()) v &= uint8_t(~0x02u);
            return v;
        }
        case 1: {
            uint8_t v = 0xFF;
            if (!adbKeyboard_.anyKeyDown()) v &= uint8_t(~0x02u);  // P11
            if (!chargerAttached_) v &= uint8_t(~0x08u);  // P13
            return v;
        }
        default:
            return 0xFF;
        }
    }

    void pmgrPortDriven(unsigned port, uint8_t low) {
        switch (port) {
        case 0:
            powerPlanes_ = static_cast<uint8_t>(low);
            powerPlaneLine_.drive(powerPlaneDriver_, (low & kP0SysPower) != 0);
            updateSoundPower();
            updateInternalDiskPower();
            break;
        case 2:
            for (unsigned bit = 0; bit < 8; ++bit)
                pmBus_[bit]->drive(pmBusDriver_[bit], (low & (1u << bit)) == 0);
            break;
        case 3:
            systemReset_ = (low & kP3SysReset) != 0;
            soundOff_ = (low & kP3SoundOff) == 0;
            updateSoundPower();
            if ((low & kP3PowerOff) && !shutDown_) {
                shutDown_ = true;
                updateDisplayPower();
            }
            pmAckLine_.drive(pmAckDriver_, (low & 0x40u) == 0);  // P36
            pmIntLine_.drive(pmIntDriver_, (low & 0x20u) == 0);  // P35
            updateCpuPower();
            break;
        case 4:
            adbLine_.drive(adbDriver_, (low & 0x01u) != 0);  // P40
            displayEnabled_ = (low & kP4Display) == 0;
            updateDisplayPower();
            break;
        default:
            break;
        }
    }

    // the loudspeaker's power: the sound plane, P05
    // P33 is held but not acted on: its sense is not derived
    void updateSoundPower() {
        asc_.setOutputPowered(supply_.on() && (powerPlanes_ & kP0Sound));
    }

    // the internal disk's power: the supply and plane P02
    // the drive takes its id from the /ID lines as it comes up
    void updateInternalDiskPower() {
        if (!internalDisk_) return;
        const bool on = supply_.on() && (powerPlanes_ & kP0HardDisk);
        if (!on) { internalDisk_->powerDown(scsiBus_); return; }
        if (internalDisk_->powered()) return;
        unsigned id = kInternalDiskId;
        if (secondDesign(board_))
            for (unsigned bit = 0; bit < 3; ++bit)
                if (!driveIdLine_[bit]->level()) id |= 1u << bit;
        internalDisk_->powerUp(id, scsiBus_.seconds());
    }

    // the panel shows the sram while powered and not blanked (P42)
    void updateDisplayPower() {
        const bool lit = supply_.on() && !shutDown_ && displayEnabled_;
        lcd_.setPowered(lit);
        gsc_.setPowered(lit);
        // the external controller's own power-down: glu $34000 bit 1
        video_.setPowered(supply_.on() && !shutDown_ && !cpuGlu_.videoPowerDown);
    }

    // the colour frame at the lamp's brightness; null when blank
    const uint8_t* litColourFrame() const {
        const unsigned w = wd_.frameWidth(), h = wd_.frameHeight();
        if (w == 0 || h == 0) return nullptr;
        const uint32_t* src = wd_.frame();
        const double lamp = backlight();
        colourFrame_.resize(size_t(w) * h);
        const unsigned scale = unsigned(lamp * 256.0 + 0.5);
        for (size_t i = 0; i < colourFrame_.size(); ++i) {
            const uint32_t p = src[i];
            auto c = [&](unsigned shift) { return (((p >> shift) & 0xFFu) * scale >> 8) << shift; };
            colourFrame_[i] = 0xFF000000u | c(16) | c(8) | c(0);
        }
        return reinterpret_cast<const uint8_t*>(colourFrame_.data());
    }

    // the 68030 runs while powered, out of /SYS_RST and not cycled off
    // leaving /SYS_RST resets the board, overlay included
    void updateCpuPower() {
        const bool held = !supply_.on() || systemReset_ || cpuPoweredDown_ || shutDown_;
        if (held == cpu_.heldInReset()) return;
        if (!held && !resumingFromCycle_) {
            resetDevices();
            // the board's reset clears pangola and its controller
            if (colourPanel(board_)) pangola_.reset();
        }
        cpu_.holdInReset(held);
    }

    // power cycling (DN): the processor is off for at most 16 ms
    // an interrupt ends it early (inferred from "no later than")
    static constexpr unsigned kPowerCycleMicroseconds = 16000;
    void powerCycle() {
        cpuPoweredDown_ = true;
        const uint64_t generation = ++cycleGeneration_;
        machine_.scheduler().scheduleAfter(
            Tick(machine_.clock().masterRate()) * kPowerCycleMicroseconds / 1'000'000u,
            [this, generation] { if (generation == cycleGeneration_) restoreCpuPower(); },
            "power cycle");
        updateCpuPower();
    }
    void restoreCpuPower() {
        if (!cpuPoweredDown_) return;
        cpuPoweredDown_ = false;
        ++cycleGeneration_;
        resumingFromCycle_ = true;
        updateCpuPower();
        resumingFromCycle_ = false;
    }

    void runPowerManager() {
        if (shutDown_) return;  // its own supply is off
        const unsigned phi = pmgr_.run(1);
        const Tick perPhi = machine_.clock().ticksPerCycle(kPmgrClock) * 4;
        machine_.scheduler().scheduleAfter(perPhi * phi,
                                           [this] { runPowerManager(); },
                                           "Power Manager");
    }

    // the 60.15 Hz interrupt on VIA1 CA1: the ii family's timing
    static constexpr unsigned kVerticalBlankDivisor = 704u * 370u;
    void tickVerticalBlank() {
        verticalBlankLine_.drive(verticalBlankDriver_, true);
        verticalBlankLine_.drive(verticalBlankDriver_, false);
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kSystemClock) * kVerticalBlankDivisor,
            [this] { tickVerticalBlank(); }, "60.15 Hz");
    }

    // the cpu glu's registers (derived from the rom)
    // +$34000 bit 0: 25 MHz strap; +$4000 bit 1: clock slowed
    // second design: +$36000 bits 1-0 the top speed (16, 20, 25, 33)
    struct CpuGluRegisters : Device {
        static constexpr Address kSpeedStrap = 0x34000;
        static constexpr Address kPowerCycle = 0x20000;
        static constexpr Address kSpeedCode = 0x36000;
        static constexpr Address kClockControl = 0x4000;
        static constexpr uint8_t kClockSlowedBit = 0x02;
        // the top-speed code for a board's clock
        static constexpr uint8_t speedCodeFor(Hertz clock) {
            return clock >= 33'000'000 ? 3u : clock >= 25'000'000 ? 2u : clock >= 20'000'000 ? 1u : 0u;
        }
        std::string name_ = "CPU GLU";
        GluHook hook;
        std::function<void()> powerCycle;
        bool fastBoard = false;
        // the 160's video power-down, +$34000 bit 1; comes up set
        bool hasVideoPowerDown = false;
        bool videoPowerDown = true;
        std::function<void()> videoPowerChanged;
        bool secondDesign = false;
        uint8_t speedCode = 0;
        bool clockSlowed = false;
        std::function<void()> clockSlowedChanged;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (hook) hook(a, c.kind, uint32_t(c.data));
            if (c.kind == AccessKind::Read && a == kSpeedStrap) {
                c.completeRead((fastBoard ? 1u : 0u) | (hasVideoPowerDown && videoPowerDown ? 2u : 0u));
                return;
            }
            if (secondDesign && c.kind == AccessKind::Read && a == kSpeedCode) {
                c.completeRead(speedCode);
                return;
            }
            if (secondDesign && c.kind == AccessKind::Read && a == kClockControl) {
                c.completeRead(clockSlowed ? kClockSlowedBit : 0u);
                return;
            }
            if (secondDesign && c.kind == AccessKind::Write && a == kClockControl) {
                const bool slowed = (c.data & kClockSlowedBit) != 0;
                c.termination = Termination::Dtack;
                if (slowed != clockSlowed) {
                    clockSlowed = slowed;
                    if (clockSlowedChanged) clockSlowedChanged();
                }
                return;
            }
            c.termination = Termination::Dtack;
            if (c.kind == AccessKind::Write && a == kSpeedStrap && hasVideoPowerDown) {
                videoPowerDown = (c.data & 2u) != 0;
                if (videoPowerChanged) videoPowerChanged();
            }
            if (c.kind == AccessKind::Write && a == kPowerCycle && powerCycle) powerCycle();
        }
    };

    const Board board_;
    // which address lines the i/o decoder looks at
    // the 140 ignores A20; the second design decodes every line
    const Address ioSelect_ = secondDesign(board_) ? 0xFFFFE000u : kIoDeviceSelect;
    const Address ioPrefix_ = secondDesign(board_) ? 0x00F00000u : 0u;
    const Address gluSelect_ = secondDesign(board_) ? 0xFFFC0000u : kCpuGluSelect;
    const Hertz cpuClock_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    M50753 pmgr_;
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    DsackResponder gluAck_{"CPU GLU /DSACK (nothing fitted)"};
    CpuGluRegisters cpuGlu_;
    VpaResponder autovector_{"autovector"};
    PortableDisplay lcd_{machine_};
    GrayScaleController gsc_{machine_};
    ExternalVideoController video_{machine_};
    // the WD90C26A's CNF: isa bus; CNF(15) picks the 165c's panel
    static constexpr uint16_t kCnfIsaBus = 0x0004;
    static constexpr uint16_t kCnfPanel400Lines = 0x8000;
    Wd90c26 wd_{machine_, uint16_t(kCnfIsaBus | (board_ == Board::PowerBook165c ? kCnfPanel400Lines : 0u))};
    Pangola pangola_{wd_};
    mutable std::vector<uint32_t> colourFrame_;
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Via via2_{"VIA2", machine_, kViaClock, 9};
    RealTimeClock rtc_{"RTC", machine_};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive externalDrive_{"external drive", false, true};
    Swim swim_{"SWIM", machine_, 9, internalDrive_, externalDrive_};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    AppleSoundChip asc_{"ASC"};
    AdbKeyboard adbKeyboard_{AdbKeyboard::kStandard};
    AdbMouse adbMouse_;

    std::array<Signal*, 8> pmBus_{};
    std::array<int, 8> pmBusDriver_{};
    Signal& pmReqLine_ = machine_.addSignal("/PMREQ", Combine::WiredAnd, true);
    Signal& pmAckLine_ = machine_.addSignal("/PMACK", Combine::WiredAnd, true);
    Signal& pmIntLine_ = machine_.addSignal("/PMINT", Combine::WiredAnd, true);
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    AdbWire adbWire_{machine_, adbLine_};
    int pmAckDriver_ = 0, pmIntDriver_ = 0, adbDriver_ = 0;
    // /SYS_PWR inverted: high while the system is powered
    Signal& powerPlaneLine_ = machine_.addSignal("system power", Combine::Exclusive);
    Signal& viaTestLine_ = machine_.addSignal("VIA TEST", Combine::Exclusive, true);
    int powerPlaneDriver_ = 0;
    PowerSupply supply_{machine_, false};
    bool systemReset_ = true;
    bool displayEnabled_ = false;
    // the power planes pulled low, so on
    uint8_t powerPlanes_ = 0;
    bool soundOff_ = false;
    Dfac dfac_;
    Signal& dfacDataLine_ = machine_.addSignal("SV0 (DFAC data)", Combine::Exclusive, true);
    Signal& dfacClockLine_ = machine_.addSignal("SV2 (DFAC clock)", Combine::Exclusive, true);
    Signal& dfacLatchLine_ = machine_.addSignal("SV1 (DFAC latch)", Combine::Exclusive, true);
    bool powerButtonDown_ = false;
    // the slider's a-d reading, at the top
    uint8_t brightnessSlider_ = 0xFF;
    std::array<uint8_t, 6> palette_{};
    std::array<uint8_t, 16 * 3> grays_{};
    bool cpuPoweredDown_ = false;
    bool shutDown_ = false;
    // P13, the charger; modelled on battery
    bool chargerAttached_ = false;
    bool resumingFromCycle_ = false;
    uint64_t cycleGeneration_ = 0;
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, true);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, false);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, true);
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, false);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    // HDI-30 pin 1, /SCSI Disk Mode: pulled high
    Signal& scsiDiskModeLine_ = machine_.addSignal("/SCSI Disk Mode", Combine::WiredAnd, true);
    // the adapter cable's ground; released until fitted
    int scsiDiskModeDriver_ = [this] {
        const int d = scsiDiskModeLine_.addDriver();
        scsiDiskModeLine_.driveTristate(d, false, false);
        return d;
    }();
    // the internal drive's /ID0-/ID2: high, id 0
    Signal* driveIdLine_[3] = {&machine_.addSignal("/ID0", Combine::WiredAnd, true),
                               &machine_.addSignal("/ID1", Combine::WiredAnd, true),
                               &machine_.addSignal("/ID2", Combine::WiredAnd, true)};
    // the internal drive's id with the lines released
    static constexpr unsigned kInternalDiskId = 0;
    // the 160/180 dn's upper bound, power-on to drive ready
    static constexpr double kSecondDesignDriveReadySeconds = 5.0;
    ScsiDisk* internalDisk_ = nullptr;
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    int verticalBlankDriver_ = verticalBlankLine_.addDriver();
    Signal& ascInterruptLine_ = machine_.addSignal("ASC IRQ", Combine::WiredAnd, true);
    Signal& scsiIrqSource_ = machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    Signal& scsiIrqLine_ = machine_.addSignal("/SCSI IRQ", Combine::WiredAnd, true);
    Signal& slotEIrqLine_ = machine_.addSignal("/IRQ slot $E", Combine::WiredAnd, true);
    int scsiIrqDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);

    M68000 cpu_;
};

// the powerbook 170 (october 1991): the 140 at 25 MHz, a 68882 (DN)
class MacintoshPowerBook170 : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock170;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook170(RomImage rom, size_t ramBytes = kFittedRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook170, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 145 (august 1992): the 140 at 25 MHz, no fpu (its DN)
class MacintoshPowerBook145 : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock170;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook145(RomImage rom, size_t ramBytes = kFittedRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook145, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 145b (1993): 4 MB soldered, nothing else differs
class MacintoshPowerBook145B : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock170;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook145B(RomImage rom, size_t ramBytes = kFittedRam,
                           std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook145B, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 160 (october 1992): the second design at 25 MHz (its DN)
class MacintoshPowerBook160 : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock170;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook160(RomImage rom, size_t ramBytes = kFittedRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook160, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 180 (october 1992): the 160 at 33 MHz, a 68882 (its DN)
class MacintoshPowerBook180 : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock180;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook180(RomImage rom, size_t ramBytes = kFittedRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook180, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 165 (1993): the 160 at 33 MHz, no fpu (its DN)
class MacintoshPowerBook165 : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock180;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook165(RomImage rom, size_t ramBytes = kFittedRam,
                          std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook165, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 165c (1993): 33 MHz, 68882, a 640 x 400 colour fstn
class MacintoshPowerBook165c : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock180;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook165c(RomImage rom, size_t ramBytes = kFittedRam,
                           std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook165c, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

// the powerbook 180c (1993): the 165c with a 640 x 480 active matrix
class MacintoshPowerBook180c : public MacintoshPowerBook140 {
public:
    static constexpr Hertz kCpuClock = kCpuClock180;
    static constexpr size_t kFittedRam = 4u * 1024u * 1024u;

    MacintoshPowerBook180c(RomImage rom, size_t ramBytes = kFittedRam,
                           std::vector<uint8_t> pmgrRom = {}, unsigned unused = 0)
        : MacintoshPowerBook140(Board::PowerBook180c, std::move(rom), ramBytes,
                                std::move(pmgrRom), unused) {}
};

}  // namespace happymac
