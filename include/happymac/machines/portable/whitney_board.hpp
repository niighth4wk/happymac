// whitney_board.hpp - what the powerbooks on whitney share: the i/o map, power manager, panel, bay and external video
// references: Macintosh PowerBook 520 and 540 Developer Note ("DN"); Macintosh PowerBook 190 Developer Note ("DN190"); Macintosh PowerBook 5300 Developer Note; Apple's ROM source (UniversalTables.a, HardwarePrivateEqu.a, PowerMgrPrimitives.a); the ROMs B6909089, 4D27039C and 83C54F75

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/controllers/trex.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/ide/ata_disk.hpp"
#include "happymac/devices/ide/atapi_cdrom.hpp"
#include "happymac/devices/video/color_screen_controller.hpp"
#include "happymac/devices/power/duo_battery.hpp"
#include "happymac/devices/power/duo_power_manager.hpp"
#include "happymac/devices/video/external_video_controller.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/expansion/duo_dock.hpp"
#include "happymac/devices/expansion/optional_part.hpp"
#include "happymac/devices/expansion/compact_flash_card.hpp"
#include "happymac/devices/expansion/sram_card.hpp"
#include "happymac/devices/expansion/pc_card_ejectors.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/power/scanned_keyboard.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/devices/sound/whitney_sound.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// whitney (vias, swim ii, sound), combo, singer, the csc and the power manager (DN ch. 2)
// a machine adds its processor, its memory controller, its rom and its ram
class WhitneyBoard {
public:
    // what a machine on this board differs by
    struct Fit {
        const char* name;
        Hertz processorClock;
        Hertz ioClock;       // the 68030-style bus whitney is on
        bool expansionBay;   // baboon: ide and the bay; the video card an option
        size_t panelVideoRam = ColorScreenController::kVideoRamBytes;
        bool displaySleeps = false;  // the panel's controller keeps its registers asleep
        bool baboonAlone = false;    // baboon for the internal ide drive, no bay (the duo 2300c)
        bool idLinesOpen = false;    // VIA1's cpu id pins undriven, so high (the 1400)
        // the floppy module's DEV_ID: 000 on the 190 and 5300 (DN190 table 4-2); the 1400's rom
        // takes 010 ($C2BC2, by gestalt 310), against its developer note's 000 (table 4-3)
        uint8_t bayFloppyId = 0;
        // trex's clock, the i/o bus's by this: its services count 40 ns on the 5300 and 60 ns on the 190
        unsigned cardClockDivisor = 1;
        bool hasBaboon() const { return expansionBay || baboonAlone; }
    };
    WhitneyBoard(const WhitneyBoard&) = delete;
    WhitneyBoard& operator=(const WhitneyBoard&) = delete;

    // --- the i/o map: PrattTable ---
    static constexpr Address kIoSelect = 0xFFFFE000;
    static constexpr Address kVia1Base = 0x50F00000;
    static constexpr Address kVia2Base = 0x50F02000;
    static constexpr Address kSccBase = 0x50F04000;
    static constexpr Address kScsiDackBase = 0x50F06000;  // SCSIDack and SCSIHsk
    static constexpr Address kSonicBase = 0x50F0A000;
    static constexpr Address kScsiBase = 0x50F10000;
    static constexpr Address kSoundBase = 0x50F14000;  // whitney's sound
    static constexpr Address kSwimBase = 0x50F16000;
    static constexpr Address kCscBase = 0x50F20000;
    // the 190's baboon, from its rom's decoder table
    static constexpr Address kBaboonBase = 0x50F1A000;
    // the 190's and 5300's pc card controller, from the rom's socket services
    static constexpr Address kTrexBase = 0x50F1C000;
    // whitney's power control and revision registers (HardwarePrivateEqu.a)
    // the duos' reserved register: the 2300c's rom clears +1 when a duo dock is on
    static constexpr Address kDuoReservedBase = 0x50F28000;
    static constexpr Address kWhitneyPowerControl = 0x50F96000;
    static constexpr Address kSingerBase = 0x50140000;
    // the panel's frame buffer (VideoInfoPratt)
    static constexpr Address kFrameBuffer = 0x60000000;

    // the via's clock: 15.6672 MHz, as every mac
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kViaAccessRate = 2'000'000;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr Hertz kPmgrClock = DuoPowerManager::kFastHz;
    // the bay's DEV_ID(0-2) on the power manager's port I bits 4-2
    static constexpr uint8_t kBayDevIdMask = 0x1C;

    Machine& machine() { return machine_; }
    Via& via() { return via1_; }
    Via& via2() { return via2_; }
    // whitney's sound and the singer codec: 16-bit stereo
    WhitneySound& codec() { return sound_; }
    Scc& scc() { return scc_; }
    Swim* swim() { return &swim_; }
    DuoPowerManager& powerManager() { return pmgr_; }
    ColorScreenController& csc() { return csc_; }
    FloppyDrive& internalDrive() { return floppyDrive_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }

    // the 640 x 480 panel, resolved by the csc
    const uint8_t* panelPixels() const { return reinterpret_cast<const uint8_t*>(csc_.frame()); }
    unsigned panelWidth() const { return csc_.panelWidth(); }
    unsigned panelHeight() const { return csc_.panelLines(); }
    unsigned panelBytesPerLine() const { return csc_.panelWidth() * 4u; }
    unsigned panelBitsPerPixel() const { return 32u; }
    unsigned long long panelFrames() const { return csc_.frameCount(); }
    const uint8_t* panelPalette() { return nullptr; }

    // an instrument: accesses to register blocks not derived yet
    using RegisterHook = std::function<void(const std::string& block, Address offset,
                                            AccessKind, uint32_t value)>;
    void onRegisterAccess(RegisterHook h) { registerHook_ = std::move(h); }

    bool supplyOn() const { return supply_.on(); }
    // asleep: the supply off with the sleep line (port J bit 2) high
    // measured on the 190; the pratt's self-refresh is not modelled
    bool asleep() const { return !supply_.on() && sleepLine_; }
    // the power key, port A bit 5, low while pressed, as the duos'
    void powerKey(bool down) {
        powerKeyDown_ = down;
        pmgr_.pinsChanged();
    }
    // the machine's own keyboard; in a dock it is shut inside, and one is on the dock's adb port
    void key(uint8_t transitionCode, bool down) {
        const uint8_t code = transitionCode >> 1 & 0x7F;
        if (dock_) {
            adbKeyboard_.key(code, down);
            return;
        }
        keyboard_.key(code, down);
        pmgr_.pinsChanged();
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    AdbMouse& adbMouse() { return adbMouse_; }
    AdbWire& adbWire() { return adbWire_; }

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
    void setChargerConnected(bool in) {
        runBattery();
        adapter_ = in;
        pmgr_.pinsChanged();
    }
    // the battery pack: fitted or not, and its charge
    void setBatteryFitted(bool fitted) {
        runBattery();
        battery_.setFitted(fitted);
    }
    void setBatteryCharge(double charge) {
        runBattery();
        battery_.setCharge(charge);
    }
    DuoBattery& battery() {
        runBattery();
        return battery_;
    }
    // the 190's expansion bay: floppy, ide or empty; swapped while running
    enum class BayModule { Empty, Floppy, Ide, CdRom };
    void setBayModule(BayModule m) {
        if (!fit_.expansionBay || m == bayModule_) return;
        // one module comes out before another goes in
        if (bayModule_ != BayModule::Empty && m != BayModule::Empty) setBayModule(BayModule::Empty);
        bayModule_ = m;
        pmgr_.inputChanged();
        bayPowerChanged();  // a module put into a powered bay starts at once
        baboon_.setDeviceIn(m != BayModule::Empty);
    }
    BayModule bayModule() const { return bayModule_; }

    // --- the two pc card sockets; a card goes in and out while running ---
    unsigned pcCardSockets() const { return fit_.expansionBay ? Trex::kSockets : 0; }
    bool insertPcCard(unsigned socket, std::vector<uint8_t> image, PcCardKind kind = PcCardKind::CompactFlash) {
        if (socket >= pcCardSockets()) return false;
        if (kind == PcCardKind::Sram && !SramCard::isSize(image.size())) return false;
        removePcCard(socket);
        auto& card = pcCard_[socket];
        const std::string name = "PC card " + std::to_string(socket);
        if (kind == PcCardKind::Sram) {
            card = std::make_unique<SramCard>(name, std::move(image));
        } else {
            auto flash = std::make_unique<CompactFlashCard>(name, std::move(image));
            flash->attachClock(machine_.scheduler(), machine_.clock().masterRate());
            card = std::move(flash);
        }
        trex_.setCard(socket, card.get());
        setCardIn(socket, true);
        return true;
    }
    void removePcCard(unsigned socket) {
        if (socket >= pcCardSockets()) return;
        pullPcCard(socket);
        pcCard_[socket].reset();
    }
    // the machine's ejector pushed one out: it stays to be read until removed
    void onPcCardEjected(std::function<void(unsigned)> f) { pcCardEjected_ = std::move(f); }
    bool pcCardIn(unsigned socket) const { return socket < pcCardSockets() && trex_.card(socket); }
    PcCard* pcCard(unsigned socket) { return socket < pcCardSockets() ? pcCard_[socket].get() : nullptr; }
    const Trex& pcCards() const { return trex_; }
    // the eject buttons on the case (DN figure 1-2)
    static constexpr std::array<const char*, Trex::kSockets> kButtonNames = {"Eject PC Card, Slot 1", "Eject PC Card, Slot 2"};
    void button(unsigned n, bool down) {
        if (n >= pcCardSockets()) return;
        keyboard_.button(kEjectCodes[n], down);
        pmgr_.pinsChanged();
    }

    // the external video, keystone and ariel; a card on the 190
    ExternalVideoController& externalVideo() { return keystone_; }
    const ExternalVideoController& externalVideo() const { return keystone_; }
    void connectMonitor(const Monitor& m) { keystone_.connectMonitor(m); }
    void fitVideoCard(bool fitted) {
        if (!fit_.expansionBay) return;
        for (OptionalPart* p : {&keystoneRegistersPart_, &keystoneControlPart_, &keystoneVideoRamPart_})
            p->fit(fitted);
        keystone_.setPowered(supply_.on() && fitted);
    }
    // dock the duo before power-on, as the earlier duos (DN2300 ch. 3)
    // the dock's swim ii and drive stand in swim_ and floppyDrive_
    void fitDock(std::vector<uint8_t> rom, bool vramSimm) {
        if (!fit_.baboonAlone || dock_) return;
        dock_ = std::make_unique<DuoDock>(machine_);
        dock_->fit(std::move(rom));
        dock_->fitVramSimm(vramSimm);
        dock_->attach(machine_.decoder());
        adbWire_.addDevice(adbKeyboard_);
        dock_->video().attachInterrupt(slotEIrqLine_);
        dock_->attachScc(machine_.scheduler(), machine_.clock(), sccInterrupt_);
        dock_->attachScsi(machine_.scheduler(), machine_.clock(),
                          Tick(double(machine_.clock().masterRate()) *
                               double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        adapter_ = true;
    }
    DuoDock* dock() { return dock_.get(); }
    bool videoCardFitted() const { return keystoneRegistersPart_.fitted(); }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        trex_.reset(true);
        if (dock_) dock_->reset();
        if (!(fit_.displaySleeps && wokeFromSleep())) csc_.reset();
        sound_.reset();
        // the drive's reset follows the system's, as the powerbook 150
        if (ideDisk_) {
            ideDisk_->setResetLine(true);
            ideDisk_->setResetLine(false);
        }
        updateInterruptLines();
        machine_.decoder().setMode(MapMode::Overlay);
    }

protected:
    explicit WhitneyBoard(const Fit& fit) : fit_(fit), machine_(fit.name, AddressDecoder::Unmapped::BusError) {
        configureClocks();
    }
    ~WhitneyBoard() = default;

    // --- the processor's side ---
    virtual void holdProcessor(bool held) = 0;
    virtual bool processorHeld() const = 0;
    virtual void setInterruptLevel(unsigned level) = 0;
    // a nap holds the processor with the board running
    virtual bool napping() const { return false; }
    virtual bool wakingFromNap() const { return false; }
    virtual void endNap() {}

    // the power manager runs; the system is off until it switches the supply on
    void powerOnBoard() {
        slept_ = hasRun_ = false;
        // baboon starts with no change to report
        baboon_.bayChange = 0;
        resetDevices();
        csc_.setPowered(false);
        csc_.start();
        keystone_.setPowered(false);
        keystone_.start();
        if (dock_) {
            dock_->video().setPowered(false);
            dock_->video().start();
        }
        pmgr_.reset();
        pmgr_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kPmgrClock));
        machine_.setResetOutput([this] { resetDevices(); });
        tickVerticalBlank();
    }

    // the 60.15 Hz interrupt on VIA1 CA1, as the duos
    static constexpr unsigned kVerticalBlankDivisor = 704u * 370u;
    void tickVerticalBlank() {
        verticalBlankLine_.drive(verticalBlankDriver_, true);
        verticalBlankLine_.drive(verticalBlankDriver_, false);
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kSystemClock) * kVerticalBlankDivisor,
            [this] { tickVerticalBlank(); }, "60.15 Hz");
    }

    void configureClocks() {
        machine_.clock().addDomain(fit_.processorClock);
        machine_.clock().addDomain(fit_.ioClock);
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
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(fit_.ioClock));
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // the i/o bus's rules
    void decodeIo() {
        auto& d = machine_.decoder();
        DecodeRule frameBuffer;
        frameBuffer.name = "LCD frame buffer (CSC)";
        frameBuffer.significant = 0xFF800000u;
        frameBuffer.match = kFrameBuffer;
        frameBuffer.select = static_cast<Address>(fit_.panelVideoRam - 1);
        frameBuffer.modes = MapMode::Any;
        frameBuffer.device = &csc_.videoRam();
        d.addRule(frameBuffer);

        auto io = [&](const char* name, Address base, Device* device, Address select,
                      Termination how, Address deviceOffset = 0) {
            DecodeRule r;
            r.deviceOffset = deviceOffset;
            r.name = name;
            r.significant = kIoSelect;
            r.match = base;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        io("VIA1 (Whitney)", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        io("VIA2 (Whitney)", kVia2Base, &via2_, 0x1E00, Termination::Vpa);
        io("SCC (Combo)", kSccBase, &scc_, 0x0007, Termination::Dtack);
        io("SCSI (Combo)", kScsiBase, &scsi_, 0x0270, Termination::Dtack);
        io("SCSI pseudo-DMA (DRQ)", kScsiDackBase, &scsi_, 0x0270, Termination::Dtack, 0x0200);
        {
            // a word port: whitney's sound sizes each access itself
            DecodeRule sound;
            sound.name = "Sound (Whitney)";
            sound.significant = kIoSelect;
            sound.match = kSoundBase;
            sound.select = 0x1FFF;
            sound.modes = MapMode::Any;
            sound.device = &sound_;
            sound.termination = Termination::Dtack;
            d.addRule(sound);
        }
        io("SWIM II (Whitney)", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        io("CSC", kCscBase, &csc_.registers(), 0x1FFF, Termination::Dtack);
        io("Whitney power control", kWhitneyPowerControl, &whitney_, 0x1FFF, Termination::Dtack);
        DecodeRule singerRule;
        singerRule.significant = 0xFFFFE000u;
        singerRule.select = 0x1FFF;
        singerRule.modes = MapMode::Any;
        singerRule.name = "Singer";
        singerRule.match = kSingerBase;
        singerRule.device = &singer_;
        singerRule.portBytes = 2;
        d.addRule(singerRule);

        if (fit_.hasBaboon()) {
            // the 190's baboon at $50F1A000; ide sizes its own accesses
            DecodeRule baboon;
            baboon.name = "Baboon";
            baboon.significant = kIoSelect;
            baboon.match = kBaboonBase;
            baboon.select = 0x1FFF;
            baboon.modes = MapMode::Any;
            baboon.device = &baboon_;
            baboon.termination = Termination::Dtack;
            d.addRule(baboon);
            baboon_.hook = [this](Address a, AccessKind k, uint32_t v) {
                if (registerHook_) registerHook_("Baboon", a, k, v);
            };
            baboon_.changed = [this] { updateBaboon(); };
            if (fit_.expansionBay) {
                DecodeRule trex = baboon;
                trex.name = "TREX";
                trex.match = kTrexBase;
                trex.device = &trex_;
                d.addRule(trex);
                DecodeRule cards = baboon;
                cards.name = "PC card window";
                cards.match = Trex::kWindows;
                cards.select = Trex::kWindowsSpan - 1;
                cards.significant = ~cards.select;
                cards.device = &trex_.windows();
                d.addRule(cards);
            }
        }
        if (fit_.baboonAlone) {  // slot E is the dock's
            io("Duo reserved ($28000)", kDuoReservedBase, &duoReserved_, 0x1FFF, Termination::Dtack);
            return;
        }
        // the 190's video card is optional (DN190); absent, a bus error

        // keystone, the external video: taken as the 160's slot $E controller
        for (const Address alias : {ExternalVideoController::kSlotBase,
                                    ExternalVideoController::kRegisterBase}) {
            DecodeRule r;
            r.name = "Keystone";
            r.significant = 0xFFFF0000u;
            r.match = alias;
            r.select = static_cast<Address>(ExternalVideoController::kRegisterBytes - 1);
            r.modes = MapMode::Any;
            r.device = &keystoneRegistersPart_;
            r.portBytes = 1;
            d.addRule(r);
            r.name = "Keystone (control)";
            r.significant = 0xFFFFE000u;
            r.match = alias | ExternalVideoController::kControlOffset;
            r.select = static_cast<Address>(ExternalVideoController::kControlBytes - 1);
            r.device = &keystoneControlPart_;
            d.addRule(r);
        }
        DecodeRule keystoneVram;
        keystoneVram.name = "Video RAM (Keystone)";
        keystoneVram.significant = 0xFFF80000u;
        keystoneVram.match = ExternalVideoController::kVideoRamBase;
        keystoneVram.select = static_cast<Address>(ExternalVideoController::kVideoRamBytes - 1);
        keystoneVram.modes = MapMode::Any;
        keystoneVram.device = &keystoneVideoRamPart_;
        d.addRule(keystoneVram);
    }

    void configureBoardWiring() {
        // --- the power manager's link ---
        // VIA1's shift register on an external clock, kept off CB1 as on the duos
        via1_.attachShiftClock(serialClockLine_);
        via1_.attachCb1(pmIntLine_);
        via1_.setPortAccessClearsFlags(false);
        via1_.attachCa1(verticalBlankLine_);
        via1_.attachCb2(serialDataLine_);
        // the cpu id lines on VIA1 port A (InfoBlackbird)
        idLowDriver_ = idLowLine_.addDriver();
        idLowLine_.drive(idLowDriver_, false);
        via1_.attachPortA(1, idHighLine_);
        via1_.attachPortA(2, fit_.idLinesOpen ? idHighLine_ : idLowLine_);
        via1_.attachPortA(4, idHighLine_);
        via1_.attachPortA(6, fit_.idLinesOpen ? idHighLine_ : idLowLine_);
        // PB3 /SCSI.DISK.MODE: high until an adapter cable grounds it (DN190)
        via1_.attachPortB(kScsiDiskModeBit, scsiDiskModeLine_);
        // VIA2 port B: PB1 /PMACK, PB2 /PMREQ; directions fixed
        via2_.setFixedDirections(0x7F, 0x00, 0x06, 0x04);
        // /PMREQ idles high: the 5300's rom waits for /PMACK high before it writes here
        via2_.setResetPortB(0x04);
        via2_.attachPortB(1, pmAckLine_);
        via2_.attachPortB(2, pmReqLine_);
        via2_.setPortAccessClearsFlags(false);
        // VIA2 port A: ethernet, slot E, video; low while asking (VIA2InitPratt)
        via2_.attachPortA(0, ethernetIrqLine_);
        // slots A-D: none on the 500; the 190's ide asks as slot C
        for (unsigned bit = 1; bit <= 4; ++bit)
            via2_.attachPortA(bit, (bit == kSlotCBit && fit_.expansionBay) ? slotCIrqLine_ : idHighLine_);
        via2_.attachPortA(5, slotEIrqLine_);
        keystone_.attachInterrupt(slotEIrqLine_);
        if (fit_.expansionBay) keystone_.setIdentity(ExternalVideoController::kCardIdentity190);
        via2_.attachPortA(6, videoIrqLine_);
        via2_.attachCa1(slotInterruptOr_);
        slotOrDriver_ = slotInterruptOr_.addDriver();
        videoIrqDriver_ = videoIrqLine_.addDriver();
        videoIrqLine_.drive(videoIrqDriver_, true);
        slotCIrqDriver_ = slotCIrqLine_.addDriver();
        slotCIrqLine_.drive(slotCIrqDriver_, true);
        // the pc card sockets ask as slot 9, the 500's ethernet
        slot9Driver_ = ethernetIrqLine_.addDriver();
        ethernetIrqLine_.drive(slot9Driver_, true);
        ejectors_.onEjected([this](unsigned socket) {
            pullPcCard(socket);
            if (pcCardEjected_) pcCardEjected_(socket);
        });
        trex_.onInterrupt([this](bool asking) { ethernetIrqLine_.drive(slot9Driver_, !asking); });
        updateBaboon();  // the bay is unpowered until the rom asks
        for (Signal* s : {&ethernetIrqLine_, &slotCIrqLine_, &slotEIrqLine_, &videoIrqLine_})
            s->observe([this](bool) { updateSlotInterrupt(); });
        updateSlotInterrupt();
        via2_.attachCb1(soundIrqLine_);
        sound_.attachInterrupt(soundIrqLine_);
        sound_.attach(machine_.scheduler(), machine_.clock());
        via2_.attachCb2(scsiInterruptLine_);

        serialClockDriver_ = serialClockLine_.addDriver();
        serialDataDriver_ = serialDataLine_.addDriver();
        pmAckDriver_ = pmAckLine_.addDriver();
        pmIntDriver_ = pmIntLine_.addDriver();
        serialClockLine_.driveTristate(serialClockDriver_, true, false);
        serialDataLine_.driveTristate(serialDataDriver_, true, false);
        pmAckLine_.driveTristate(pmAckDriver_, true, false);
        pmIntLine_.driveTristate(pmIntDriver_, true, false);
        pmReqLine_.observe([this](bool) { pmgr_.pinsChanged(); });
        pmIntLine_.observe([this](bool) { pmgr_.inputChanged(); });

        DuoPowerManager::Pins pins;
        pins.portLevel = [this](unsigned port) { return pmgrPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            pmgrPortDriven(port, driven, level);
        };
        // the pack's a-d channels and charger, as the duos'
        pins.analog = [this](unsigned channel) {
            runBattery();
            return battery_.channel(channel);
        };
        pins.charger = [this](uint8_t control, uint8_t level) {
            runBattery();
            charger_ = (control & kChargerEnable) ? level : 0;
            runBattery();
        };
        pins.serialClock = [this](bool level) { serialClockLine_.drive(serialClockDriver_, level); };
        pins.serialDataOut = [this](bool level) {
            serialDataLine_.driveTristate(serialDataDriver_, level, !via1_.shiftsOut());
        };
        pins.serialDataIn = [this] { return serialDataLine_.level(); };
        // the trackpad as an adb device on its line
        adbDriver_ = adbLine_.addDriver();
        adbLine_.driveTristate(adbDriver_, false, false);
        pins.adbPullLow = [this](bool low) { adbLine_.driveTristate(adbDriver_, false, low); };
        pins.adbLevel = [this] { return adbLine_.level(); };
        adbLine_.observe([this](bool) { pmgr_.adbLineChanged(); });
        pmgr_.setPins(pins);
        setMicrocontrollerRunAhead(true);
        adbWire_.addDevice(adbMouse_);

        supplyLineDriver_ = supplyLine_.addDriver();
        supplyLine_.drive(supplyLineDriver_, false);
        supply_.attachPowerFailWarning(supplyLine_);
        supply_.observe([this](bool) {
            csc_.setPowered(supply_.on());
            keystone_.setPowered(supply_.on() && videoCardFitted());
            if (dock_) dock_->video().setPowered(supply_.on());
            pmgr_.pinsChanged();
            updateCpuPower();
        });

        floppyDrive_.setSelfRegulating(true);
        scc_.attachInterrupt(sccInterrupt_);
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.attachInterrupt(scsiInterruptLine_);
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });

        auto report = [this](const std::string& block) {
            return [this, block](Address a, AccessKind k, uint32_t v) {
                if (registerHook_) registerHook_(block, a, k, v);
            };
        };
        whitney_.hook = report("Whitney");
        singer_.hook = report("Singer");
        csc_.onInterrupt([this](bool asking) { videoIrqLine_.drive(videoIrqDriver_, !asking); });
        if (fit_.hasBaboon()) fitVideoCard(false);  // an option; the duo has none
    }

    void updateSlotInterrupt() {
        const bool any = !ethernetIrqLine_.level() || !slotCIrqLine_.level() ||
                         !slotEIrqLine_.level() || !videoIrqLine_.level();
        slotInterruptOr_.drive(slotOrDriver_, !any);
    }

    // VIA1 1, VIA2 2, scc 4 (PrattIntTbl)
    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (via2_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        setInterruptLevel(level);
    }

    // --- the power manager's pins ---
    // the program drives the duos' pins, so their wiring is taken
    uint8_t pmgrPortLevel(unsigned port) {
        switch (port) {
        case DuoPowerManager::kA: {
            uint8_t v = keyboard_.portA();
            if (powerKeyDown_) v = static_cast<uint8_t>(v & ~0x20u);
            return v;
        }
        case DuoPowerManager::kB: return keyboard_.portB();
        case DuoPowerManager::kD:
            // bit 6: /SLOT IN, grounded by the dock or the floppy adapter; one is always on
            // bit 7: high once the first socket's card is out ($C838)
            return static_cast<uint8_t>(fit_.baboonAlone ? 0xFF & ~0x40u : ejectors_.cardIn(0) ? 0xFF & ~kFirstCardOut : 0xFF);
        case DuoPowerManager::kE: {
            // bit 7: the battery's one-wire line
            uint8_t v = 0xFF;
            if (battery_.wireLow(nowMicroseconds())) v = static_cast<uint8_t>(v & ~0x80u);
            return v;
        }
        case DuoPowerManager::kF: {
            uint8_t v = 0xFF;
            if (!pmReqLine_.level()) v = static_cast<uint8_t>(v & ~0x40u);
            if (!pmIntLine_.level()) v = static_cast<uint8_t>(v & ~0x04u);
            // bit 1: the duo's PFW*, held where it was by the fitted device
            if (fit_.baboonAlone && !expansionPower_) v = static_cast<uint8_t>(v & ~0x02u);
            return v;
        }
        case DuoPowerManager::kG: {
            uint8_t v = static_cast<uint8_t>(0xFF & ~0x40u);
            if (adapter_) v = static_cast<uint8_t>(v | 0x40u);
            // bit 3: the duo's +5V EXT SENSE
            if (fit_.baboonAlone && !expansionPower_) v = static_cast<uint8_t>(v & ~0x08u);
            return v;
        }
        case DuoPowerManager::kI: {
            // the bay's DEV_ID: the floppy's own, 011 ide, 111 empty (DN190 table 4-2)
            uint8_t v = 0xFF;
            if (fit_.expansionBay && bayModule_ == BayModule::Floppy)
                v = static_cast<uint8_t>((v & ~kBayDevIdMask) | (unsigned(fit_.bayFloppyId) << 2));
            else if (fit_.expansionBay && (bayModule_ == BayModule::Ide || bayModule_ == BayModule::CdRom))  // 011b
                v = static_cast<uint8_t>((v & ~kBayDevIdMask) | (3u << 2));
            // the ejectors' gates are pulled down while the chip leaves them alone
            if (fit_.expansionBay) v = static_cast<uint8_t>(v & ~(kEjectorGates[0] | kEjectorGates[1]));
            if (ejectors_.cardIn(1)) v = static_cast<uint8_t>(v & ~kSecondCardOut);
            return v;
        }
        default:
            return 0xFF;
        }
    }

    void pmgrPortDriven(unsigned port, uint8_t driven, uint8_t level) {
        auto low = [&](unsigned bit) { return (driven & (1u << bit)) && !(level & (1u << bit)); };
        switch (port) {
        case DuoPowerManager::kJ:
            sleepLine_ = !low(kSleepLineBit);
            noteSleep();
            if (low(kBayPowerBit) != bayPower_) {
                bayPower_ = low(kBayPowerBit);
                bayPowerChanged();
            }
            break;
        case DuoPowerManager::kE:
            // bit 7: the one-wire line, driven low by its direction bit
            if (low(7) != wireLow_) {
                wireLow_ = low(7);
                battery_.wireDriven(wireLow_, nowMicroseconds());
            }
            systemReset_ = !((driven & 0x04u) && (level & 0x04u));
            updateCpuPower();
            break;
        case DuoPowerManager::kC:
            keyboard_.drive(driven, level);
            break;
        case DuoPowerManager::kI:
            for (unsigned i = 0; i < pcCardSockets(); ++i) ejectors_.heat(i, driven & level & kEjectorGates[i]);
            break;
        case DuoPowerManager::kF:
            pmIntLine_.driveTristate(pmIntDriver_, false, low(2));
            // bit 1: PFW*, the duo's expansion power
            if (driven & 0x02u) expansionPower_ = (level & 0x02u) != 0;
            break;
        case DuoPowerManager::kG:
            supplyLine_.drive(supplyLineDriver_, low(5));
            break;
        case DuoPowerManager::kH:
            pmAckLine_.driveTristate(pmAckDriver_, false, low(6));
            break;
        default:
            break;
        }
    }

    // the supply off with the sleep line high: a processor that sleeps keeps its state
    bool wokeFromSleep() const { return slept_; }
    void noteSleep() {
        if (!supply_.on()) slept_ = sleepLine_ && hasRun_;
    }

    void updateCpuPower() {
        const bool off = !supply_.on() || systemReset_;
        noteSleep();
        // the system's power or reset ends a nap as well
        if (off) endNap();
        const bool held = off || napping();
        if (held == processorHeld()) return;
        // the system reset does not put back the memory controller's ram decode
        if (!held && !wakingFromNap()) resetDevices();
        holdProcessor(held);
        if (!held) {
            slept_ = false;
            hasRun_ = true;
        }
    }

    // a register block not derived yet: kept, read back, reported
    struct RegisterBlock : Device {
        explicit RegisterBlock(std::string n) : name_(std::move(n)) {}
        std::string name_;
        std::function<void(Address, AccessKind, uint32_t)> hook;
        std::function<uint8_t(Address, uint8_t)> readBack;
        std::function<void(Address, uint8_t)> written;
        std::array<uint8_t, 0x2000> regs{};
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            a &= 0x1FFF;
            if (hook) hook(a, c.kind, uint32_t(c.data));
            if (c.kind == AccessKind::Write) {
                for (unsigned i = 0; i < c.size && a + i < regs.size(); ++i) {
                    regs[a + i] = static_cast<uint8_t>(c.data >> (8u * (c.size - 1u - i)));
                    if (written) written(a + i, regs[a + i]);
                }
                c.completeWrite();
                return;
            }
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                const Address at = (a + i) & 0x1FFF;
                const uint8_t b = readBack ? readBack(at, regs[at]) : regs[at];
                v = (v << 8) | b;
            }
            c.completeRead(v);
        }
    };

    // the 190's baboon: ide and pcmcia decode (DN190)
    // registers derived from the rom's ata routines; the 630's task file layout
    struct Baboon : Device {
        static constexpr Address kTaskFileEnd = 0x40;
        static constexpr Address kControlBlock = 0x20;
        std::string name_ = "Baboon";
        AtaDevice* drive = nullptr;
        std::function<void(Address, AccessKind, uint32_t)> hook;
        std::array<uint8_t, 0x2000> regs{};
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            a &= 0x1FFF;
            if (a < kTaskFileEnd) { taskFile(c, a, drive); return; }
            if (hook) hook(a, c.kind, uint32_t(c.data));
            if (a >= kBayTaskFile && a < kBayTaskFile + kTaskFileEnd) {
                taskFile(c, a - kBayTaskFile, bayConnected ? bayDrive : nullptr);
                return;
            }
            if (c.kind == AccessKind::Write) {
                bool touched = false;
                for (unsigned i = 0; i < c.size && a + i < regs.size(); ++i) {
                    const Address at = a + i;
                    const uint8_t b = static_cast<uint8_t>(c.data >> (8u * (c.size - 1u - i)));
                    if (at == kInterruptFlags + 1) {
                        // a bit written 0 is cleared; 1 leaves it
                        bayChange = uint8_t(bayChange & b);
                        touched = true;
                        continue;
                    }
                    regs[at] = b;
                    if (at == kControl + 1) touched = true;
                }
                c.completeWrite();
                if (touched && changed) changed();
                return;
            }
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                const Address at = (a + i) & 0x1FFF;
                uint8_t b = regs[at];
                if (at == kInterruptStatus + 1) {  // the word's low byte
                    b = uint8_t((b & ~(kInternalBit | kBayIdeBit | kBayBit)) |
                                (internalInterrupt ? kInternalBit : 0) |
                                (bayConnected && bayInterrupt ? kBayIdeBit : 0) |
                                (deviceIn ? 0 : kBayBit));
                } else if (at == kInterruptFlags + 1) {
                    b = bayChange;
                }
                v = (v << 8) | b;
            }
            c.completeRead(v);
        }
        // the bay's registers (derived from the rom; DN190)
        // +$D4 bit 2 /DEV_IN; +$D8 pending changes; +$D0 enables them
        static constexpr Address kControl = 0xD0;
        static constexpr Address kInterruptFlags = 0xD8;
        static constexpr uint8_t kBayBit = 0x04;
        static constexpr uint8_t kFloppyEnable = 0x40;
        bool deviceIn = true;
        uint8_t bayChange = 0;
        std::function<void()> changed;
        // /DEV_IN moves: baboon notes the change
        void setDeviceIn(bool in) {
            if (in == deviceIn) return;
            deviceIn = in;
            bayChange = uint8_t(bayChange | kBayBit);
            if (changed) changed();
        }
        bool bayAsks() const { return (bayChange & regs[kControl + 1] & kBayBit) != 0; }
        bool floppyEnabled() const { return (regs[kControl + 1] & kFloppyEnable) != 0; }
        // the bay's ide bus: a second task file at +$80, timing at +$C0
        // +$D0 bit 5 connects it; bits 1 and 0 enable the two INTRQs
        static constexpr Address kBayTaskFile = 0x80;
        static constexpr uint8_t kBayIdeEnable = 0x20;
        static constexpr uint8_t kInternalIdeAsk = 0x02;
        static constexpr uint8_t kBayIdeAsk = 0x01;
        static constexpr uint8_t kBayIdeBit = 0x01;
        AtaDevice* bayDrive = nullptr;
        bool bayConnected = false;  // set by the machine: module in, powered, bit 5
        bool bayInterrupt = false;
        bool bayIdeEnabled() const { return (regs[kControl + 1] & kBayIdeEnable) != 0; }
        bool ideAsks() const {
            const uint8_t en = regs[kControl + 1];
            return (internalInterrupt && (en & kInternalIdeAsk)) ||
                   (bayConnected && bayInterrupt && (en & kBayIdeAsk));
        }
        // +$D4 bit 1 the internal drive's INTRQ, bit 0 the bay's
        static constexpr Address kInterruptStatus = 0xD4;
        static constexpr uint8_t kInternalBit = 0x02;
        bool internalInterrupt = false;
        // as the quadra 630's: 16-bit data swapped, registers on DD7-0
        void taskFile(BusCycle& c, Address a, AtaDevice* drive) {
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
                        drive->writeRegister(control, da, uint8_t(c.data >> (8u * (c.size - 1u))));
                    }
                }
                c.completeWrite();
                return;
            }
            if (!drive) { c.termination = Termination::Dtack; return; }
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
                c.termination = Termination::Dtack;
                return;
            }
            c.completeRead(BusData(value) << (8u * (c.size - 1u)));
        }
    };

public:
    // fit the 190's internal ide drive before power-on
    void fitIdeDisk(std::vector<uint8_t> blocks, AtaDisk::Identity identity) {
        if (!fit_.hasBaboon()) return;
        ideDisk_ = std::make_unique<AtaDisk>("IDE disk", std::move(blocks), std::move(identity));
        ideDisk_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        baboon_.drive = ideDisk_.get();
        ideDisk_->onInterrupt([this](bool asserted) {
            ideInterrupt_ = asserted;
            baboon_.internalInterrupt = asserted;
            updateBaboon();
        });
    }
    void fitIdeDisk(std::vector<uint8_t> blocks) {
        AtaDisk::Identity id = ideIdentity(blocks.size());
        fitIdeDisk(std::move(blocks), std::move(id));
    }
    AtaDisk* ideDisk() { return ideDisk_.get(); }
    // the disk in the bay's ide module; seen while it is in and powered
    void fitBayIdeDisk(std::vector<uint8_t> blocks) {
        if (!fit_.expansionBay) return;
        AtaDisk::Identity id = ideIdentity(blocks.size());
        bayDisk_ = std::make_unique<AtaDisk>("bay IDE disk", std::move(blocks), std::move(id));
        bayDisk_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        bayDisk_->onInterrupt([this](bool asserted) { bayAsks(BayModule::Ide, asserted); });
        updateBaboon();
    }
    AtaDisk* bayIdeDisk() { return bayDisk_.get(); }
    // the bay's cd-rom module, with a drive of its own (DN1400 ch. 4)
    AtapiCdRom* bayCdRom() { return bayCdRom_.get(); }
    void fitBayCdRom(unsigned speed) {
        bayCdRom_ = std::make_unique<AtapiCdRom>("bay CD-ROM", speed);
        bayCdRom_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        bayCdRom_->onInterrupt([this](bool asserted) { bayAsks(BayModule::CdRom, asserted); });
        // MB_SND_L and MB_SND_R (DN1400 table 4-1)
        sound_.attachBaySound([this](Tick from, Tick to) {
            if (bayModule_ != BayModule::CdRom || !bayPower_) return WhitneySound::Analog{};
            const ScsiCdRom::AudioFrame f = bayCdRom_->audioOutput(from, to);
            return WhitneySound::Analog{f.left, f.right};
        });
    }
private:
    static AtaDisk::Identity ideIdentity(size_t bytes) {
        const size_t n = bytes / AtaDisk::kSectorBytes;
        AtaDisk::Identity id;
        // the powerbook 150's drive, the user's choice: no source names the 190's
        id.model = "QUANTUM DAYTONA127A";
        id.configuration = 0x0040;  // fixed drive
        id.heads = 16;
        id.sectorsPerTrack = 63;
        const size_t cylinders = n / (16u * 63u);
        id.cylinders = uint16_t(cylinders > 0xFFFF ? 0xFFFF : cylinders);
        id.lba = true;
        id.pioMode = 0;
        return id;
    }

protected:
    const Fit fit_;
    Machine machine_;
    DuoPowerManager pmgr_;
    RegisterBlock whitney_{"Whitney power control"};
    RegisterBlock duoReserved_{"Duo reserved ($28000)"};
    WhitneySound sound_{"Whitney sound"};
    RegisterBlock singer_{"Singer"};
    Baboon baboon_;
    Trex trex_;
    // --- the sockets' ejectors, by the power manager's pins (its command $4C) ---
    static constexpr uint8_t kFirstCardOut = 1u << 7;                             // D
    static constexpr uint8_t kSecondCardOut = 1u << 5;                            // I
    static constexpr uint8_t kEjectorGates[Trex::kSockets] = {1u << 0, 1u << 1};  // I
    static constexpr uint8_t kEjectCodes[Trex::kSockets] = {0x75, 0x74};          // in the keyboard's matrix ($C885)
    PcCardEjectors ejectors_{machine_.scheduler(), machine_.clock()};
    std::array<std::unique_ptr<PcCard>, Trex::kSockets> pcCard_;
    std::function<void(unsigned)> pcCardEjected_;
    ScannedKeyboard keyboard_{fit_.baboonAlone ? ScannedKeyboard::kDuo : ScannedKeyboard::kPowerBook};
    void setCardIn(unsigned socket, bool in) {
        ejectors_.setCardIn(socket, in);
        pmgr_.pinsChanged();
    }
    void pullPcCard(unsigned socket) {
        trex_.setCard(socket, nullptr);
        setCardIn(socket, false);
    }
    // the clocks of the i/o bus one access to a card's window takes, 0 elsewhere
    unsigned cardClocks(const BusCycle& c) const {
        if (!pcCard_[0] && !pcCard_[1]) return 0;
        const Address at = c.address - Trex::kWindows;
        return at < Trex::kWindowsSpan ? trex_.windowClocks(at, c.size) * fit_.cardClockDivisor : 0;
    }
    int slot9Driver_ = 0;
    bool expansionPower_ = false;  // the duo's connector
    std::unique_ptr<AtaDisk> ideDisk_;
    std::unique_ptr<AtaDisk> bayDisk_;
    std::unique_ptr<AtapiCdRom> bayCdRom_;
    bool ideInterrupt_ = false;
    RegisterHook registerHook_;
    ColorScreenController csc_{machine_, fit_.panelVideoRam};
    ExternalVideoController keystone_{machine_};
    OptionalPart keystoneRegistersPart_{"Keystone", keystone_.registers()};
    OptionalPart keystoneControlPart_{"Keystone (control)", keystone_.control()};
    OptionalPart keystoneVideoRamPart_{"Video RAM (Keystone)", keystone_.videoRam()};
    std::unique_ptr<DuoDock> dock_;
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Via via2_{"VIA2", machine_, kViaClock, 9};
    FloppyDrive floppyDrive_{"internal drive", true, true, true};
    FloppyDrive noDrive_{"external drive", false, true};
    Swim swim_{"SWIM", machine_, 9, floppyDrive_, noDrive_, Swim::Generation::Swim2};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    SccRecovery sccRecovery_;

    Signal& serialClockLine_ = machine_.addSignal("PM serial clock", Combine::WiredAnd, true);
    Signal& serialDataLine_ = machine_.addSignal("PM serial data", Combine::WiredAnd, true);
    Signal& pmReqLine_ = machine_.addSignal("/PMREQ", Combine::WiredAnd, true);
    Signal& pmAckLine_ = machine_.addSignal("/PMACK", Combine::WiredAnd, true);
    Signal& pmIntLine_ = machine_.addSignal("/PMINT", Combine::WiredAnd, true);
    int serialClockDriver_ = 0, serialDataDriver_ = 0, pmAckDriver_ = 0, pmIntDriver_ = 0;
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    int verticalBlankDriver_ = verticalBlankLine_.addDriver();
    Signal& idHighLine_ = machine_.addSignal("ID high", Combine::WiredAnd, true);
    Signal& idLowLine_ = machine_.addSignal("ID low", Combine::WiredAnd, true);
    static constexpr unsigned kScsiDiskModeBit = 3;
    // HDI-30 pin 1, pulled high: no adapter cable fitted
    Signal& scsiDiskModeLine_ = machine_.addSignal("/SCSI.DISK.MODE", Combine::WiredAnd, true);
    int idLowDriver_ = 0;
    Signal& ethernetIrqLine_ = machine_.addSignal("Ethernet IRQ*", Combine::WiredAnd, true);
    Signal& slotEIrqLine_ = machine_.addSignal("slot E IRQ*", Combine::WiredAnd, true);
    static constexpr unsigned kSlotCBit = 3;
    Signal& slotCIrqLine_ = machine_.addSignal("slot C IRQ* (Baboon IDE)", Combine::WiredAnd, true);
    int slotCIrqDriver_ = 0;
    Signal& videoIrqLine_ = machine_.addSignal("video IRQ*", Combine::WiredAnd, true);
    int videoIrqDriver_ = 0;
    Signal& slotInterruptOr_ = machine_.addSignal("any slot IRQ*", Combine::WiredAnd, true);
    int slotOrDriver_ = 0;
    Signal& soundIrqLine_ = machine_.addSignal("sound IRQ*", Combine::WiredAnd, true);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    AdbWire adbWire_{machine_, adbLine_};
    AdbKeyboard adbKeyboard_{AdbKeyboard::kStandard};
    AdbMouse adbMouse_;
    Signal& supplyLine_ = machine_.addSignal("system power", Combine::Exclusive);
    int supplyLineDriver_ = 0;
    PowerSupply supply_{machine_, false};
    bool systemReset_ = true;
    bool powerKeyDown_ = false;
    bool wireLow_ = false;  // the program pulls the one-wire line low
    uint8_t charger_ = 0;  // the charger's level, 0 off
    static constexpr uint8_t kChargerEnable = 1u << 3;  // $2D bit 3, as on the duos
    double nowMicroseconds() {
        return double(machine_.scheduler().now()) * 1e6 / double(machine_.clock().masterRate());
    }
    // run the pack up to now
    void runBattery() {
        DuoBattery::Conditions c;
        c.adapter = adapter_;
        c.charger = charger_;
        c.running = supply_.on();
        battery_.advanceTo(nowMicroseconds() / 1e6, c);
    }
    // baboon's outputs: slot C's request and the bay's floppy enable
    void updateBaboon() {
        if (!fit_.hasBaboon()) return;
        baboon_.bayDrive = bayIdeDevice();
        baboon_.bayConnected = baboon_.bayDrive && bayPower_ && baboon_.bayIdeEnabled();
        const bool asks = baboon_.ideAsks() || baboon_.bayAsks();
        if (!fit_.expansionBay) {
            // the duo's drive asks as slot 9: the rom's ata table for gestalt 124
            ethernetIrqLine_.drive(slot9Driver_, !asks);
            return;
        }
        slotCIrqLine_.drive(slotCIrqDriver_, !asks);
        floppyDrive_.setConnected(bayModule_ == BayModule::Floppy && bayPower_ && baboon_.floppyEnabled());
    }
    // the bay's ide drive is reset as its module powers up
    void bayPowerChanged() {
        if (AtaDevice* drive = bayIdeDevice(); drive && bayPower_) {
            drive->setResetLine(true);
            drive->setResetLine(false);
        }
        updateBaboon();
    }
    // the drive in the module now in the bay
    AtaDevice* bayIdeDevice() {
        if (bayModule_ == BayModule::Ide) return bayDisk_.get();
        if (bayModule_ == BayModule::CdRom) return bayCdRom_.get();
        return nullptr;
    }
    void bayAsks(BayModule from, bool asserted) {
        if (from != bayModule_) return;
        baboon_.bayInterrupt = asserted;
        updateBaboon();
    }
    // port J bit 3, /MB_PWR_EN: low for on (DN190)
    static constexpr unsigned kBayPowerBit = 3;
    bool bayPower_ = false;
    BayModule bayModule_ = BayModule::Floppy;
    // port J bit 2, taken as the sleep signal; high when let go
    static constexpr unsigned kSleepLineBit = 2;
    bool sleepLine_ = true;
    bool slept_ = false;
    bool hasRun_ = false;  // since power-on: before that there is no state to keep
    bool adapter_ = true;
    DuoBattery battery_;
};

}  // namespace happymac
