// macintosh_powerbook500.hpp - the powerbook 520, 520c, 540, 540c, 190 and 190cs (experimental power manager)
// references: Macintosh PowerBook 520 and 540 Developer Note ("DN"); Macintosh PowerBook 190 Developer Note ("DN190"); Apple's ROM source (UniversalTables.a, HardwarePrivateEqu.a, SizeMem.a, PowerMgrPrimitives.a); the ROMs B6909089 and 4D27039C

#pragma once

#include <array>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/ide/ata_disk.hpp"
#include "happymac/devices/video/color_screen_controller.hpp"
#include "happymac/devices/power/duo_battery.hpp"
#include "happymac/devices/power/duo_power_manager.hpp"
#include "happymac/devices/video/external_video_controller.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/expansion/optional_part.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/devices/sound/whitney_sound.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// an MC68LC040 with pratt, whitney, combo, singer, the csc, sonic (DN)
// experimental: the power manager runs version $06 of a later rom's program
// its mask rom was never dumped, and this rom sends it none
class MacintoshPowerBook500 {
public:
    // --- the map: PrattTable ---
    static constexpr Address kBlockRom = 0x40000000;
    // 2 MB of rom at $40000000 (DN)
    static constexpr size_t kRomSize = 2u * 1024u * 1024u;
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
    // whitney's power control and revision registers (HardwarePrivateEqu.a)
    static constexpr Address kWhitneyPowerControl = 0x50F96000;
    static constexpr Address kSingerBase = 0x50140000;
    // the pratt's registers, CSR1-CSR7 at +$07 to +$1F
    static constexpr Address kPrattBase = 0x50080000;
    static constexpr Address kPrattDecoderBase = 0x50F80000;
    // the pratt's chip id, CSR0, beside the cpu id register
    static constexpr Address kPrattChipId = 0x5FFFFFF8;
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    // the panel's frame buffer (VideoInfoPratt)
    static constexpr Address kFrameBuffer = 0x60000000;

    // 4 MB built in, bank A; the card's banks C-F (DN)
    static constexpr size_t kPermanentRam = 4u * 1024u * 1024u;

    static constexpr Hertz kCpuClock520 = 25'000'000;
    static constexpr Hertz kCpuClock540 = 33'000'000;
    // the via's clock: 15.6672 MHz, as every mac
    static constexpr Hertz kSystemClock = 15'667'200;
    static constexpr Hertz kViaClock = kSystemClock / 20;
    static constexpr Hertz kViaAccessRate = 2'000'000;
    static constexpr Hertz kSccClock = rate::kScc;
    static constexpr Hertz kPmgrClock = DuoPowerManager::kFastHz;

    // the panels: 640 x 480 (DN table 3-6; DN190 table 3-3)
    // the 190 and 190cs: this board's successor, with baboon for ide
    enum class Board { Pb520, Pb520c, Pb540, Pb540c, Pb190, Pb190cs };
    static constexpr bool board190(Board b) { return b == Board::Pb190 || b == Board::Pb190cs; }
    static constexpr Hertz boardClock(Board b) {
        return (b == Board::Pb540 || b == Board::Pb540c || board190(b)) ? kCpuClock540 : kCpuClock520;
    }
    static constexpr bool colourPanel(Board b) {
        return b == Board::Pb520c || b == Board::Pb540c || b == Board::Pb190cs;
    }
    // the 500 series' cpu id, one record for all four (InfoBlackbird)
    static constexpr uint32_t kCpuId = 0xA55A1808u;
    // the 190's cpu id, from its rom's record
    static constexpr uint32_t kCpuId190 = 0xA55A180Bu;
    static constexpr uint32_t cpuIdFor(Board b) { return board190(b) ? kCpuId190 : kCpuId; }
    // the 190's csc chip id: non-zero, upper bits clear
    static constexpr uint8_t kCsc190ChipId = 0x01;
    // the 190's panel ids, from the csc driver's table: 3 gray, 2 colour
    static constexpr uint8_t kPanel190Gray = 3;
    static constexpr uint8_t kPanel190csDualScan = 2;
    // the bay's DEV_ID(0-2) on the power manager's port I bits 4-2
    static constexpr uint8_t kBayDevIdMask = 0x1C;

    MacintoshPowerBook500(Board board, RomImage rom, size_t ramBytes)
        : board_(board),
          cpuClock_(boardClock(board)),
          rom_(std::move(rom)),
          machine_(boardName(board), AddressDecoder::Unmapped::BusError),
          ram_("RAM", ramBytes < kPermanentRam ? kPermanentRam : ramBytes),
          romDevice_("ROM", rom_.bytes()),
          cpu_(machine_, M68000::Model::Mc68040) {
        cpuIdDevice_.value = cpuIdFor(board);
        // the 500 series' panel ids are not derived: the duos' are taken
        uint8_t panel = colourPanel(board_) ? ColorScreenController::kColourActiveMatrixPanel
                                            : ColorScreenController::kGrayActiveMatrixPanel;
        if (board_ == Board::Pb190) panel = kPanel190Gray;
        if (board_ == Board::Pb190cs) panel = kPanel190csDualScan;
        csc_.setPanel(panel, ColorScreenController::kHeight, colourPanel(board_));
        if (board190(board_)) csc_.setChipId(kCsc190ChipId);
        if (board190(board_)) fitVideoCard(false);  // an option
        if (board190(board_)) sound_.setBoard(WhitneySound::Board::PowerBook190);
        // the 190cs has a lithium ion pack, the 190 nimh (DN190)
        if (board_ == Board::Pb190cs) battery_.setPack(DuoBattery::k190LithiumPack);
        if (board_ == Board::Pb190) battery_.setPack(DuoBattery::k190NickelPack);
        configureClocks();
        configureWaitStates();
        configureDecoder();
        configureWiring();
        csc_.onInterrupt([this](bool asking) {
            videoIrqLine_.drive(videoIrqDriver_, !asking);
        });
    }

    static const char* boardName(Board b) {
        switch (b) {
            case Board::Pb520c: return "Macintosh PowerBook 520c";
            case Board::Pb540: return "Macintosh PowerBook 540";
            case Board::Pb540c: return "Macintosh PowerBook 540c";
            case Board::Pb190: return "Macintosh PowerBook 190";
            case Board::Pb190cs: return "Macintosh PowerBook 190cs";
            default: return "Macintosh PowerBook 520";
        }
    }

    const MachineProfile& profile() const {
        switch (board_) {
            case Board::Pb520c: return profileFor(MachineKind::MacintoshPowerBook520c);
            case Board::Pb540: return profileFor(MachineKind::MacintoshPowerBook540);
            case Board::Pb540c: return profileFor(MachineKind::MacintoshPowerBook540c);
            case Board::Pb190: return profileFor(MachineKind::MacintoshPowerBook190);
            case Board::Pb190cs: return profileFor(MachineKind::MacintoshPowerBook190cs);
            default: return profileFor(MachineKind::MacintoshPowerBook520);
        }
    }
    Board board() const { return board_; }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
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

    // --- the power manager's program (experimental) ---
    // BORG at $11EB04 in the roms that carry it
    static constexpr size_t kProgramTag = 0x11EB04;
    static constexpr uint8_t kProgramVersion = 0x06;
    // the program from a 190 or powerpc upgrade rom; empty if absent
    static std::vector<uint8_t> powerManagerProgram(const std::vector<uint8_t>& file) {
        const size_t at = kProgramTag + 4;
        if (file.size() < at + DuoPowerManager::kSramBytes) return {};
        if (std::memcmp(file.data() + kProgramTag, "BORG", 4) != 0) return {};
        if (file[at + 4] != kProgramVersion) return {};
        return std::vector<uint8_t>(file.begin() + long(at),
                                    file.begin() + long(at + DuoPowerManager::kSramBytes));
    }
    // a rom holding the program, or the mask rom; whether found
    bool fitPowerManagerFile(const std::vector<uint8_t>& file) {
        if (file.size() == 0x200) return pmgr_.fitMaskRom(file);
        const std::vector<uint8_t> program = powerManagerProgram(file);
        return !program.empty() && pmgr_.loadResidentProgram(program);
    }

    // the 640 x 480 panel, resolved by the csc
    const uint8_t* panelPixels() const { return reinterpret_cast<const uint8_t*>(csc_.frame()); }
    unsigned panelWidth() const { return ColorScreenController::kWidth; }
    unsigned panelHeight() const { return csc_.panelLines(); }
    unsigned panelBytesPerLine() const { return ColorScreenController::kWidth * 4u; }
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
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>((transitionCode >> 1) & 0x7Fu), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    AdbMouse& adbMouse() { return adbMouse_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbWire& adbWire() { return adbWire_; }

    void restoreBattery(uint32_t seconds, const uint8_t* pram) {
        pmgr_.setSeconds(seconds);
        if (pram)
            for (unsigned i = 0; i < 256; ++i) pmgr_.setParameterRam(i, pram[i]);
    }
    uint8_t batteryParameterRam(unsigned i) const { return pmgr_.parameterRam(i); }
    uint32_t batterySeconds() const { return pmgr_.seconds(); }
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
    enum class BayModule { Empty, Floppy, Ide };
    void setBayModule(BayModule m) {
        if (!board190(board_) || m == bayModule_) return;
        // one module comes out before another goes in
        if (bayModule_ != BayModule::Empty && m != BayModule::Empty) setBayModule(BayModule::Empty);
        bayModule_ = m;
        bayPowerChanged();  // a module put into a powered bay starts at once
        baboon_.setDeviceIn(m != BayModule::Empty);
    }
    BayModule bayModule() const { return bayModule_; }

    // the external video, keystone and ariel; a card on the 190
    ExternalVideoController& externalVideo() { return keystone_; }
    const ExternalVideoController& externalVideo() const { return keystone_; }
    void connectMonitor(const Monitor& m) { keystone_.connectMonitor(m); }
    void fitVideoCard(bool fitted) {
        if (!board190(board_)) return;
        for (OptionalPart* p : {&keystoneRegistersPart_, &keystoneControlPart_, &keystoneVideoRamPart_})
            p->fit(fitted);
        keystone_.setPowered(supply_.on() && fitted);
    }
    bool videoCardFitted() const { return keystoneRegistersPart_.fitted(); }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        csc_.reset();
        sound_.reset();
        // the drive's reset follows the system's, as the powerbook 150
        if (ideDisk_) {
            ideDisk_->setResetLine(true);
            ideDisk_->setResetLine(false);
        }
        updateInterruptLines();
        machine_.decoder().setMode(MapMode::Overlay);
    }

    void powerOn() {
        // the pratt's ram decode survives a system reset (derived from the rom)
        // a wake is a reset, and it restores everything but the decode
        ramBanks_.density = RamBanks::kDefaultDensity;
        ramBanks_.config = RamBanks::kDefaultConfig;
        // baboon starts with no change to report
        baboon_.bayChange = 0;
        resetDevices();
        csc_.setPowered(false);
        csc_.start();
        keystone_.setPowered(false);
        keystone_.start();
        pmgr_.reset();
        pmgr_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kPmgrClock));
        machine_.setResetOutput([this] { resetDevices(); });
        tickVerticalBlank();
        cpu_.reset();
        cpu_.holdInReset(true);
        updateCpuPower();
    }

private:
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

    // the pratt translates bus cycles as the duo's mbt; charged the same
    static constexpr unsigned kTranslationClocks = (1u + 3u + 1u) - 2u;
    void configureWaitStates() {
        const bool fast = cpuClock_ >= kCpuClock540;
        const unsigned ram = 2u;
        const unsigned rom = fast ? 5u : 4u;
        machine_.setWaitStates([this, ram, rom](const BusCycle& cycle) -> unsigned {
            const unsigned via = unsigned(cpuClock_ / kViaAccessRate) - 2u + kTranslationClocks;
            const Address a = cycle.address;
            const Address block = a & 0xF0000000u;
            if (block == 0x00000000u) return ram;
            if (block == kBlockRom) return rom;
            const Address io = a & kIoSelect;
            if (io == kVia1Base || io == kVia2Base) return via;
            if (io == kSccBase)
                return 1u + kTranslationClocks + sccRecovery_.holdOff(machine_, cpuClock_, 2u + 1u);
            return 1u + kTranslationClocks;
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        // the overlay ends on the first access to rom space (DN)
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

        ramBanks_.ram = &ram_;
        ramBanks_.nothingFitted = &prattAck_;
        ramBanks_.configure(board190(board_) ? RamBanks::fitted190(ram_.size())
                                             : RamBanks::fitted(ram_.size()));
        for (Address base = 0; base < RamBanks::kDecoded; base += 0x100000) {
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

        DecodeRule frameBuffer;
        frameBuffer.name = "LCD frame buffer (CSC)";
        frameBuffer.significant = 0xFF800000u;
        frameBuffer.match = kFrameBuffer;
        frameBuffer.select = static_cast<Address>(ColorScreenController::kVideoRamBytes - 1);
        frameBuffer.modes = MapMode::Any;
        frameBuffer.device = &csc_.videoRam();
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
        io("Pratt (decoder base)", kPrattDecoderBase, &pratt_, 0x1FFF, Termination::Dtack);

        DecodeRule prattRule;
        prattRule.name = "Pratt";
        prattRule.significant = 0xFFFFE000u;
        prattRule.match = kPrattBase;
        prattRule.select = 0x1FFF;
        prattRule.modes = MapMode::Any;
        prattRule.device = &pratt_;
        prattRule.portBytes = 1;
        d.addRule(prattRule);

        DecodeRule singerRule = prattRule;
        singerRule.name = "Singer";
        singerRule.match = kSingerBase;
        singerRule.device = &singer_;
        singerRule.portBytes = 2;
        d.addRule(singerRule);

        if (board190(board_)) {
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
        decodeCpuId(d);
    }

    void decodeCpuId(AddressDecoder& d) {
        DecodeRule idRule;
        idRule.name = "Pratt chip ID / CPU ID";
        idRule.significant = 0xFFFFFFF8u;
        idRule.match = kPrattChipId;
        idRule.select = 0x7;
        idRule.modes = MapMode::Any;
        idRule.device = &cpuIdDevice_;
        d.addRule(idRule);
    }

    void configureWiring() {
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
        via1_.attachPortA(2, idLowLine_);
        via1_.attachPortA(4, idHighLine_);
        via1_.attachPortA(6, idLowLine_);
        // PB3 /SCSI.DISK.MODE: high until an adapter cable grounds it (DN190)
        via1_.attachPortB(kScsiDiskModeBit, scsiDiskModeLine_);
        // VIA2 port B: PB1 /PMACK, PB2 /PMREQ; directions fixed
        via2_.setFixedDirections(0x7F, 0x00, 0x06, 0x04);
        via2_.attachPortB(1, pmAckLine_);
        via2_.attachPortB(2, pmReqLine_);
        via2_.setPortAccessClearsFlags(false);
        // VIA2 port A: ethernet, slot E, video; low while asking (VIA2InitPratt)
        via2_.attachPortA(0, ethernetIrqLine_);
        // slots A-D: none on the 500; the 190's ide asks as slot C
        for (unsigned bit = 1; bit <= 4; ++bit)
            via2_.attachPortA(bit, (bit == kSlotCBit && board190(board_)) ? slotCIrqLine_ : idHighLine_);
        via2_.attachPortA(5, slotEIrqLine_);
        keystone_.attachInterrupt(slotEIrqLine_);
        if (board190(board_)) keystone_.setIdentity(ExternalVideoController::kCardIdentity190);
        via2_.attachPortA(6, videoIrqLine_);
        via2_.attachCa1(slotInterruptOr_);
        slotOrDriver_ = slotInterruptOr_.addDriver();
        videoIrqDriver_ = videoIrqLine_.addDriver();
        videoIrqLine_.drive(videoIrqDriver_, true);
        slotCIrqDriver_ = slotCIrqLine_.addDriver();
        slotCIrqLine_.drive(slotCIrqDriver_, true);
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
        // the keyboard and trackpad as adb devices on its line
        adbDriver_ = adbLine_.addDriver();
        adbLine_.driveTristate(adbDriver_, false, false);
        pins.adbPullLow = [this](bool low) { adbLine_.driveTristate(adbDriver_, false, low); };
        pins.adbLevel = [this] { return adbLine_.level(); };
        adbLine_.observe([this](bool) { pmgr_.adbLineChanged(); });
        pmgr_.setPins(pins);
        adbWire_.addDevice(adbKeyboard_);
        adbWire_.addDevice(adbMouse_);

        supplyLineDriver_ = supplyLine_.addDriver();
        supplyLine_.drive(supplyLineDriver_, false);
        supply_.attachPowerFailWarning(supplyLine_);
        supply_.observe([this](bool) {
            csc_.setPowered(supply_.on());
            keystone_.setPowered(supply_.on() && videoCardFitted());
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
        pratt_.hook = report("Pratt");
        whitney_.hook = report("Whitney");
        singer_.hook = report("Singer");
        pratt_.readBack = [this](Address a, uint8_t stored) { return prattRead(a, stored); };
        pratt_.written = [this](Address a, uint8_t v) {
            if (a == kPrattRamDensity) ramBanks_.density = v;
            if (a == kPrattRamConfig) ramBanks_.config = v;
            if (a == kPrattNapReg && (v & kPrattPowerCycle)) nap();
        };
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
        cpu_.setInterruptLevel(level);
        if (level && napping_) napWake();
    }

    // power cycling (PowerCycle040): the rom writes the pratt's nap register
    // what follows is taken from the duos' msc: off until an interrupt
    static constexpr Address kPrattNapReg = 0x1B;
    static constexpr uint8_t kPrattPowerCycle = 0x01;
    void nap() {
        if (napping_) return;
        napping_ = true;
        ++napGeneration_;
        updateCpuPower();
        updateInterruptLines();
    }
    void napWake() {
        if (!napping_ || napWakePending_) return;
        napWakePending_ = true;
        const uint64_t generation = napGeneration_;
        machine_.scheduler().scheduleAfter(0, [this, generation] {
            napWakePending_ = false;
            if (generation != napGeneration_ || !napping_) return;
            napping_ = false;
            wakingFromNap_ = true;
            updateCpuPower();
            wakingFromNap_ = false;
        }, "Pratt nap wake");
    }

    // --- the power manager's pins ---
    // the program drives the duos' pins, so their wiring is taken
    uint8_t pmgrPortLevel(unsigned port) {
        switch (port) {
        case DuoPowerManager::kA: {
            uint8_t v = 0xFF;
            if (powerKeyDown_) v = static_cast<uint8_t>(v & ~0x20u);
            return v;
        }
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
            return v;
        }
        case DuoPowerManager::kG: {
            uint8_t v = static_cast<uint8_t>(0xFF & ~0x40u);
            if (adapter_) v = static_cast<uint8_t>(v | 0x40u);
            return v;
        }
        case DuoPowerManager::kI: {
            // the 190's bay: DEV_ID 000 floppy, 011 ide, 111 empty (DN190 table 4-2)
            uint8_t v = 0xFF;
            if (board190(board_) && bayModule_ == BayModule::Floppy)
                v = static_cast<uint8_t>(v & ~kBayDevIdMask);
            else if (board190(board_) && bayModule_ == BayModule::Ide)  // 011b
                v = static_cast<uint8_t>((v & ~kBayDevIdMask) | (3u << 2));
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
        case DuoPowerManager::kF:
            pmIntLine_.driveTristate(pmIntDriver_, false, low(2));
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

    void updateCpuPower() {
        // the system's power or reset ends a nap as well
        if (!supply_.on() || systemReset_) napping_ = false;
        const bool held = !supply_.on() || systemReset_ || napping_;
        if (held == cpu_.heldInReset()) return;
        // the system reset does not put back the pratt's ram decode
        if (!held && !wakingFromNap_) resetDevices();
        cpu_.holdInReset(held);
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

    // the pratt's registers (HardwarePrivateEqu.a): CSR1 speed and boot
    // CSR7 reads zero; the rest keep what is written
    static constexpr Address kPrattSysStat = 0x07;
    static constexpr Address kPrattVersion = 0x1F;
    static constexpr Address kPrattRamDensity = 0x0F;  // CSR3
    static constexpr Address kPrattRamConfig = 0x13;  // CSR4
    uint8_t prattRead(Address a, uint8_t stored) const {
        if (a == kPrattSysStat) {
            const uint8_t speed = cpuClock_ >= kCpuClock540 ? 3u : 2u;
            return static_cast<uint8_t>(speed | (1u << 2) | (1u << 3));
        }
        if (a == kPrattVersion) return 0;
        return stored;
    }

    // the ram as the pratt decodes it: six banks, each in its 8 MB window
    // an empty window is acknowledged, as the duos' msc
    struct RamBanks : Device {
        static constexpr unsigned kBanks = 6;
        static constexpr size_t kMegabyte = 0x100000;
        static constexpr size_t kWindow = 8 * kMegabyte;
        static constexpr Address kDecoded = Address(kBanks * kWindow);
        std::string name_ = "RAM";
        Ram* ram = nullptr;
        Device* nothingFitted = nullptr;
        std::array<size_t, kBanks> size{};
        std::array<size_t, kBanks> storage{};
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory

        // bank A the board's 4 MB; the card's banks of 4 or 8 MB (DN table 4-1)
        static std::array<size_t, kBanks> fitted(size_t total) {
            std::array<size_t, kBanks> banks{};
            banks[0] = kPermanentRam;
            size_t card = total > kPermanentRam ? total - kPermanentRam : 0;
            const size_t each = card > 16 * kMegabyte ? 8 * kMegabyte : 4 * kMegabyte;
            for (unsigned b = 2; b < kBanks && card >= each; ++b) {
                banks[b] = each;
                card -= each;
            }
            return banks;
        }
        // the 190's: the board's 4 or 8 MB is bank A; the card from C (DN190)
        static std::array<size_t, kBanks> fitted190(size_t total) {
            std::array<size_t, kBanks> banks{};
            const bool smallBoard = total <= 4 * kMegabyte || total == 12 * kMegabyte;
            const size_t board = smallBoard ? 4 * kMegabyte : 8 * kMegabyte;
            banks[0] = board;
            size_t card = total > board ? total - board : 0;
            const size_t each = card > 16 * kMegabyte ? 8 * kMegabyte : 4 * kMegabyte;
            for (unsigned b = 2; b < kBanks && card >= each; ++b) {
                banks[b] = each;
                card -= each;
            }
            return banks;
        }
        void configure(const std::array<size_t, kBanks>& banks) {
            size = banks;
            size_t at = 0;
            for (unsigned b = 0; b < kBanks; ++b) {
                storage[b] = at;
                at += banks[b];
            }
        }
        // the pratt's CSR3 density and CSR4 configuration (SizeMem.a PrattMerge)
        // at reset every bank is 8 MB and occupied
        static constexpr uint8_t kDefaultDensity = 0x07;
        static constexpr uint8_t kDefaultConfig = 0x3F;
        uint8_t density = kDefaultDensity;
        uint8_t config = kDefaultConfig;
        size_t decodedSize(unsigned bank) const {
            if (!(config & (1u << bank))) return 0;
            if (bank < 2) {
                switch (density & 0x03u) {
                case 0x02: return 2 * kMegabyte;
                case 0x01: return 4 * kMegabyte;
                case 0x03: return 8 * kMegabyte;
                default: return 0;
                }
            }
            switch ((density >> 2) & 0x03u) {
            case 0x02: return 4 * kMegabyte;
            case 0x01: return 8 * kMegabyte;
            default: return 2 * kMegabyte;
            }
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            size_t start = 0;
            for (unsigned bank = 0; bank < kBanks; ++bank) {
                const size_t window = decodedSize(bank);
                if (a < start + window) {
                    if (size[bank] == 0) break;
                    ram->access(c, Address(storage[bank] + (a - start) % size[bank]));
                    return;
                }
                start += window;
            }
            nothingFitted->access(c, a);
        }
    };

    // the cpu id register, read only; the pratt chip id reads 0
    struct CpuIdRegister : Device {
        std::string name_ = "CPU ID";
        uint32_t value = 0;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            const uint64_t both = uint64_t(value);  // $5FFFFFF8-$5FFFFFFB read 0
            const unsigned size = c.size > 4 ? 4u : c.size;
            const unsigned shift = 8u * (8u - (a & 7u) - size);
            const uint64_t mask = (uint64_t(1) << (8u * size)) - 1u;
            c.completeRead(BusData((both >> shift) & mask));
        }
    };

    // the 190's baboon: ide and pcmcia decode (DN190)
    // registers derived from the rom's ata routines; the 630's task file layout
    struct Baboon : Device {
        static constexpr Address kTaskFileEnd = 0x40;
        static constexpr Address kControlBlock = 0x20;
        std::string name_ = "Baboon";
        AtaDisk* drive = nullptr;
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
        AtaDisk* bayDrive = nullptr;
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
        void taskFile(BusCycle& c, Address a, AtaDisk* drive) {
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
        if (!board190(board_)) return;
        ideDisk_ = std::make_unique<AtaDisk>("IDE disk", std::move(blocks), std::move(identity));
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
        if (!board190(board_)) return;
        AtaDisk::Identity id = ideIdentity(blocks.size());
        bayDisk_ = std::make_unique<AtaDisk>("bay IDE disk", std::move(blocks), std::move(id));
        baboon_.bayDrive = bayDisk_.get();
        bayDisk_->onInterrupt([this](bool asserted) {
            baboon_.bayInterrupt = asserted;
            updateBaboon();
        });
        updateBaboon();
    }
    AtaDisk* bayIdeDisk() { return bayDisk_.get(); }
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

private:
    const Board board_;
    const Hertz cpuClock_;
    RomImage rom_;
    Machine machine_;
    Ram ram_;
    Rom romDevice_;
    DuoPowerManager pmgr_;
    RamBanks ramBanks_;
    CpuIdRegister cpuIdDevice_;
    RegisterBlock pratt_{"Pratt"};
    RegisterBlock whitney_{"Whitney power control"};
    WhitneySound sound_{"Whitney sound"};
    RegisterBlock singer_{"Singer"};
    Baboon baboon_;
    std::unique_ptr<AtaDisk> ideDisk_;
    std::unique_ptr<AtaDisk> bayDisk_;
    bool ideInterrupt_ = false;
    RegisterHook registerHook_;
    VpaResponder autovector_{"autovector"};
    DsackResponder prattAck_{"Pratt /DSACK (no bank)"};
    ColorScreenController csc_{machine_};
    ExternalVideoController keystone_{machine_};
    OptionalPart keystoneRegistersPart_{"Keystone", keystone_.registers()};
    OptionalPart keystoneControlPart_{"Keystone (control)", keystone_.control()};
    OptionalPart keystoneVideoRamPart_{"Video RAM (Keystone)", keystone_.videoRam()};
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
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    Signal& supplyLine_ = machine_.addSignal("system power", Combine::Exclusive);
    int supplyLineDriver_ = 0;
    PowerSupply supply_{machine_, false};
    bool systemReset_ = true;
    bool napping_ = false;  // power cycling: the processor off the bus
    bool napWakePending_ = false;
    bool wakingFromNap_ = false;
    uint64_t napGeneration_ = 0;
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
        if (!board190(board_)) return;
        baboon_.bayConnected = bayModule_ == BayModule::Ide && bayDisk_ && bayPower_ && baboon_.bayIdeEnabled();
        slotCIrqLine_.drive(slotCIrqDriver_, !(baboon_.ideAsks() || baboon_.bayAsks()));
        floppyDrive_.setConnected(bayModule_ == BayModule::Floppy && bayPower_ && baboon_.floppyEnabled());
    }
    // the bay's ide drive is reset as its module powers up
    void bayPowerChanged() {
        if (bayDisk_ && bayPower_ && bayModule_ == BayModule::Ide) {
            bayDisk_->setResetLine(true);
            bayDisk_->setResetLine(false);
        }
        updateBaboon();
    }
    // port J bit 3, /MB_PWR_EN: low for on (DN190)
    static constexpr unsigned kBayPowerBit = 3;
    bool bayPower_ = false;
    BayModule bayModule_ = BayModule::Floppy;
    // port J bit 2, taken as the sleep signal; high when let go
    static constexpr unsigned kSleepLineBit = 2;
    bool sleepLine_ = true;
    bool adapter_ = true;
    DuoBattery battery_;

    M68000 cpu_;
};

class MacintoshPowerBook520 : public MacintoshPowerBook500 {
public:
    static constexpr Hertz kCpuClock = kCpuClock520;
    MacintoshPowerBook520(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBook500(Board::Pb520, std::move(rom), ramBytes) {}
    // with the power manager's program in card; the slot is ignored
    MacintoshPowerBook520(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBook500(Board::Pb520, std::move(rom), ramBytes) { fitPowerManagerFile(card); }
};

class MacintoshPowerBook520c : public MacintoshPowerBook500 {
public:
    static constexpr Hertz kCpuClock = kCpuClock520;
    MacintoshPowerBook520c(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBook500(Board::Pb520c, std::move(rom), ramBytes) {}
    MacintoshPowerBook520c(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBook500(Board::Pb520c, std::move(rom), ramBytes) { fitPowerManagerFile(card); }
};

class MacintoshPowerBook540 : public MacintoshPowerBook500 {
public:
    static constexpr Hertz kCpuClock = kCpuClock540;
    MacintoshPowerBook540(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBook500(Board::Pb540, std::move(rom), ramBytes) {}
    MacintoshPowerBook540(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBook500(Board::Pb540, std::move(rom), ramBytes) { fitPowerManagerFile(card); }
};

class MacintoshPowerBook540c : public MacintoshPowerBook500 {
public:
    static constexpr Hertz kCpuClock = kCpuClock540;
    MacintoshPowerBook540c(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBook500(Board::Pb540c, std::move(rom), ramBytes) {}
    MacintoshPowerBook540c(RomImage rom, size_t ramBytes, std::vector<uint8_t> card, unsigned)
        : MacintoshPowerBook500(Board::Pb540c, std::move(rom), ramBytes) { fitPowerManagerFile(card); }
};

// the powerbook 190 (1995): experimental only for its power manager's mask rom
class MacintoshPowerBook190 : public MacintoshPowerBook500 {
public:
    static constexpr Hertz kCpuClock = kCpuClock540;
    MacintoshPowerBook190(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBook500(Board::Pb190, std::move(rom), ramBytes) {}
};

class MacintoshPowerBook190cs : public MacintoshPowerBook500 {
public:
    static constexpr Hertz kCpuClock = kCpuClock540;
    MacintoshPowerBook190cs(RomImage rom, size_t ramBytes = kPermanentRam)
        : MacintoshPowerBook500(Board::Pb190cs, std::move(rom), ramBytes) {}
};

}  // namespace happymac
