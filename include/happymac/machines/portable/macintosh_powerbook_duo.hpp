// macintosh_powerbook_duo.hpp - the duo 210, 230, 250, 270c, 280, 280c and powerbook 150 (experimental power manager)
// references: PowerBook Duo 210 and 230 Developer Note ("DN"); the Duo 250, 270c, 280/280c and PowerBook 150 Developer Notes; Metropolis EVT schematic; Apple's ROM source (PowerMgrPrimitives.a, HardwarePrivateEqu.a); the ROMs ECFA989B, 0024D346, 015621D7, FDA22562

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/ide/ata_disk.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/color_screen_controller.hpp"
#include "happymac/devices/power/duo_battery.hpp"
#include "happymac/devices/power/powerbook150_battery.hpp"
#include "happymac/devices/expansion/duo_dock.hpp"
#include "happymac/devices/power/duo_power_manager.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/video/gray_scale_controller.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/dsack_responder.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// a 68030 with the msc, gsc, combo, dfac and a 68HC05 power manager (DN)
// experimental: the power manager's 512-byte mask rom, never dumped
// the rom loads its program, which is apple's; the board is modelled
class MacintoshPowerBookDuo {
public:
    // --- the map: DN figures 2-3 to 2-5 and the rom's base table ---
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kRomBase = 0x40800000;  // base table bit 0
    static constexpr size_t kRomSize = 1024u * 1024u;  // one megabyte
    // the rom addresses the devices at $50F00000 up, as the powerbook 160
    static constexpr Address kIoPrefix = 0x00F00000;
    static constexpr Address kIoSelect = 0xFFFFE000;
    static constexpr Address kVia1Base = 0x50000000;     // bit 2
    static constexpr Address kSccBase = 0x50004000;      // bits 3, 4
    static constexpr Address kScsiDrqBase = 0x50006000;  // bit 10
    static constexpr Address kScsiBase = 0x50010000;     // bit 8
    static constexpr Address kScsiNoDrqBase = 0x50012000;// bit 9
    static constexpr Address kSoundBase = 0x50014000;    // bit 12
    static constexpr Address kSwimBase = 0x50016000;     // bit 5
    static constexpr Address kGscBase = 0x50020000;      // bit 14
    // the powerbook 150's ide interface: base-table entry 27, its record only
    static constexpr Address kIdeBase = 0x5001A000;      // bit 27
    static constexpr Address kMscBase = 0x50026000;      // bit 13
    // "reserved for apple" above the aiv (DN figure 2-4)
    static constexpr Address kMscReservedBase = 0x50028000;
    // the sleep register (DN figure 2-4)
    static constexpr Address kSleepRegister = 0x500A0000;
    // the cpu id register at $5FFFFFFC
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    // the lcd buffer, 128 KB at $60000000 (DN figure 2-5)
    static constexpr Address kLcdFrameBuffer = 0x60000000;
    static constexpr Address kLcdSpace = 0x00800000;
    // the powerbook 150's panel: id 4, 640 x 480 (its DN)
    static constexpr uint8_t k150PanelId = 4;
    static constexpr unsigned k150PanelLines = 480;

    // 4 MB on the board; cards of 4 or 8 MB (DN)
    static constexpr size_t kPermanentRam = 4u * 1024u * 1024u;
    static constexpr Address kRamSpace = 0x10000000;
    // ram space to $02800000, 40 MB (DN figure 2-3)
    static constexpr Address kRamDecoded = 0x02800000;

    static constexpr Hertz kCpuClock210 = 25'000'000;
    static constexpr Hertz kCpuClock230 = 33'000'000;
    // the msc's 15.6672 MHz clock (DN); the via at a twentieth
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kViaAccessRate = 2'000'000;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr Hertz kPmgrClock = DuoPowerManager::kFastHz;

    // the 250: the 230 with an active-matrix panel (its DN)
    // the 270c: a 68882 and the csc; the 280/280c: an MC68LC040 behind the mbt
    // the powerbook 150: the 230's board in the 145b's case, an ide drive
    enum class Board { Duo210, Duo230, Duo250, Duo270c, Duo280, Duo280c, PowerBook150 };
    static constexpr Hertz boardClock(Board b) {
        return b == Board::Duo210 ? kCpuClock210 : kCpuClock230;
    }
    // the csc in the gsc's place: 270c, 280, 280c
    static constexpr bool colourBoard(Board b) {
        return b == Board::Duo270c || b == Board::Duo280 || b == Board::Duo280c;
    }
    // the MC68LC040 boards (280 DN)
    static constexpr bool mc68040Board(Board b) {
        return b == Board::Duo280 || b == Board::Duo280c;
    }
    // the 270c's own 68882 (its DN)
    static constexpr bool internalFpuBoard(Board b) { return b == Board::Duo270c; }
    // RAS(7), ram to 40 MB: the 280's connector and the 150's adapter
    static constexpr bool rasSevenBoard(Board b) {
        return mc68040Board(b) || b == Board::PowerBook150;
    }
    // the cpu id: $A55A and the low word each product record matches
    // read only: the rom checks writes do not stick
    static constexpr uint32_t cpuId(Board b) {
        switch (b) {
            case Board::Duo210: return 0xA55A1004u;
            case Board::Duo230: return 0xA55A1005u;
            case Board::Duo250: return 0xA55A1006u;
            // the 280 and 280c: $A55A1000, one record (their DN)
            case Board::Duo280:
            case Board::Duo280c: return 0xA55A1000u;
            // the 150: $A55A1001, its rom's one record
            case Board::PowerBook150: return 0xA55A1001u;
            default: return 0xA55A1002u;
        }
    }

    MacintoshPowerBookDuo(Board board, RomImage rom, size_t ramBytes)
        : board_(board),
          cpuClock_(boardClock(board)),
          rom_(std::move(rom)),
          machine_(boardName(board), AddressDecoder::Unmapped::BusError),
          ram_("RAM", ramBytes < kPermanentRam ? kPermanentRam : ramBytes),
          romDevice_("ROM", rom_.bytes()),
          cpu_(machine_, mc68040Board(board) ? M68000::Model::Mc68040 : M68000::Model::Mc68030) {
        cpuIdDevice_.value = cpuId(board_);
        // the 280's grayscale panel on the csc, the 250's (its DN)
        if (board_ == Board::Duo280)
            csc_.setPanel(ColorScreenController::kGrayActiveMatrixPanel,
                          ColorScreenController::kGrayPanelLines, false);
        // the 150's fstn panel: id 4, 640 x 480 (its DN)
        if (board_ == Board::PowerBook150) {
            gsc_.setPanel(k150PanelId, k150PanelLines);
            // its keyboard and trackball are adb devices
            adbWire_.addDevice(adbKeyboard_);
            adbWire_.addDevice(adbMouse_);
        }
        sleepRegister_.write = [this](uint8_t value) { nap(value); };
        configureClocks();
        configureWaitStates();
        configureDecoder();
        configureWiring();
        if (colourBoard(board_)) {
            // the csc's vertical-blanking request is the aiv's video line, bit 6
            csc_.onInterrupt([this](bool asking) {
                msc_.setSlotLine(kBuiltInVideoLine, asking);
                updateInterruptLines();
            });
        }
    }

    static const char* boardName(Board b) {
        switch (b) {
            case Board::Duo230: return "Macintosh PowerBook Duo 230";
            case Board::Duo250: return "Macintosh PowerBook Duo 250";
            case Board::Duo270c: return "Macintosh PowerBook Duo 270c";
            case Board::Duo280: return "Macintosh PowerBook Duo 280";
            case Board::Duo280c: return "Macintosh PowerBook Duo 280c";
            case Board::PowerBook150: return "Macintosh PowerBook 150";
            default: return "Macintosh PowerBook Duo 210";
        }
    }

    const MachineProfile& profile() const {
        switch (board_) {
            case Board::Duo230: return profileFor(MachineKind::MacintoshPowerBookDuo230);
            case Board::Duo250: return profileFor(MachineKind::MacintoshPowerBookDuo250);
            case Board::Duo270c: return profileFor(MachineKind::MacintoshPowerBookDuo270c);
            case Board::Duo280: return profileFor(MachineKind::MacintoshPowerBookDuo280);
            case Board::Duo280c: return profileFor(MachineKind::MacintoshPowerBookDuo280c);
            case Board::PowerBook150: return profileFor(MachineKind::MacintoshPowerBook150);
            default: return profileFor(MachineKind::MacintoshPowerBookDuo210);
        }
    }
    Board board() const { return board_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
    Via& via() { return via1_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    DuoPowerManager& powerManager() { return pmgr_; }
    // the power manager's mask rom from a dump; empty keeps the fiction
    void fitMaskRom(const std::vector<uint8_t>& image) {
        if (!image.empty()) pmgr_.fitMaskRom(image);
    }
    GrayScaleController& gsc() { return gsc_; }
    ColorScreenController& csc() { return csc_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { asc_.setJackPlugged(plugged); }
    FloppyDrive& internalDrive() { return floppyDrive_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }

    // colour boards resolve 0xFFRRGGBB; others 16 greys
    const uint8_t* panelPixels() const {
        if (colourBoard(board_)) return reinterpret_cast<const uint8_t*>(csc_.frame());
        return gsc_.frame();
    }
    unsigned panelWidth() const { return GrayScaleController::kWidth; }
    unsigned panelHeight() const {
        return colourBoard(board_) ? csc_.panelLines() : gsc_.panelLines();
    }
    unsigned panelBytesPerLine() const {
        return colourBoard(board_) ? ColorScreenController::kWidth * 4u : gsc_.bytesPerLine();
    }
    unsigned panelBitsPerPixel() const { return colourBoard(board_) ? 32u : 8u; }
    unsigned long long panelFrames() const {
        return colourBoard(board_) ? csc_.frameCount() : gsc_.frameCount();
    }
    // 16 greys, 0 white and 15 black; no backlight yet
    const uint8_t* panelPalette() {
        if (colourBoard(board_)) return nullptr;
        for (unsigned g = 0; g < 16; ++g) {
            const uint8_t level = uint8_t(255.0 * double(15 - g) / 15.0 + 0.5);
            grays_[g * 3 + 0] = grays_[g * 3 + 1] = grays_[g * 3 + 2] = level;
        }
        return grays_.data();
    }

    // an instrument: each access to the msc's registers
    using MscHook = std::function<void(Address offset, AccessKind, uint32_t value)>;
    void onMscAccess(MscHook h) { msc_.hook = std::move(h); }

    // powered: the power manager's port G bit 5
    bool supplyOn() const { return supply_.on(); }
    // asleep: system off while the msc holds the processor off (DN)
    bool asleep() const { return !supply_.on() && sleeping_; }
    // the power key: port A bit 5, low while pressed
    void powerKey(bool down) {
        powerKeyDown_ = down;
        pmgr_.pinsChanged();
    }

    // the rear on/off button is the power manager's reset (DN; Metropolis sheet 9)
    // with its sram lost, the only way to start the duo
    static constexpr std::array<const char*, 1> kFrontPanelButtons = {"On/Off Button (rear panel)"};
    void frontPanelButton(unsigned, bool down) { pmgr_.holdReset(down); }

    // a key by transition code
    // docked, or on the 150, keyboard and mouse are adb devices
    bool keyboardOnAdb() const { return dock_.fitted() || board_ == Board::PowerBook150; }
    void key(uint8_t transitionCode, bool down) {
        if (keyboardOnAdb()) {
            adbKeyboard_.key(static_cast<uint8_t>((transitionCode >> 1) & 0x7Fu), down);
            return;
        }
        keysDown_[(transitionCode >> 1) & 0x7Fu] = down;
        pmgr_.pinsChanged();
    }
    void moveMouse(int dx, int dy) {
        if (keyboardOnAdb()) adbMouse_.move(dx, dy);
        else pmgr_.trackballMove(dx, dy);
    }
    void setMouseButton(bool down) {
        if (keyboardOnAdb()) adbMouse_.setButton(down);
        else pmgr_.trackballButton(down);
    }

    // the battery kept the clock and pram in the power manager (DN)
    void restoreBattery(uint32_t seconds, const uint8_t* pram) {
        pmgr_.setSeconds(seconds);
        if (pram)
            for (unsigned i = 0; i < 256; ++i) pmgr_.setParameterRam(i, pram[i]);
    }
    uint8_t batteryParameterRam(unsigned i) { return pmgr_.parameterRam(i); }
    uint32_t batterySeconds() { return pmgr_.seconds(); }

    // the power manager's running ahead, exact, for speed
    void setMicrocontrollerRunAhead(bool on) {
        pmgr_.setRunAhead(on);
        adbWire_.setQuiet(on);
    }
    // the power adapter: port G bit 6
    void setChargerConnected(bool in) {
        runBattery();
        adapter_ = in;
        runBattery();
        pmgr_.pinsChanged();
    }
    // the main battery pack; the 150's is its nicad pack
    void setBatteryFitted(bool fitted) {
        runBattery();
        pmgr_.inputChanged();  // the 150's pack shows on port D
        if (board_ == Board::PowerBook150) pack150_.setFitted(fitted);
        else battery_.setFitted(fitted);
    }
    void setBatteryCharge(double charge) {
        runBattery();
        if (board_ == Board::PowerBook150) pack150_.setCharge(charge);
        else battery_.setCharge(charge);
    }
    DuoBattery& battery() {
        runBattery();
        return battery_;
    }
    PowerBook150Battery& battery150() {
        runBattery();
        return pack150_;
    }
    bool hasNiCadPack() const { return board_ == Board::PowerBook150; }

    // dock in a duo dock before power-on: rom, vram simm, 68882 (DN ch. 14, 15)
    // the dock's swim ii and drive stand in swim_ and floppyDrive_
    void fitDock(std::vector<uint8_t> rom, bool vramSimm, bool fpu = false) {
        if (dock_.fitted()) return;
        dock_.fit(std::move(rom));
        dock_.fitVramSimm(vramSimm);
        dock_.fitFpu(fpu);
        updateCoprocessor();
        dock_.attach(machine_.decoder());
        dock_.video().attachInterrupt(slotEInterrupt_);
        slotEInterrupt_.observe([this](bool) { updateInterruptLines(); });
        dock_.attachScc(machine_.scheduler(), machine_.clock(), sccInterrupt_);
        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);
        dock_.attachScsi(machine_.scheduler(), machine_.clock(),
                         Tick(double(machine_.clock().masterRate()) *
                              double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        adapter_ = true;
    }
    // the dock's scsi bus; nothing answers undocked
    ScsiBus& scsiBusExternal() { return dock_.scsiBus(); }

    // fit the powerbook 150's internal ide drive before power-on
    void fitIdeDisk(std::vector<uint8_t> blocks, AtaDisk::Identity identity) {
        if (board_ != Board::PowerBook150) return;
        ideDisk_ = std::make_unique<AtaDisk>("IDE disk", std::move(blocks), std::move(identity));
        ideDisk_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        ideInterface_.drive = ideDisk_.get();
        ideDisk_->onInterrupt([this](bool asserted) {
            ideInterrupt_ = asserted;
            updateInterruptLines();
        });
        updateIdePower();
    }
    AtaDisk* ideDisk() { return ideDisk_.get(); }

    // the 150's drive: a quantum daytona 127AT, the user's choice
    // only what is not in doubt is claimed; chs is a convention
    static AtaDisk::Identity powerBook150Drive(size_t blocks) {
        AtaDisk::Identity id;
        id.model = "QUANTUM DAYTONA127A";
        id.configuration = 0x0040;
        id.heads = 16;
        id.sectorsPerTrack = 63;
        const size_t cylinders = blocks / (16u * 63u);
        id.cylinders = uint16_t(cylinders > 0xFFFF ? 0xFFFF : cylinders);
        id.lba = true;
        id.pioMode = 0;
        return id;
    }
    void fitIdeDisk(std::vector<uint8_t> blocks) {
        const size_t n = blocks.size() / AtaDisk::kSectorBytes;
        fitIdeDisk(std::move(blocks), powerBook150Drive(n));
    }
    bool docked() const { return dock_.fitted(); }
    // the dock port's adb devices and wire, for instruments
    AdbMouse& adbMouse() { return adbMouse_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbWire& adbWire() { return adbWire_; }
    DuoDock& dock() { return dock_; }
    // the dock's video; no monitor answers undocked
    ExternalVideoController& externalVideo() { return dock_.video(); }
    void connectMonitor(const Monitor& m) {
        if (dock_.fitted()) dock_.video().connectMonitor(m);
    }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        if (dock_.fitted()) dock_.reset();
        if (colourBoard(board_)) csc_.reset();
        // the drive's /IDE_RESET follows the system's reset (DN table 2-1)
        if (ideDisk_) {
            ideDisk_->setResetLine(true);
            ideDisk_->setResetLine(false);
        }
        asc_.reset();
        msc_.latched = 0;
        updateInterruptLines();
        updateCoprocessor();
        machine_.decoder().setMode(MapMode::Overlay);
    }

    // which 68882 is the coprocessor: the dock's wins (270c DN)
    // msc register 0 bit 0 set holds the internal one off (derived from the rom)
    // the MC68LC040 has no coprocessor interface (280 DN)
    void updateCoprocessor() {
        if (mc68040Board(board_))
            cpu_.detachFloatingPoint();
        else if (dock_.fitted() && dock_.fpuFitted())
            cpu_.attachFloatingPoint(dock_.fpu());
        else if (internalFpuBoard(board_) && (msc_.regs[0] & kMscInternalFpuOff) == 0)
            cpu_.attachFloatingPoint(internalFpu_);
        else
            cpu_.detachFloatingPoint();
    }

    void powerOn() {
        resetDevices();
        if (colourBoard(board_)) {
            csc_.setPowered(false);
            csc_.start();
        } else {
            gsc_.setPowered(false);
            gsc_.start();
        }
        if (dock_.fitted()) {
            dock_.video().setPowered(false);
            dock_.video().start();
        }
        // the power manager runs from the moment the board has a battery
        pmgr_.reset();
        pmgr_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kPmgrClock));
        machine_.setResetOutput([this] { resetDevices(); });
        tickVerticalBlank();
        cpu_.reset();
        cpu_.holdInReset(true);
        updateCpuPower();
    }

private:
    // the 60.15 Hz interrupt on VIA1 CA1: the ii family's timing
    static constexpr unsigned kVerticalBlankDivisor = 704u * 370u;
    void tickVerticalBlank() {
        verticalBlankLine_.drive(verticalBlankDriver_, true);
        verticalBlankLine_.drive(verticalBlankDriver_, false);
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kSystemClock) * kVerticalBlankDivisor,
            [this] { tickVerticalBlank(); }, "60.15 Hz");
    }

    void configureClocks() {
        machine_.clock().addDomain(cpuClock_);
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
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(cpuClock_));
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // wait states taken from the powerbook 160's (DN gives none)
    // the 280's mbt: five clocks a cycle; the floppy driver bounds it
    static constexpr unsigned kMbtTranslationClocks = (1u + 3u + 1u) - 2u;
    void configureWaitStates() {
        const bool fast = cpuClock_ >= kCpuClock230;
        const unsigned mbt = mc68040Board(board_) ? kMbtTranslationClocks : 0u;
        const unsigned ram = 3u + mbt;
        const unsigned rom = (fast ? 5u : 4u) + mbt;
        machine_.setWaitStates([this, ram, rom, mbt](const BusCycle& cycle) -> unsigned {
            const unsigned via = unsigned(cpuClock_ / kViaAccessRate) - 2u + mbt;
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            if (block == 0x00000000u) return ram;
            if (block == kBlockRom) return rom;
            if ((a & kIoSelect & ~kIoPrefix) == kVia1Base) return via;
            if ((a & kIoSelect & ~kIoPrefix) == kSccBase)
                return 1u + mbt + sccRecovery_.holdOff(machine_, cpuClock_, 2u + 1u);
            return 1u + mbt;
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        // the overlay ends on the first access to $4xxxxxxx (DN)
        d.leaveOverlayOnAccessWithin(0x40000000, 0x4FFFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xF0000000;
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

        // ram space to $027FFFFF; banks where the msc places them
        ramBanks_.ram = &ram_;
        ramBanks_.nothingFitted = &mscAck_;
        ramBanks_.configuration = &msc_.regs[kMscRamConfiguration];
        // banks 0-6, or 0-7 with RAS(7)
        ramBanks_.configure(RamBanks::fitted(ram_.size(), rasSevenBoard(board_) ? 8u : 7u));
        for (Address base = 0; base < kRamDecoded; base += 0x100000) {
            DecodeRule r;
            r.name = "RAM";
            r.significant = 0xFFF00000u;
            r.match = base;
            r.select = 0x000FFFFF;
            r.deviceOffset = base;
            r.modes = MapMode::Normal;
            r.device = &ramBanks_;
            d.addRule(r);
        }

        // the 270c's csc takes the gsc's place and the lcd space
        const bool colour = colourBoard(board_);
        DecodeRule frameBuffer;
        frameBuffer.name = colour ? "LCD frame buffer (CSC)" : "LCD frame buffer (GSC)";
        frameBuffer.significant = 0xFF800000u;
        frameBuffer.match = kLcdFrameBuffer;
        frameBuffer.select = static_cast<Address>(
            (colour ? ColorScreenController::kVideoRamBytes : GrayScaleController::kVideoRamBytes) - 1);
        frameBuffer.modes = MapMode::Any;
        frameBuffer.device = colour ? &csc_.videoRam() : &gsc_.videoRam();
        d.addRule(frameBuffer);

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
            r.significant = kIoSelect;
            r.match = base | kIoPrefix;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        io("VIA1 (MSC)", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        io("SCC (Combo)", kSccBase, &scc_, 0x0007, Termination::Dtack);
        io("SCSI (Combo)", kScsiBase, &scsi_, 0x0270, Termination::Dtack);
        io("SCSI pseudo-DMA (DRQ)", kScsiDrqBase, &scsi_, 0x0270, Termination::Dtack, 0x0200);
        io("SCSI pseudo-DMA", kScsiNoDrqBase, &scsi_, 0x0270, Termination::Dtack, 0x0200);
        io("Sound (MSC)", kSoundBase, &asc_, 0x1FFF, Termination::Dtack);
        io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        if (colour) io("CSC", kGscBase, &csc_.registers(), 0x1FFF, Termination::Dtack);
        else io("GSC", kGscBase, &gsc_.registers(), 0x1FFF, Termination::Dtack);
        io("MSC", kMscBase, &msc_, 0x1FFF, Termination::Dtack);
        io("MSC sleep register", kSleepRegister, &sleepRegister_, 0x1FFF, Termination::Dtack);
        mscReserved_.hook = &msc_.hook;
        io("MSC reserved", kMscReservedBase, &mscReserved_, 0x1FFF, Termination::Dtack);
        if (board_ == Board::PowerBook150) {
            // 16 bits wide: the interface sizes each access itself
            DecodeRule ide;
            ide.name = "IDE (PowerBook 150)";
            ide.significant = kIoSelect;
            ide.match = kIdeBase | kIoPrefix;
            ide.select = IdeInterface::kSelect;
            ide.modes = MapMode::Any;
            ide.device = &ideInterface_;
            ide.termination = Termination::Dtack;
            d.addRule(ide);
        }

        DecodeRule cpuIdRule;
        cpuIdRule.name = "CPU ID";
        cpuIdRule.significant = 0xFFFFFFFCu;
        cpuIdRule.match = kCpuIdRegister;
        cpuIdRule.select = 0x3;
        cpuIdRule.modes = MapMode::Any;
        cpuIdRule.device = &cpuIdDevice_;
        d.addRule(cpuIdRule);

        AppleSoundChip::Variant sound;
        sound.version = 0xB0;
        sound.waveTables = false;
        sound.fifoLevelBits = true;
        sound.secondFifoLevelBits = true;
        sound.soundInput = true;
        sound.recordRateBitInverted = true;
        asc_.setVariant(sound);
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    void configureWiring() {
        // --- the power manager's link ---
        // VIA1's shift register on an external clock; request and ack in msc reg 0
        // /PMINT is CB1; the shift clock is its own net (measured)
        via1_.attachShiftClock(serialClockLine_);
        via1_.attachCb1(pmIntLine_);
        // the msc's via flags clear only by a write to the flag register
        via1_.setPortAccessClearsFlags(false);
        via1_.attachCa1(verticalBlankLine_);
        via1_.attachCb2(serialDataLine_);
        serialClockDriver_ = serialClockLine_.addDriver();
        serialDataDriver_ = serialDataLine_.addDriver();
        pmAckDriver_ = pmAckLine_.addDriver();
        pmReqDriver_ = pmReqLine_.addDriver();
        pmIntDriver_ = pmIntLine_.addDriver();
        // a new driver drives low; each released until its owner drives
        serialClockLine_.driveTristate(serialClockDriver_, true, false);
        serialDataLine_.driveTristate(serialDataDriver_, true, false);
        pmAckLine_.driveTristate(pmAckDriver_, true, false);
        pmReqLine_.driveTristate(pmReqDriver_, true, false);
        pmIntLine_.driveTristate(pmIntDriver_, true, false);
        msc_.reqLine = &pmReqLine_;
        msc_.reqDriver = pmReqDriver_;
        msc_.ackLine = &pmAckLine_;
        msc_.interruptChanged = [this] { updateInterruptLines(); };
        msc_.firstRegisterWritten = [this] { updateCoprocessor(); };
        pmReqLine_.observe([this](bool) { pmgr_.pinsChanged(); });
        // asleep, the msc waits for the power manager's interrupt (DN)
        pmIntLine_.observe([this](bool level) {
            pmgr_.inputChanged();
            if (!level && sleeping_) napInterrupt();
        });

        DuoPowerManager::Pins pins;
        pins.portLevel = [this](unsigned port) { return pmgrPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            pmgrPortDriven(port, driven, level);
        };
        // a-d 0-4 the pack and temperature; 5-7 read mid-scale
        pins.analog = [this](unsigned channel) {
            runBattery();
            if (board_ == Board::PowerBook150) return pack150_.channel(channel);
            return battery_.channel(channel);
        };
        pins.charger = [this](uint8_t control, uint8_t level) {
            runBattery();
            charger_ = (control & kChargerEnable) ? level : 0;
            runBattery();
        };
        pins.serialClock = [this](bool level) {
            serialClockLine_.drive(serialClockDriver_, level);
        };
        // the power manager's mosi and miso meet the via's CB2
        pins.serialDataOut = [this](bool level) {
            serialDataLine_.driveTristate(serialDataDriver_, level, !via1_.shiftsOut());
        };
        pins.serialDataIn = [this] { return serialDataLine_.level(); };
        // the power manager's adb pin; undocked, an open line
        adbDriver_ = adbLine_.addDriver();
        adbLine_.driveTristate(adbDriver_, false, false);
        pins.adbPullLow = [this](bool low) { adbLine_.driveTristate(adbDriver_, false, low); };
        pins.adbLevel = [this] { return adbLine_.level(); };
        adbLine_.observe([this](bool) { pmgr_.adbLineChanged(); });
        pmgr_.setPins(pins);
        setMicrocontrollerRunAhead(true);
        // the 150's image drives PG7 and PI6 without direction bits
        if (board_ == Board::PowerBook150) {
            pmgr_.addFixedOutputs(DuoPowerManager::kG, 0x80);
            pmgr_.addFixedOutputs(DuoPowerManager::kI, 0x40);
        }

        supplyLineDriver_ = supplyLine_.addDriver();
        supplyLine_.drive(supplyLineDriver_, false);
        supply_.attachPowerFailWarning(supplyLine_);
        supply_.observe([this](bool) {
            runBattery();
            gsc_.setPowered(supply_.on());
            csc_.setPowered(supply_.on());
            dock_.video().setPowered(supply_.on() && dock_.fitted());
            updateIdePower();
            pmgr_.pinsChanged();
            updateCpuPower();
        });

        // the floppy adapter's superdrive regulates its own speed
        floppyDrive_.setSelfRegulating(true);

        scc_.attachInterrupt(sccInterrupt_);
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        // the sound fifo and scsi flags, latched as their sources assert
        asc_.attachInterrupt(soundInterrupt_);
        soundInterrupt_.observe([this](bool level) {
            if (!level) msc_.latch(MscRegisters::kSoundFlag);
        });
        scsi_.attachInterrupt(scsiInterrupt_);
        scsiInterrupt_.observe([this](bool level) {
            if (level) msc_.latch(MscRegisters::kScsiFlag);
        });
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateInterruptLines() {
        // the dock's /SLOT E IRQ and the 150's INTRQ: an aiv slot line
        msc_.setSlotLine(kSlotELine, !slotEInterrupt_.level() || ideInterrupt_);
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (msc_.interruptAsserted()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
        if (level && !sleeping_) napInterrupt();
    }

    // --- the keyboard ---
    // the matrix as adb key codes, read from the image's scan table
    static constexpr uint8_t kKeyMatrix[11][8] = {
        {0x30, 0x00, 0x35, 0x00, 0x00, 0x0C, 0x06, 0x00},
        {0x0D, 0x07, 0x63, 0x61, 0x01, 0x13, 0x32, 0x12},
        {0x0F, 0x02, 0x00, 0x08, 0x00, 0x15, 0x0E, 0x14},
        {0x10, 0x05, 0x62, 0x60, 0x03, 0x16, 0x11, 0x17},
        {0x22, 0x26, 0x09, 0x00, 0x04, 0x00, 0x20, 0x1A},
        {0x7E, 0x25, 0x00, 0x0B, 0x28, 0x1C, 0x1F, 0x19},
        {0x23, 0x00, 0x00, 0x2D, 0x29, 0x1D, 0x21, 0x1B},
        {0x1E, 0x27, 0x2E, 0x2B, 0x2F, 0x0A, 0x00, 0x00},
        {0x00, 0x00, 0x34, 0x00, 0x2C, 0x18, 0x2A, 0x33},
        {0x3E, 0x3D, 0x31, 0x3B, 0x3C, 0x00, 0x24, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    };
    // A's place: row 2, column 4, the user's choice; no source draws it
    static constexpr unsigned kKeyARow = 2, kKeyAColumn = 4;
    static_assert(kKeyMatrix[kKeyARow][kKeyAColumn] == 0x00, "A's place must be a $00 entry");
    // the powerbook 150's matrix: the same pins, its own table
    static constexpr uint8_t kKeyMatrix150[11][8] = {
        {0x00, 0x00, 0x00, 0x00, 0x30, 0x3B, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x01, 0x06},
        {0x00, 0x00, 0x00, 0x00, 0x0D, 0x3E, 0x3D, 0x07},
        {0x00, 0x00, 0x00, 0x00, 0x0E, 0x02, 0x00, 0x08},
        {0x00, 0x00, 0x00, 0x00, 0x0F, 0x3C, 0x03, 0x09},
        {0x7E, 0x00, 0x00, 0x00, 0x34, 0x20, 0x0B, 0x31},
        {0x35, 0x12, 0x13, 0x14, 0x22, 0x33, 0x04, 0x00},
        {0x15, 0x32, 0x05, 0x2A, 0x28, 0x25, 0x26, 0x2D},
        {0x17, 0x11, 0x10, 0x21, 0x23, 0x29, 0x2B, 0x2E},
        {0x16, 0x1A, 0x1C, 0x19, 0x1E, 0x27, 0x2C, 0x0A},
        {0x18, 0x1B, 0x1D, 0x1F, 0x00, 0x24, 0x2F, 0x00},
    };
    // A's place on the 150: row 3, column 6, by the duo's rule
    static constexpr unsigned kKeyARow150 = 3, kKeyAColumn150 = 6;
    static_assert(kKeyMatrix150[kKeyARow150][kKeyAColumn150] == 0x00, "A's place must be a $00 entry");
    // the modifiers: port B bits 3-7, low while held
    static constexpr uint8_t kModifierCodes[5] = {0x37, 0x36, 0x38, 0x3A, 0x39};

    // rows pulled low by a closed switch in a driven column
    uint8_t keyboardRows(bool portA) const {
        uint8_t v = 0xFF;
        const bool jedi = board_ == Board::PowerBook150;
        const auto& matrix = jedi ? kKeyMatrix150 : kKeyMatrix;
        const unsigned aRow = jedi ? kKeyARow150 : kKeyARow;
        const unsigned aColumn = jedi ? kKeyAColumn150 : kKeyAColumn;
        for (unsigned row = 0; row < 11; ++row) {
            if ((row < 8) != portA) continue;
            for (unsigned column = 0; column < 8; ++column) {
                const uint8_t code = matrix[row][column];
                const bool isSwitch = code || (row == aRow && column == aColumn);
                if (!isSwitch || !keysDown_[code] || !(columnsLow_ & (1u << column))) continue;
                v = static_cast<uint8_t>(v & ~(1u << (portA ? row : row - 8)));
            }
        }
        if (!portA)
            for (unsigned bit = 0; bit < 5; ++bit)
                if (keysDown_[kModifierCodes[bit]]) v = static_cast<uint8_t>(v & ~(1u << (bit + 3)));
        return v;
    }

    // --- the power manager's pins ---
    // an expansion device is always plugged: the dock or the floppy adapter
    bool expansionDevicePlugged() const { return true; }

    uint8_t pmgrPortLevel(unsigned port) {
        switch (port) {
        case DuoPowerManager::kA: {
            uint8_t v = keyboardRows(true);
            if (powerKeyDown_) v = static_cast<uint8_t>(v & ~0x20u);
            return v;
        }
        case DuoPowerManager::kB:
            return keyboardRows(false);
        case DuoPowerManager::kD: {
            // bit 6: /SLOT IN, grounded by the dock or floppy adapter (DN)
            uint8_t v = 0xFF;
            if (expansionDevicePlugged()) v = static_cast<uint8_t>(v & ~0x40u);
            // the 150's bit 7: its pack present
            if (board_ == Board::PowerBook150 && !pack150_.presentLine(packSense_))
                v = static_cast<uint8_t>(v & ~0x80u);
            return v;
        }
        case DuoPowerManager::kF: {
            uint8_t v = 0xFF;
            if (!pmReqLine_.level()) v = static_cast<uint8_t>(v & ~0x40u);
            if (!pmIntLine_.level()) v = static_cast<uint8_t>(v & ~0x04u);
            // bit 1: PFW*, read back
            if (!expansionPower_) v = static_cast<uint8_t>(v & ~0x02u);
            return v;
        }
        case DuoPowerManager::kG: {
            // bit 3: +5V EXT SENSE, the expansion power (Metropolis sheet)
            // bit 6: the power adapter, high while in (DN)
            uint8_t v = static_cast<uint8_t>(0xFF & ~0x48u);
            if (expansionPower_) v = static_cast<uint8_t>(v | 0x08u);
            if (adapter_) v = static_cast<uint8_t>(v | 0x40u);
            return v;
        }
        case DuoPowerManager::kE: {
            // bit 7: the pack's one-wire id
            uint8_t v = 0xFF;
            if (battery_.wireLow(nowMicroseconds())) v = static_cast<uint8_t>(v & ~0x80u);
            return v;
        }
        default:
            return 0xFF;
        }
    }

    void pmgrPortDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto low = [&](unsigned bit) { return (driven & (1u << bit)) && !(level & (1u << bit)); };
        auto high = [&](unsigned bit) { return (driven & (1u << bit)) && (level & (1u << bit)); };
        switch (port) {
        case DuoPowerManager::kC: {
            // the keyboard's columns: a pin driven low selects its column
            uint8_t columns = 0;
            for (unsigned bit = 0; bit < 8; ++bit)
                if (low(bit)) columns = static_cast<uint8_t>(columns | (1u << bit));
            columnsLow_ = columns;
            break;
        }
        case DuoPowerManager::kE:
            // the 150's bit 7 is not the one-wire line
            if (board_ != Board::PowerBook150 && low(7) != wireLow_) {
                wireLow_ = low(7);
                battery_.wireDriven(wireLow_, nowMicroseconds());
            }
            // bit 2: MSCRESET*, the system's reset, low asserted (Metropolis sheet 9)
            systemReset_ = !((driven & 0x04u) && (level & 0x04u));
            updateCpuPower();
            break;
        case DuoPowerManager::kF:
            pmIntLine_.driveTristate(pmIntDriver_, false, low(2));
            // bit 1: PFW*, the expansion power; R13 pulls it low
            if (driven & 0x02u) expansionPower_ = (level & 0x02u) != 0;
            else if (!expansionDevicePlugged()) expansionPower_ = false;
            // the 150's drive power, through its command $10
            if (board_ == Board::PowerBook150 && low(7) != ideSupplySwitched_) {
                ideSupplySwitched_ = low(7);
                updateIdePower();
            }
            break;
        case DuoPowerManager::kG:
            supplyLine_.drive(supplyLineDriver_, low(5));
            // the 150's bit 7: the charger's top-off rate
            if (board_ == Board::PowerBook150) {
                runBattery();
                charger150_.topOff = high(7);
                runBattery();
            }
            break;
        case DuoPowerManager::kI:
            // the 150's charger: bit 3 on, bit 2 fast; bit 6 the presence line
            if (board_ == Board::PowerBook150) {
                runBattery();
                charger150_.on = high(3);
                charger150_.fast = high(2);
                packSense_ = high(6);
                runBattery();
            }
            break;
        case DuoPowerManager::kH:
            // bit 2 is NMI_MSC (sheet 9); not wired here
            pmAckLine_.driveTristate(pmAckDriver_, false, low(6));
            break;
        default:
            break;
        }
    }

    // the ide drive's +5 V: the system's, through the power manager's switch
    void updateIdePower() {
        if (ideDisk_) ideDisk_->setPowered(supply_.on() && ideSupplySwitched_);
    }

    void updateCpuPower() {
        const bool held = !supply_.on() || systemReset_ || napping_;
        if (held == cpu_.heldInReset()) return;
        if (!held && !wakingFromNap_) resetDevices();
        cpu_.holdInReset(held);
    }

    // nap (DN): the processor off the bus until an interrupt
    // sleep (DN): the same, woken only by /PMINT
    // $FF written sleeps, any other value naps (PowerMgrPrimitives.a)
    static constexpr uint8_t kSleepValue = 0xFF;
    static constexpr unsigned kNapPowerUpMicroseconds = 5;
    void nap(uint8_t value) {
        // a long write is four cycles; off the bus after the first
        if (napping_) return;
        napping_ = true;
        sleeping_ = value == kSleepValue;
        ++napGeneration_;
        updateCpuPower();
        // a request already standing wakes it
        if (sleeping_) {
            if (!pmIntLine_.level()) napInterrupt();
        } else {
            updateInterruptLines();
        }
    }
    void napInterrupt() {
        if (!napping_ || napWakePending_) return;
        napWakePending_ = true;
        const uint64_t generation = napGeneration_;
        machine_.scheduler().scheduleAfter(
            Tick(machine_.clock().masterRate()) * kNapPowerUpMicroseconds / 1'000'000u,
            [this, generation] {
                napWakePending_ = false;
                if (generation != napGeneration_ || !napping_) return;
                // out of sleep the reset vectors are the rom's, through the overlay
                if (sleeping_) machine_.decoder().setMode(MapMode::Overlay);
                napping_ = false;
                sleeping_ = false;
                wakingFromNap_ = true;
                updateCpuPower();
                wakingFromNap_ = false;
            },
            "nap wake");
    }

    // the msc's registers, the aiv (DN figure 2-4): pmgr request and ack
    // slot interrupts follow the rbv's rules; A12-A9 not decoded
    // scsi and sound flags in $03 bits 3 and 4, as the rbv's
    struct MscRegisters : Device {
        static constexpr Address kRegisterSelect = 0x01FF;  // A8-A0 (A12-A9 ignored)
        static constexpr Address kSlotLines = 0x02, kFlags = 0x03;
        static constexpr Address kSlotEnable = 0x12, kInterruptEnable = 0x13;
        static constexpr uint8_t kSlotFlag = 0x02, kAnyFlag = 0x80;
        static constexpr uint8_t kScsiFlag = 0x08, kSoundFlag = 0x10;
        static constexpr uint8_t kLatchedFlags = kScsiFlag | kSoundFlag;
        std::string name_ = "MSC";
        MscHook hook;
        Signal* reqLine = nullptr;
        int reqDriver = 0;
        Signal* ackLine = nullptr;
        std::function<void()> interruptChanged;
        std::function<void()> firstRegisterWritten;
        std::array<uint8_t, 0x2000> regs{};
        uint8_t slotLow = 0, slotEnable = 0, interruptEnable = 0, latched = 0;
        const std::string& name() const override { return name_; }

        void setSlotLine(uint8_t bit, bool asking) {
            slotLow = asking ? uint8_t(slotLow | bit) : uint8_t(slotLow & ~bit);
        }
        void latch(uint8_t flag) {
            latched = uint8_t(latched | flag);
            if (interruptChanged) interruptChanged();
        }
        uint8_t flags() const {
            return uint8_t(latched | ((slotLow & slotEnable & 0x7Fu) ? kSlotFlag : 0u));
        }
        bool interruptAsserted() const { return (flags() & interruptEnable) != 0; }
        static void viaRule(uint8_t& bits, uint32_t v) {
            if (v & 0x80u) bits = uint8_t(bits | (v & 0x7Fu));
            else bits = uint8_t(bits & ~(v & 0x7Fu));
        }

        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool write = c.kind == AccessKind::Write;
            if (hook && a != 0) hook(a, c.kind, uint32_t(c.data));
            a &= kRegisterSelect;
            if (write) {
                regs[a] = static_cast<uint8_t>(c.data);
                if (a == 0 && reqLine)
                    reqLine->drive(reqDriver, (c.data & 0x04u) != 0);
                if (a == 0 && firstRegisterWritten) firstRegisterWritten();
                if (a == kSlotEnable) viaRule(slotEnable, c.data);
                if (a == kInterruptEnable) viaRule(interruptEnable, c.data);
                // a 6522's ifr: each 1 written clears that flag
                if (a == kFlags) latched = uint8_t(latched & ~(c.data & kLatchedFlags));
                c.completeWrite();
                if ((a == kSlotEnable || a == kInterruptEnable || a == kFlags) && interruptChanged)
                    interruptChanged();
                return;
            }
            uint8_t v = regs[a];
            if (a == 0) {
                v = static_cast<uint8_t>(v & ~0x02u);
                if (!ackLine || ackLine->level()) v = static_cast<uint8_t>(v | 0x02u);
            }
            if (a == kSlotLines) v = uint8_t((v & 0x80u) | (0x7Fu & ~slotLow));
            if (a == kFlags) v = uint8_t(flags() | (interruptAsserted() ? kAnyFlag : 0u));
            if (a == kSlotEnable) v = uint8_t(0x80u | slotEnable);
            if (a == kInterruptEnable) v = uint8_t(0x80u | interruptEnable);
            c.completeRead(v);
        }
    };
    // the aiv's slot $E line (rbv order: $9-$E in bits 0-5)
    static constexpr uint8_t kSlotELine = 0x20;
    static constexpr uint8_t kBuiltInVideoLine = 0x40;

    // the powerbook 150's ide circuit (derived from its rom's ata manager)
    // register N at base + N x 4; data lanes crossed; 16 bits; INTRQ on slot $E
    struct IdeInterface : Device {
        static constexpr Address kSelect = 0x3F;
        static constexpr Address kControlBlock = 0x20;
        std::string name_ = "IDE";
        AtaDisk* drive = nullptr;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool control = (a & kControlBlock) != 0;
            const unsigned da = (a >> 2) & 7u;
            const bool dataPort = !control && da == AtaDisk::kData;
            if (c.kind == AccessKind::Write) {
                if (drive) {
                    if (dataPort && c.size >= 2) {
                        for (unsigned w = c.size / 2; w-- > 0;) {
                            const uint16_t lanes = uint16_t(c.data >> (16u * w));
                            drive->writeData(uint16_t((lanes >> 8) | (lanes << 8)));
                        }
                    } else if (!(a & 1u)) {
                        // an 8-bit register is on DD7-0, the D31-24 lane
                        drive->writeRegister(control, da,
                                             uint8_t(c.data >> (8u * (c.size - 1u))));
                    }
                }
                c.completeWrite();
                return;
            }
            if (!drive) { c.termination = Termination::Dtack; return; }  // nothing drives the bus
            if (dataPort && c.size >= 2) {
                BusData v = 0;
                bool driven = false;
                for (unsigned w = 0; w < c.size / 2; ++w) {
                    uint16_t word = 0;
                    if (drive->readData(word)) driven = true;
                    v = (v << 16) | BusData(uint16_t((word << 8) | (word >> 8)));
                }
                if (driven) c.completeRead(v);
                else c.termination = Termination::Dtack;
                return;
            }
            uint8_t value = 0;
            if ((a & 1u) || !drive->readRegister(control, da, value)) {
                c.termination = Termination::Dtack;  // DD15-8, or a register not driven
                return;
            }
            c.completeRead(BusData(value) << (8u * (c.size - 1u)));
        }
    };

    // "reserved for apple" at $50F28000: kept and reported
    struct ReservedRegisters : Device {
        std::string name_ = "MSC reserved ($28000)";
        MscHook* hook = nullptr;
        std::array<uint8_t, 0x2000> regs{};
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (hook && *hook) (*hook)(0x2000 + a, c.kind, uint32_t(c.data));
            if (c.kind == AccessKind::Write) {
                regs[a] = static_cast<uint8_t>(c.data);
                c.completeWrite();
                return;
            }
            c.completeRead(regs[a]);
        }
    };

    // the ram space as the msc decodes it: eight banks (DN ch. 6)
    // reg $10 bit 4: banks 4-7 8 MB apart (derived from the rom)
    // an address no bank covers is acknowledged
    struct RamBanks : Device {
        static constexpr unsigned kBanks = 8;
        static constexpr size_t kMegabyte = 0x100000;
        static constexpr size_t kSmallBank = 2 * kMegabyte;  // 512K x 8
        static constexpr size_t kLargeBank = 8 * kMegabyte;  // 2M x 8
        static constexpr uint8_t kLargeLayout = 1u << 4;
        static constexpr unsigned kWindowMegabytes = unsigned(kRamDecoded / kMegabyte);
        static constexpr int64_t kNothing = -1;

        std::string name_ = "RAM";
        Ram* ram = nullptr;
        Device* nothingFitted = nullptr;
        const uint8_t* configuration = nullptr;
        // each megabyte of ram space: where it lands, per layout
        std::array<std::array<int64_t, kWindowMegabytes>, 2> window{};

        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory

        // banks for a total: the board's two, then the cards' (DN ch. 6)
        static std::array<size_t, kBanks> fitted(size_t total, unsigned reachable) {
            std::array<size_t, kBanks> banks{};
            size_t left = total;
            for (unsigned b = 0; b < 4 && left >= kSmallBank; ++b) { banks[b] = kSmallBank; left -= kSmallBank; }
            const size_t each = left > 4 * kSmallBank ? kLargeBank : kSmallBank;
            for (unsigned b = 4; b < reachable && left >= each; ++b) { banks[b] = each; left -= each; }
            return banks;
        }

        void configure(const std::array<size_t, kBanks>& banks) {
            for (auto& layout : window) layout.fill(kNothing);
            size_t storage = 0;
            for (unsigned b = 0; b < kBanks; ++b) {
                const size_t size = banks[b];
                if (size != 0) {
                    for (unsigned large = 0; large < 2; ++large) {
                        const size_t span = b < 4 ? kSmallBank : (large ? kLargeBank : kSmallBank);
                        const size_t base = b < 4 ? b * kSmallBank : 4 * kSmallBank + (b - 4) * span;
                        for (size_t at = 0; at < span; at += kMegabyte) {
                            const size_t mb = (base + at) / kMegabyte;
                            if (mb < kWindowMegabytes)
                                window[large][mb] = int64_t(storage + at % size);
                        }
                    }
                }
                storage += size;
            }
        }

        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const int64_t at = megabyteAt(a);
            if (at == kNothing) { nothingFitted->access(c, a); return; }
            ram->access(c, Address(at) + (a & (kMegabyte - 1)));
        }
        uint8_t* lineAt(Address a, bool write) override {
            const int64_t at = megabyteAt(a);
            return at == kNothing ? nullptr : ram->lineAt(Address(at) + (a & (kMegabyte - 1)), write);
        }
        int64_t megabyteAt(Address a) const {
            const unsigned large = (configuration && (*configuration & kLargeLayout)) ? 1u : 0u;
            const unsigned mb = unsigned(a / kMegabyte);
            return mb < kWindowMegabytes ? window[large][mb] : kNothing;
        }
    };

    // the sleep register: a write naps or sleeps by its value
    struct SleepRegister : Device {
        std::string name_ = "MSC sleep register";
        std::function<void(uint8_t)> write;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::InterruptAck) return;
            c.termination = Termination::Dtack;
            if (c.kind == AccessKind::Write && write) write(static_cast<uint8_t>(c.data));
        }
    };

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

    const Board board_;
    const Hertz cpuClock_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    DuoPowerManager pmgr_;
    MscRegisters msc_;
    ReservedRegisters mscReserved_;
    // the msc's ram configuration register
    static constexpr size_t kMscRamConfiguration = 0x10;
    // msc register 0 bit 0: holds the 270c's 68882 off the bus
    static constexpr uint8_t kMscInternalFpuOff = 0x01;
    RamBanks ramBanks_;
    CpuIdRegister cpuIdDevice_;
    SleepRegister sleepRegister_;
    bool napping_ = false;
    bool sleeping_ = false;
    bool napWakePending_ = false;
    bool wakingFromNap_ = false;
    uint64_t napGeneration_ = 0;
    VpaResponder autovector_{"autovector"};
    DsackResponder mscAck_{"MSC /DSACK (nothing fitted)"};
    GrayScaleController gsc_{machine_};
    ColorScreenController csc_{machine_};
    // the 270c's 68882 on the board (its DN)
    Mc68881 internalFpu_{Mc68881::Variant::Mc68882};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    FloppyDrive floppyDrive_{"Floppy Adapter drive", true, true, true};
    FloppyDrive noDrive_{"external drive", false, true};
    // the floppy adapter's swim ii
    Swim swim_{"SWIM", machine_, 9, floppyDrive_, noDrive_, Swim::Generation::Swim2};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;
    AppleSoundChip asc_{"Sound"};
    std::array<uint8_t, 16 * 3> grays_{};

    Signal& serialClockLine_ = machine_.addSignal("PM serial clock", Combine::WiredAnd, true);
    Signal& serialDataLine_ = machine_.addSignal("PM serial data", Combine::WiredAnd, true);
    Signal& pmReqLine_ = machine_.addSignal("/PMREQ", Combine::WiredAnd, true);
    Signal& pmAckLine_ = machine_.addSignal("/PMACK", Combine::WiredAnd, true);
    Signal& pmIntLine_ = machine_.addSignal("/PMINT", Combine::WiredAnd, true);
    int serialClockDriver_ = 0, serialDataDriver_ = 0;
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    int verticalBlankDriver_ = verticalBlankLine_.addDriver();
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    // the dock port's adb devices; undocked, none
    AdbWire adbWire_{machine_, adbLine_};
    AdbKeyboard adbKeyboard_{AdbKeyboard::kStandard};
    AdbMouse adbMouse_;
    int pmAckDriver_ = 0, pmReqDriver_ = 0, pmIntDriver_ = 0;
    // system power: high while port G bit 5 is low
    Signal& supplyLine_ = machine_.addSignal("system power", Combine::Exclusive);
    int supplyLineDriver_ = 0;
    PowerSupply supply_{machine_, false};
    // +5V_MAIN_OUT, the expansion power, switched by PFW*
    bool expansionPower_ = false;
    bool systemReset_ = true;
    bool powerKeyDown_ = false;

    // the pack, the adapter and the charger's level
    DuoBattery battery_;
    bool adapter_ = false;
    uint8_t charger_ = 0;
    bool wireLow_ = false;
    static constexpr uint8_t kChargerEnable = 1u << 3;  // $2D bit 3
    double nowMicroseconds() {
        return double(machine_.scheduler().now()) * 1e6 / double(machine_.clock().masterRate());
    }
    // run the pack up to now
    void runBattery() {
        const double seconds = nowMicroseconds() / 1e6;
        if (board_ == Board::PowerBook150) {
            PowerBook150Battery::Conditions c;
            c.adapter = adapter_;
            c.charger = charger150_;
            c.running = supply_.on();
            pack150_.advanceTo(seconds, c);
            return;
        }
        DuoBattery::Conditions c;
        c.adapter = adapter_;
        c.charger = charger_;
        c.running = supply_.on();
        battery_.advanceTo(seconds, c);
    }
    // the powerbook 150's pack, charger pins and presence sense
    PowerBook150Battery pack150_;
    PowerBook150Battery::Charger charger150_;
    bool packSense_ = false;
    std::array<bool, 128> keysDown_{};
    uint8_t columnsLow_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    // the dock's slot interrupt, active low (DN table 14-1)
    Signal& slotEInterrupt_ = machine_.addSignal("/SLOT E IRQ", Combine::WiredAnd, true);
    // the sound fifo's request and the combo's scsi irq: aiv flags 4 and 3
    Signal& soundInterrupt_ = machine_.addSignal("ASC IRQ", Combine::WiredAnd, true);
    Signal& scsiInterrupt_ = machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    // the duo dock, when docked
    DuoDock dock_{machine_};
    // the powerbook 150's ide circuit and drive
    IdeInterface ideInterface_;
    std::unique_ptr<AtaDisk> ideDisk_;
    bool ideInterrupt_ = false;
    // the 150's drive supply: port F bit 7 low
    bool ideSupplySwitched_ = false;

    M68000 cpu_;
};

class MacintoshPowerBookDuo210 : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock210;
    MacintoshPowerBookDuo210(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::Duo210, std::move(rom), ramBytes) {}
    // with the power manager's mask rom in card; the slot is ignored
    MacintoshPowerBookDuo210(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::Duo210, std::move(rom), ramBytes) { fitMaskRom(card); }
};

class MacintoshPowerBookDuo230 : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock230;
    MacintoshPowerBookDuo230(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::Duo230, std::move(rom), ramBytes) {}
    MacintoshPowerBookDuo230(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::Duo230, std::move(rom), ramBytes) { fitMaskRom(card); }
};

class MacintoshPowerBookDuo250 : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock230;
    MacintoshPowerBookDuo250(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::Duo250, std::move(rom), ramBytes) {}
    MacintoshPowerBookDuo250(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::Duo250, std::move(rom), ramBytes) { fitMaskRom(card); }
};

class MacintoshPowerBookDuo270c : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock230;
    MacintoshPowerBookDuo270c(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::Duo270c, std::move(rom), ramBytes) {}
    MacintoshPowerBookDuo270c(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::Duo270c, std::move(rom), ramBytes) { fitMaskRom(card); }
};

class MacintoshPowerBookDuo280 : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock230;
    MacintoshPowerBookDuo280(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::Duo280, std::move(rom), ramBytes) {}
    MacintoshPowerBookDuo280(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::Duo280, std::move(rom), ramBytes) { fitMaskRom(card); }
};

class MacintoshPowerBookDuo280c : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock230;
    MacintoshPowerBookDuo280c(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::Duo280c, std::move(rom), ramBytes) {}
    MacintoshPowerBookDuo280c(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::Duo280c, std::move(rom), ramBytes) { fitMaskRom(card); }
};

// the powerbook 150 (1994): the duo 230's board in the 145b's case, ide inside
class MacintoshPowerBook150 : public MacintoshPowerBookDuo {
public:
    static constexpr Hertz kCpuClock = kCpuClock230;
    MacintoshPowerBook150(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBookDuo(Board::PowerBook150, std::move(rom), ramBytes) {}
    MacintoshPowerBook150(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBookDuo(Board::PowerBook150, std::move(rom), ramBytes) { fitMaskRom(card); }
};

}  // namespace happymac
