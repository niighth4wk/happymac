// macintosh_quadra630.hpp - the lc 630, quadra 630 and lc 580
// references: Macintosh LC 630 and Macintosh Quadra 630 Developer Note ("DN"); LC 580 Service Source and Technical Information; Apple Technical Q&A HW 29; Quantum ProDrive LPS 270/540AT Product Manual (81-104074-01); the machines' ROMs

#pragma once

#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <iterator>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/ide/ata_disk.hpp"
#include "happymac/devices/sound/dfac2.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/system/push_button_via2.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/network/sonic.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/video/valkyrie.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/centris/macintosh_centris.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// the lc 630 and quadra 630 (july 1994): the 605's design (DN ch. 2)
// f108 (memory, scsi, scc, ide), primetime ii, dfac ii, cuda, valkyrie
// the 605's base table with valkyrie, ide at $50F1A000 and no dafb
class MacintoshQuadra630Family {
public:
    // the boards: the quadra 630 (MC68040), lc 630 (MC68LC040), told by cpu id
    // the lc 580: this family's rom, a second simm, a built-in display, buttons
    enum class Board { Lc630, Quadra630, Lc580 };
    Board board() const { return board_; }
    Hertz cpuClock() const { return kCpuClock; }

    // --- the centris's i/o map, with the 630's three changes ---
    static constexpr Address kBlockRom = MacintoshCentris::kBlockRom;
    static constexpr Address kVia1Base = MacintoshCentris::kVia1Base;
    static constexpr Address kVia2Base = MacintoshCentris::kVia2Base;
    static constexpr Address kEthernetRomBase = MacintoshCentris::kEthernetRomBase;
    static constexpr Address kSonicBase = MacintoshCentris::kSonicBase;
    static constexpr Address kSccBase = MacintoshCentris::kSccBase;
    static constexpr Address kMemcBase = MacintoshCentris::kMemcBase;
    static constexpr Address kScsiBase = MacintoshCentris::kScsiBase;
    static constexpr Address kScsiDack = MacintoshCentris::kScsiDack;
    static constexpr Address kSoundBase = MacintoshCentris::kSoundBase;
    static constexpr Address kIosbBase = MacintoshCentris::kIosbBase;
    static constexpr Address kSwimBase = MacintoshCentris::kSwimBase;
    static constexpr Address kIoRepeat = MacintoshCentris::kIoRepeat;
    static constexpr Address kCpuIdRegister = MacintoshCentris::kCpuIdRegister;
    static constexpr uint8_t kBatmanVersion = MacintoshCentris::kBatmanVersion;
    // base-table entry 27, repeating as the i/o block does
    static constexpr Address kIdeBase = 0x5001A000;
    // the communication slot's modem space (ImmgPrimitives.a OptMdmBase)
    static constexpr Address kCommSlotBase = 0x50009000;
    // valkyrie's clut, VDACAddr
    static constexpr Address kValkyrieClutBase = 0x50024000;
    static constexpr Address kValkyrieBase = 0x5002A000;
    // display ram from $F9000000 (DN ch. 2)
    static constexpr Address kFrameBufferBase = 0xF9000000;

    // the cpu id: both 630s are box $5C, gestalt 98 (DN; HW 29)
    // which $5C word is which 630 is not known
    static constexpr uint32_t kCpuIdQuadra630 = 0xA55A2250;
    static constexpr uint32_t kCpuIdLc630 = 0xA55A2252;
    // the lc 580's cpu id: box $5D, gestalt 99 (HW 29); the first word taken
    static constexpr uint32_t kCpuIdLc580 = 0xA55A225A;
    static uint32_t cpuIdFor(Board b) {
        if (b == Board::Lc580) return kCpuIdLc580;
        return b == Board::Lc630 ? kCpuIdLc630 : kCpuIdQuadra630;
    }

    // the bus at 33 MHz, the processor at 66 (DN ch. 2)
    static constexpr Hertz kCpuClock = 33'000'000;
    // the i/o and via clocks as the centris's (DN ch. 2)
    static constexpr Hertz kIoClock = MacintoshCentris::kIoClock;
    static constexpr Hertz kViaClock = MacintoshCentris::kViaClock;
    static constexpr Hertz kEgretClock = Egret::kFastHz;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB built in, one 72-pin simm to 36 MB (DN ch. 1, 4)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    // 1 MB of display ram, not expandable (DN ch. 2)
    static constexpr size_t kVramBytes = 1024u * 1024u;
    static constexpr size_t kVramSizes[] = {kVramBytes};

    // VIA1 and cuda's link as the 605's
    enum Via1PortA : unsigned { kTestFixture = 0, kHeadSel = 5, kSccWReq = 7 };
    enum Via1PortB : unsigned { kTreq = 3, kByteAck = 4, kTip = 5 };
    // cuda's pins as the lc 550's: PA0 SHUTDOWN_ENABLE for soft power
    enum CudaPortA : unsigned {
        kCudaShutdownEnable = 0, kCudaPowerKey = 2, kCudaPa4 = 4, kCudaAdbIn = 6, kCudaAdbOut = 7,
    };
    enum CudaPortB : unsigned {
        kCudaPowerSense = 0, kCudaTreq = 1, kCudaByteAck = 2, kCudaTip = 3,
        kCudaViaClock = 4, kCudaViaData = 5, kCudaIicData = 6, kCudaIicClock = 7,
    };
    enum CudaPortC : unsigned { kCudaReset = 3 };

    // cudaRom is cuda's firmware; the board has 1 MB of vram only
    MacintoshQuadra630Family(RomImage rom, size_t ramBytes, size_t /*vramBytes*/,
                             std::vector<uint8_t> cudaRom, Board board)
        : board_(board),
          rom_(std::move(rom)),
          vram_("display RAM", kVramBytes),
          machine_(board == Board::Quadra630 ? "Macintosh Quadra 630"
                   : board == Board::Lc580   ? "Macintosh LC 580"
                                             : "Macintosh LC 630",
                   AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          cuda_(std::move(cudaRom)),
          fpu_(Mc68881::Variant::Mc68040),
          cpu_(machine_, M68000::Model::Mc68040) {
        fitRam(ramBytes);
        memcjr_.onWrite([this](unsigned offset) {
            if (offset >= kBankRegister && offset <= kTopRegister) rebuildRamMap();
        });
        rebuildRamMap();
        cpuId_.value = cpuIdFor(board);
        // the quadra 630's MC68040 has an fpu; the lc 630's MC68LC040 none
        if (board == Board::Quadra630) cpu_.attachFloatingPoint(fpu_);
        configureClocks();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(board_ == Board::Quadra630 ? MachineKind::MacintoshQuadra630
                          : board_ == Board::Lc580   ? MachineKind::MacintoshLC580
                                                     : MachineKind::MacintoshLC630);
    }
    Machine& machine() { return machine_; }
    Ram& ram() { return *banks_[0]; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Via& via1() { return via1_; }
    Via& via2() { return via2_; }
    LatchedRegisters& memcjr() { return memcjr_; }
    Ncr53c96& scsi() { return scsi_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    Scc& scc() { return scc_; }
    Swim& swim() { return swim_; }
    Sonic& sonic() { return sonic_; }
    // a sonic only with a comm slot ethernet card (DN table 1-1)
    bool ethernetFitted() const { return sonicPart_.fitted(); }
    // an ethernet card in the comm slot, before power-on (DN ch. 1)
    // the centris's sonic and prom; its interrupt on VIA2 PA0
    void fitEthernet(bool fitted) {
        sonicPart_.fit(fitted);
        ethernetRomPart_.fit(fitted);
    }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { asc_.setJackPlugged(plugged); }
    FloppyDrive& internalDrive() { return internalDrive_; }
    Ram& vram() { return vram_; }
    Egret& egret() { return cuda_; }
    // cuda runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { cuda_.setRunAhead(on); }
    const Dfac2& dfac() const { return dfac_; }
    const ValkyrieClock& videoClock() const { return videoClock_; }
    AdbWire& adbWire() { return adbWire_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void pressKeyboardPower(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }
    // the keyboard's power key: cuda's PA2 (DN ch. 1)
    void powerKey(bool down) {
        const Tick now = machine_.scheduler().now();
        const Tick at = std::max(now, std::max(keyboardReadyAt_, lastKeyAt_));
        lastKeyAt_ = at;
        if (at == now) {
            pressKeyboardPower(down);
            return;
        }
        machine_.scheduler().scheduleAfter(at - now, [this, down] {
            pressKeyboardPower(down);
        }, "power key");
    }
    // supply on until cuda takes SHUTDOWN_ENABLE low
    bool supplyOn() const { return supply_.on(); }
    void connectMonitor(const Monitor& m) { valkyrie_.connectMonitor(m); }
    Valkyrie& valkyrie() { return valkyrie_; }
    // a push button; the lc 580's only
    void pressPushButton(unsigned button, bool down) { pushButtonVia2_.press(button, down); }
    const PushButtonVia2& pushButtons() const { return pushButtonVia2_; }

    // the lc 630's socket takes an MC68040 (DN ch. 2)
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }

    // the comm slot card's station address
    void setStationAddress(const std::array<uint8_t, 6>& station) {
        ethernetRom_.program(ethernetRomImage(station));
    }

    // fit the internal ide drive before power-on (DN ch. 1)
    void fitIdeDisk(std::vector<uint8_t> blocks, AtaDisk::Identity identity) {
        ideDisk_ = std::make_unique<AtaDisk>("IDE disk", std::move(blocks), std::move(identity));
        ide_.drive = ideDisk_.get();
        ideDisk_->onInterrupt([this](bool asserted) {
            ide_.interruptAsserted = asserted;
            ideIrqLine_.drive(ideIrqDriver_, !asserted);
        });
        ideDisk_->setPowered(true);
    }
    // the drive: a quantum prodrive lps 270AT, the user's choice
    // 944 x 14 x 40 default translation (quantum's manual); cylinders follow the image
    static constexpr uint16_t kLps270Heads = 14;
    static constexpr uint16_t kLps270Sectors = 40;
    static AtaDisk::Identity quadra630Drive(size_t blocks) {
        AtaDisk::Identity id;
        id.model = "QUANTUM LPS270A";
        id.configuration = 0x0040;
        id.heads = kLps270Heads;
        id.sectorsPerTrack = kLps270Sectors;
        const size_t cylinders = blocks / (size_t(kLps270Heads) * kLps270Sectors);
        id.cylinders = uint16_t(cylinders > 0xFFFF ? 0xFFFF : cylinders);
        id.lba = true;
        id.pioMode = 0;
        return id;
    }
    void fitIdeDisk(std::vector<uint8_t> blocks) {
        const size_t n = blocks.size() / AtaDisk::kSectorBytes;
        fitIdeDisk(std::move(blocks), quadra630Drive(n));
    }
    AtaDisk* ideDisk() { return ideDisk_.get(); }

    const uint8_t* screenPixels() const {
        if (!valkyrie_.running()) return nullptr;
        const size_t base = Valkyrie::kScreenOffset;
        if (valkyrie_.bitsPerPixel() >= 16) {
            const unsigned w = valkyrie_.width(), h = valkyrie_.height();
            resolved_.resize(size_t(w) * h);
            const uint8_t* fb = vram_.data() + base;
            const unsigned row = valkyrie_.rowBytes();
            for (unsigned y = 0; y < h; ++y)
                for (unsigned x = 0; x < w; ++x) {
                    const size_t o = size_t(y) * row + size_t(x) * 2u;
                    if (base + o + 1 >= vram_.size()) continue;
                    const uint16_t p = uint16_t(fb[o] << 8 | fb[o + 1]);
                    resolved_[size_t(y) * w + x] =
                        valkyrie_.monitor().shown(valkyrie_.directColour(p)) | 0xFF000000u;
                }
            return reinterpret_cast<const uint8_t*>(resolved_.data());
        }
        return vram_.data() + base;
    }
    unsigned screenWidth() const { return valkyrie_.width(); }
    unsigned screenHeight() const { return valkyrie_.height(); }
    unsigned rowBytes() const {
        return valkyrie_.bitsPerPixel() >= 16 ? valkyrie_.width() * 4u : valkyrie_.rowBytes();
    }
    unsigned bitsPerPixel() const {
        return valkyrie_.bitsPerPixel() >= 16 ? 32u : valkyrie_.bitsPerPixel();
    }
    const uint8_t* paletteForDepth() const {
        for (unsigned i = 0; i < 256; ++i) {
            const uint32_t c = valkyrie_.monitor().shown(valkyrie_.clutEntry(i));
            palette_[i * 3 + 0] = uint8_t(c >> 16);
            palette_[i * 3 + 1] = uint8_t(c >> 8);
            palette_[i * 3 + 2] = uint8_t(c);
        }
        return palette_.data();
    }

    void resetDevices() {
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        pushButtonVia2_.powerUp();
        memcjr_.reset(true);  memcjr_.reset(false);
        rebuildRamMap();
        primeTime_.reset(true);  primeTime_.reset(false);
        sonic_.reset(true); sonic_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        valkyrie_.reset(true);  valkyrie_.reset(false);
        if (ideDisk_) {
            // RESET- with the system's reset, as on the powerbook 150
            ideDisk_->setResetLine(true);
            ideDisk_->setResetLine(false);
        }
        asc_.reset();
    }

    void powerOn() {
        resetDevices();
        // the centris's power-up map
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        // cuda holds reset and keeps the supply on, as the lc 550
        cpu_.holdInReset(true);
        fpu_.reset();
        cuda_.reset();
        cuda_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kEgretClock));
        keyboardReadyAt_ = machine_.scheduler().now() +
                           Tick(machine_.clock().masterRate() / 1000u * kBatteryBeforeKeyMs);
    }
    // cuda runs on the battery; a key pressed before its cold start waits
    static constexpr unsigned kBatteryBeforeKeyMs = 500;

    // what the battery kept goes into cuda's ram at first reset release
    // the clock as the controller keeps it now, where restoreBattery puts it
    uint32_t batterySeconds() {
        if (hasPendingSeconds_) return pendingSeconds_;
        uint32_t s = 0;
        for (unsigned i = 0; i < 4; ++i) s = (s << 8) | cuda_.peek(uint16_t(0xAB + i));
        return s;
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) {
        pendingSeconds_ = seconds;
        hasPendingSeconds_ = true;
        if (pram) pendingPram_.assign(pram, pram + 256);
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kIoClock);
        machine_.clock().addDomain(kEgretClock);
        machine_.clock().addDomain(rate::kScc);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        // the centris's i/o-bus cost, primetime in the iosb's place
        const unsigned ioWaits = unsigned((uint64_t(kCpuClock) * 500u + 999'999'999u) /
                                          1'000'000'000u) - 2u;
        machine_.setWaitStates([this, ioWaits](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            if ((a & 0xFC000000u) != MacintoshCentris::kBlockIo) return 0u;
            const Address select = a & kIoRepeat;
            if (select == kMemcBase || select == kSonicBase) return 0u;
            if (select == kSccBase)
                return ioWaits + sccRecovery_.holdOff(machine_, kCpuClock, ioWaits + 2u);
            return ioWaits;
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        d.leaveOverlayOnAccessWithin(0x40000000, 0x4FFFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (power-up map)";
        overlayRom.significant = 0xC0000000;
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

        DecodeRule ram;
        ram.name = "RAM (MEMCjr)";
        ram.significant = 0xC0000000;
        ram.match = 0;
        ram.select = 0x3FFFFFFF;
        ram.modes = MapMode::Normal;
        ram.device = &ramDecode_;
        d.addRule(ram);

        DecodeRule cpuIdRule;
        cpuIdRule.name = "CPU ID";
        cpuIdRule.significant = 0xFFFFFFFCu;
        cpuIdRule.match = kCpuIdRegister;
        cpuIdRule.select = 0x3;
        cpuIdRule.modes = MapMode::Any;
        cpuIdRule.device = &cpuId_;
        d.addRule(cpuIdRule);

        // the display ram, 1 MB repeating through $F9000000-$F9800000
        DecodeRule vramRule;
        vramRule.name = "display RAM (Valkyrie)";
        vramRule.significant = 0xFF800000;
        vramRule.match = kFrameBufferBase;
        vramRule.select = static_cast<Address>(vram_.size() - 1);
        vramRule.modes = MapMode::Any;
        vramRule.device = &vram_;
        d.addRule(vramRule);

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
                      Termination how, unsigned portBytes) {
            DecodeRule r;
            r.name = name;
            r.significant = kIoRepeat;
            r.match = base;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = portBytes;
            d.addRule(r);
        };
        {
            // the modem space is the upper half of the prom's 8 KB; its rule first
            DecodeRule slot;
            slot.name = "Communication slot (empty)";
            slot.significant = kIoRepeat | 0x1000u;
            slot.match = kCommSlotBase;
            slot.select = 0x0FFF;
            slot.modes = MapMode::Any;
            slot.device = &commSlot_;
            slot.termination = Termination::Dtack;
            slot.portBytes = 1;
            d.addRule(slot);
        }
        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa, 1);
        // the lc 580's push buttons (Technical Information); decoded only there
        if (board_ == Board::Lc580)
            io("VIA2 (push buttons)", kVia2Base, &pushButtonVia2_, PushButtonVia2::kDecodeSelect,
               Termination::Vpa, 1);
        else
            io("VIA2", kVia2Base, &via2_, 0x1E00, Termination::Vpa, 1);
        io("Ethernet address PROM", kEthernetRomBase, &ethernetRomPart_, 0x1F, Termination::Dtack, 1);
        io("Sonic (DP83932)", kSonicBase, &sonicPart_, Sonic::kBlockBytes - 1u, Termination::Dtack, 4);
        io("SCC", kSccBase, &scc_, 0x0007, Termination::Dtack, 1);
        io("MEMCjr", kMemcBase, &memcjr_, LatchedRegisters::kBlockBytes - 1u, Termination::Dtack, 4);
        io("PrimeTime", kIosbBase, &primeTime_, LatchedRegisters::kBlockBytes - 1u, Termination::Dtack, 4);
        {
            DecodeRule dack;
            dack.name = "SCSI DMA (53C96 DACK)";
            dack.significant = kIoRepeat | kScsiDack;
            dack.match = kScsiBase | kScsiDack;
            dack.select = 0;
            dack.modes = MapMode::Any;
            dack.device = &scsiDma_;
            dack.termination = Termination::Dtack;
            dack.portBytes = 2;
            d.addRule(dack);
        }
        io("SCSI (53C96)", kScsiBase, &scsi_, 0x00F0, Termination::Dtack, 1);
        io("Sound (PrimeTime)", kSoundBase, &asc_, 0x1FFF, Termination::Dtack, 1);
        io("SWIM II (PrimeTime II)", kSwimBase, &swim_, 0x1E00, Termination::Dtack, 1);
        io("Valkyrie", kValkyrieBase, &valkyrie_, 0x1FFF, Termination::Dtack, 1);
        io("Valkyrie CLUT", kValkyrieClutBase, &valkyrie_.clut(), 0x1FFF, Termination::Dtack, 1);
        io("IDE (F108)", kIdeBase, &ide_, 0x1FFF, Termination::Dtack, 4);
        // primetime's sound as the iosb's batman (DN ch. 2)
        AppleSoundChip::Variant batman;
        batman.version = kBatmanVersion;
        batman.fifoLevelBits = true;
        batman.secondFifoLevelBits = true;
        batman.soundInput = true;
        batman.recordRateBitInverted = true;
        // both channels to the speaker (the rom's SoundStereoMixing)
        batman.speakerMixesChannels = true;
        asc_.setVariant(batman);
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        // the microphone reaches the converter only as the dfac ii's source
        asc_.setMicrophoneGate([this] { return dfac_.microphoneSelected(); });
    }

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
            put(kCudaPa4, false);  // R55 pulls it down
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
            // ADB_OUT high pulls the adb line low through Q1 (the 605's sheet 12)
            adbLine_.drive(adbDriver_, !(out(kCudaAdbOut) && high(kCudaAdbOut)));
            pfwLine_.driveTristate(pfwDriver_, high(kCudaShutdownEnable), out(kCudaShutdownEnable));
            break;
        case 1:
            treqLine_.driveTristate(treqDriver_, high(kCudaTreq), out(kCudaTreq));
            shiftClockLine_.driveTristate(shiftClockDriver_, high(kCudaViaClock), out(kCudaViaClock));
            shiftDataLine_.driveTristate(shiftDataDriver_, high(kCudaViaData), out(kCudaViaData));
            iicDataLine_.driveTristate(iicDataDriver_, high(kCudaIicData), out(kCudaIicData));
            iicClockLine_.driveTristate(iicClockDriver_, high(kCudaIicClock), out(kCudaIicClock));
            break;
        case 2:
            resetLine_.driveTristate(resetDriver_, high(kCudaReset), out(kCudaReset));
            break;
        }
    }

    void applyBattery() {
        if (hasPendingSeconds_) {
            for (unsigned i = 0; i < 4; ++i)
                cuda_.poke(uint16_t(0xAB + i), uint8_t(pendingSeconds_ >> (24 - 8 * i)));
            hasPendingSeconds_ = false;
        }
        for (size_t i = 0; i < pendingPram_.size(); ++i)
            cuda_.setParameterRam(unsigned(i), pendingPram_[i]);
        pendingPram_.clear();
    }

    void configureWiring() {
        Egret::Pins pins;
        pins.portLevel = [this](unsigned port) { return cudaPortLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            cudaDriven(port, driven, level);
        };
        cuda_.setPins(pins);
        // a pin cuda reads changing first rewinds its run-ahead (the supply: its power sense)
        supply_.observe([this](bool) { cuda_.inputChanged(); });
        for (Signal* line : {&adbLine_, &pfwLine_, &keyboardPowerLine_, &byteAckLine_, &tipLine_,
                             &shiftClockLine_, &shiftDataLine_, &iicDataLine_, &iicClockLine_, &resetLine_})
            line->observe([this](bool) { cuda_.inputChanged(); });
        cuda_.setRunAhead(true);
        // the adb wire is the chip's alone: its traffic is quiet
        cuda_.setUnseenBits(0, uint8_t(1u << kCudaAdbIn | 1u << kCudaAdbOut));
        adbWire_.setQuiet(true);
        adbDriver_ = adbLine_.addDriver();
        adbLine_.drive(adbDriver_, true);
        treqDriver_ = treqLine_.addDriver();
        shiftClockDriver_ = shiftClockLine_.addDriver();
        shiftDataDriver_ = shiftDataLine_.addDriver();
        resetDriver_ = resetLine_.addDriver();
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);
        pfwDriver_ = pfwLine_.addDriver();
        pfwLine_.driveTristate(pfwDriver_, true, false);
        // the pull-up is on main +5 V: high only with the supply on
        pfwLine_.setIdleLevel(supply_.on());
        supply_.observe([this](bool on) { pfwLine_.setIdleLevel(on); });
        supply_.attachPowerFailWarning(pfwLine_);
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

        via1_.attachPortA(kTestFixture, testFixtureLine_);
        // PA1, PA2, PA4, PA6: inside primetime, unused by the rom; released high
        for (unsigned bit : {1u, 2u, 4u, 6u}) via1_.attachPortA(bit, idLinesReleased_);
        via1_.attachPortA(kHeadSel, headSelLine_);
        via1_.attachPortA(kSccWReq, sccWReqLine_);
        via1_.attachPortB(kTreq, treqLine_);
        via1_.attachPortB(kByteAck, byteAckLine_);
        via1_.attachPortB(kTip, tipLine_);
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
        swim_.attachSelect(headSelLine_);
        internalDrive_.setSelfRegulating(true);
        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.setWordDma(true);
        sonic_.fitTransceiver(true);
        sonic_.attachClock(machine_.scheduler(), machine_.clock());
        sonic_.attachMemory(
            [this](uint32_t a, unsigned bytes) { return uint32_t(machine_.read(a, bytes)); },
            [this](uint32_t a, unsigned bytes, uint32_t v) { machine_.write(a, bytes, v); });
        // no ethernet on these boards (DN table 1-1)
        sonicPart_.fit(false);
        ethernetRomPart_.fit(false);
        valkyrie_.attachClock(machine_.scheduler(), machine_.clock());
        valkyrie_.connectMonitor(happymac::kMonitor13InchRgb);
        // VIA2 as the centris's: ethernet, slot $E, video, sound, scsi
        via2_.attachPortA(0, ethernetIrqLine_);
        for (unsigned bit = 1; bit <= 3; ++bit) via2_.attachPortA(bit, slotLinesReleased_);
        // INTRQ released until a drive drives it
        ideIrqLine_.drive(ideIrqDriver_, true);
        via2_.attachPortA(4, ideIrqLine_);
        via2_.attachPortA(5, slotEIrqLine_);
        via2_.attachPortA(6, videoIrqLine_);
        for (Signal* s : {&ethernetIrqLine_, &ideIrqLine_, &slotEIrqLine_, &videoIrqLine_})
            s->observe([this](bool) { updateSlotOr(); });
        via2_.attachCa1(slotInterruptOr_);
        slotInterruptOrDriver_ = slotInterruptOr_.addDriver();
        updateSlotOr();
        valkyrie_.attachInterrupt(videoIrqLine_);
        ide_.video = &videoIrqLine_;
        sonic_.attachInterrupt(ethernetIrqLine_);
        via2_.attachPortB(7, verticalBlankLine_);
        via1_.attachCa1(verticalBlankLine_);
        via2_.attachCb1(ascInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        via2_.attachCb2(scsiInterruptLine_);
        scsi_.attachInterrupt(scsiInterruptLine_, true);
        // DREQ on VIA2 CA2, active high, as the 605's
        via2_.attachCa2(scsiRequestLine_);
        scsi_.attachDmaRequest(scsiRequestLine_, false);
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateSlotOr() {
        const bool any = !ethernetIrqLine_.level() || !ideIrqLine_.level() ||
                         !slotEIrqLine_.level() || !videoIrqLine_.level();
        slotInterruptOr_.drive(slotInterruptOrDriver_, !any);
    }

    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (via2_.interruptRequest().level() || pushButtonVia2_.requesting()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

    static std::vector<uint8_t> ethernetRomImage(const std::array<uint8_t, 6>& station = {0x08, 0x00, 0x07, 0x00, 0x00, 0x01}) {
        auto reverse = [](uint8_t b) {
            uint8_t r = 0;
            for (unsigned i = 0; i < 8; ++i) r = uint8_t((r << 1) | ((b >> i) & 1u));
            return r;
        };
        std::vector<uint8_t> image(32, 0xFF);
        uint8_t sum = 0;
        for (unsigned i = 0; i < 6; ++i) sum ^= (image[i] = reverse(station[i]));
        image[6] = 0x00;
        image[7] = uint8_t(0xFF ^ sum);
        return image;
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

    // the banks, as the 605's: bank 0 on the board, the simm on banks 1 and 2
    // the lc 580's second socket, one side, is bank 3 (its Service Source)
    static constexpr size_t kMb = 1024u * 1024u;
    static constexpr size_t kOneBankSimms[] = {1 * kMb, 4 * kMb, 16 * kMb};
    static constexpr size_t kAnySimms[] = {1 * kMb, 2 * kMb, 4 * kMb, 8 * kMb, 16 * kMb, 32 * kMb};
    static bool anySimm(size_t bytes) {
        if (bytes == 0) return true;
        for (size_t s : kAnySimms) if (s == bytes) return true;
        return false;
    }
    // the two sockets' simms beyond 4 MB, the first filled first
    static std::pair<size_t, size_t> lc580Sockets(size_t simmBytes) {
        if (anySimm(simmBytes)) return {simmBytes, 0};
        for (size_t i = std::size(kOneBankSimms); i-- > 0;) {
            const size_t second = kOneBankSimms[i];
            if (second <= simmBytes && anySimm(simmBytes - second))
                return {simmBytes - second, second};
        }
        return {simmBytes, 0};
    }
    void fitRam(size_t total) {
        banks_[0] = std::make_unique<Ram>("RAM bank 0 (logic board)", kSolderedRam);
        size_t simm = total > kSolderedRam ? total - kSolderedRam : 0;
        if (board_ == Board::Lc580) {
            const auto [first, second] = lc580Sockets(simm);
            simm = first;
            if (second) banks_[3] = std::make_unique<Ram>("RAM bank 3 (second SIMM)", second);
        }
        if (simm == 0) return;
        const size_t mb = 1024u * 1024u;
        const bool twoSided = simm == 2 * mb || simm == 8 * mb || simm == 32 * mb;
        const size_t side = twoSided ? simm / 2 : simm;
        banks_[1] = std::make_unique<Ram>("RAM bank 1 (SIMM)", side);
        if (twoSided) banks_[2] = std::make_unique<Ram>("RAM bank 2 (SIMM, second side)", side);
    }

    // memcjr's ram decode (derived from the rom): five base registers, $2C the top
    static constexpr unsigned kBanks = 5;
    static constexpr unsigned kBankRegister = 0x04;
    static constexpr unsigned kTopRegister = 0x2C;
    static constexpr unsigned kUnitField = 0x3FF;
    static constexpr size_t kBankUnit = 1024u * 1024u;
    static constexpr unsigned kRamUnits = 1024;  // $00000000-$3FFFFFFF
    void rebuildRamMap() {
        std::array<unsigned, kBanks> base{};
        for (unsigned n = 0; n < kBanks; ++n)
            base[n] = memcjr_.registerAt(kBankRegister + 4u * n) & kUnitField;
        const unsigned top = (memcjr_.registerAt(kTopRegister) & kUnitField) + 1u;
        unitBank_.fill(-1);
        for (unsigned n = 0; n < kBanks; ++n) {
            if (!banks_[n]) continue;
            unsigned end = top;
            for (unsigned m = 0; m < kBanks; ++m)
                if (base[m] > base[n] && base[m] < end) end = base[m];
            for (unsigned u = base[n]; u < end && u < kRamUnits; ++u) {
                if (unitBank_[u] >= 0) continue;
                unitBank_[u] = int8_t(n);
                unitOffset_[u] = size_t(u - base[n]) * kBankUnit % banks_[n]->size();
            }
        }
    }
    struct RamDecode : Device {
        MacintoshQuadra630Family& mac;
        std::string name_ = "RAM (MEMCjr)";
        explicit RamDecode(MacintoshQuadra630Family& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            const unsigned unit = unsigned(a / kBankUnit);
            const int bank = mac.unitBank_[unit];
            if (bank < 0) { mac.emptyBank_.access(c, 0); return; }
            Ram& r = *mac.banks_[unsigned(bank)];
            r.access(c, (mac.unitOffset_[unit] + a % kBankUnit) % r.size());
        }
    };

    const Board board_;
    RomImage rom_;
    Ram vram_;
    Machine machine_;
    std::array<std::unique_ptr<Ram>, kBanks> banks_;
    std::array<int8_t, kRamUnits> unitBank_{};
    std::array<size_t, kRamUnits> unitOffset_{};
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    CpuIdRegister cpuId_;
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Via via2_{"VIA2", machine_, kViaClock, 9};
    // the lc 580's push buttons; decoded only on that board
    PushButtonVia2 pushButtonVia2_{via2_, [this] { updateInterruptLines(); }};
    LatchedRegisters memcjr_{"MEMCjr"};
    LatchedRegisters primeTime_{"PrimeTime"};
    Sonic sonic_{"Sonic"};
    Rom ethernetRom_{"Ethernet address PROM", ethernetRomImage()};
    OptionalPart sonicPart_{"Sonic (DP83932)", sonic_};
    OptionalPart ethernetRomPart_{"Ethernet address PROM", ethernetRom_};
    DsackResponder emptyBank_{"RAM (no bank)"};
    RamDecode ramDecode_{*this};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive noDrive_{"no drive", false, false, false};
    Swim swim_{"SWIM II", machine_, 9u, internalDrive_, noDrive_, Swim::Generation::Swim2};
    ScsiBus scsiBus_;
    Ncr53c96 scsi_{"SCSI", scsiBus_, kCpuClock, 4};
    struct ScsiDmaPort : Device {
        Ncr53c96& chip;
        std::string name_ = "SCSI DMA";
        explicit ScsiDmaPort(Ncr53c96& c) : chip(c) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (chip.dmaAwaitingTarget()) return;
            const bool word = c.size >= 2;
            if (c.kind == AccessKind::Write) {
                if (word) chip.dmaWriteWord(uint16_t(c.data));
                else chip.dmaWrite(uint8_t(c.data));
                c.termination = Termination::Dtack;
                return;
            }
            c.completeRead(static_cast<BusData>(word ? chip.dmaReadWord() : chip.dmaRead()));
        }
    } scsiDma_{scsi_};
    Scc scc_{"SCC", 1u};
    SccRecovery sccRecovery_;
    AppleSoundChip asc_{"ASC"};
    Valkyrie valkyrie_{"Valkyrie"};
    // valkyrie's dot clock at iic $28: kept, not named by any source
    static constexpr uint8_t kValkyrieClockIicAddress = 0x28;

    // an empty communication slot, as the rom's modem probe finds it
    EmptyCommSlot commSlot_;

    // f108's ide interface (derived from the rom's ata manager)
    // register N at base + N x 4; status at +$101; INTRQ on slot $D
    struct IdeInterface : Device {
        // A5 chooses the control block, as on the powerbook 150
        static constexpr Address kControlBlock = 0x20;
        static constexpr Address kRegisterSpan = 0x40;
        static constexpr Address kInterruptStatus = 0x101;
        static constexpr uint8_t kInterruptBit = 0x20;
        // +$101 is f108's slot interrupt status (derived from the rom)
        // bit 6 slot $F (video), 5-4 slots $D and $C, 3-2 $B and $A
        static constexpr uint8_t kVideoBit = 0x40;
        std::string name_ = "IDE (F108)";
        AtaDisk* drive = nullptr;
        bool interruptAsserted = false;
        // valkyrie's interrupt, active low
        const Signal* video = nullptr;
        // f108's own +$40-$7F: kept as written, not derived
        std::array<uint8_t, 0x40> interfaceRegs{};
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            a &= 0x1FFu;
            if (a == kInterruptStatus || a == kInterruptStatus - 1u) {
                if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
                const uint8_t v = uint8_t((interruptAsserted ? kInterruptBit : 0u) |
                                          (video && !video->level() ? kVideoBit : 0u));
                c.completeRead(BusData(a == kInterruptStatus ? v : 0u) << (8u * (c.size - 1u)));
                return;
            }
            if (a >= kRegisterSpan) {
                if (a >= 2u * kRegisterSpan) {
                    char text[80];
                    std::snprintf(text, sizeof text, "IDE access at +$%03X not decoded", unsigned(a));
                    Log::info("ide", text);
                }
                uint8_t& r = interfaceRegs[a & (kRegisterSpan - 1u)];
                if (c.kind == AccessKind::Write) { r = uint8_t(c.data >> (8u * (c.size - 1u))); c.completeWrite(); return; }
                c.completeRead(BusData(r) << (8u * (c.size - 1u)));
                return;
            }
            const bool control = (a & kControlBlock) != 0;
            const unsigned da = (a >> 2) & 7u;
            const bool dataPort = !control && da == AtaDisk::kData;
            // data lanes crossed, 8-bit registers on DD7-0, as the powerbook 150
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
    } ide_;
    std::unique_ptr<AtaDisk> ideDisk_;
    mutable std::vector<uint32_t> resolved_;
    mutable std::array<uint8_t, 256u * 3u> palette_{};
    Egret cuda_;
    Signal& iicDataLine_ = machine_.addSignal("IIC_Data", Combine::WiredAnd, true);
    int iicDataDriver_ = iicDataLine_.addDriver();
    Signal& iicClockLine_ = machine_.addSignal("IIC_Clk", Combine::WiredAnd, true);
    int iicClockDriver_ = iicClockLine_.addDriver();
    // the dfac ii at the color classic's address
    static constexpr uint8_t kDfacIicAddress = 0x6F;
    Dfac2 dfac_{iicDataLine_, iicClockLine_, kDfacIicAddress};
    ValkyrieClock videoClock_{iicDataLine_, iicClockLine_, kValkyrieClockIicAddress};
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    int adbDriver_ = 0;
    AdbWire adbWire_{machine_, adbLine_};
    Signal& treqLine_ = machine_.addSignal("TREQ*", Combine::WiredAnd, true);
    int treqDriver_ = 0;
    Signal& byteAckLine_ = machine_.addSignal("BYTEACK*", Combine::Exclusive, true);
    Signal& tipLine_ = machine_.addSignal("TIP*", Combine::Exclusive, true);
    Signal& shiftClockLine_ = machine_.addSignal("VIA_CLK", Combine::WiredAnd, true);
    int shiftClockDriver_ = 0;
    Signal& shiftDataLine_ = machine_.addSignal("VIA_DATA", Combine::WiredAnd, true);
    int shiftDataDriver_ = 0;
    Signal& resetLine_ = machine_.addSignal("Reset*", Combine::WiredAnd, true);
    int resetDriver_ = 0;
    Signal& keyboardPowerLine_ = machine_.addSignal("PwrOn*", Combine::WiredAnd, true);
    int keyboardPowerDriver_ = 0;
    Tick keyboardReadyAt_ = 0;  // when cuda's cold start is done
    Tick lastKeyAt_ = 0;
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::WiredAnd, true);
    Signal& idLinesReleased_ = machine_.addSignal("VIA1 PA1/2/4/6 (released)", Combine::WiredAnd, true);
    Signal& headSelLine_ = machine_.addSignal("HeadSel", Combine::Exclusive);
    Signal& sccWReqLine_ = machine_.addSignal("SCCWReq*", Combine::WiredAnd, true);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& ethernetIrqLine_ = machine_.addSignal("Ethernet_IRQ*", Combine::WiredAnd, true);
    Signal& videoIrqLine_ = machine_.addSignal("Video_IRQ*", Combine::WiredAnd, true);
    Signal& slotLinesReleased_ = machine_.addSignal("VIA2 PA1-PA3 (released)", Combine::WiredAnd, true);
    Signal& slotEIrqLine_ = machine_.addSignal("SLOTE_IRQ*", Combine::WiredAnd, true);
    Signal& slotInterruptOr_ = machine_.addSignal("slot interrupt", Combine::WiredAnd, true);
    int slotInterruptOrDriver_ = 0;
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    Signal& ascInterruptLine_ = machine_.addSignal("SND IRQ*", Combine::WiredAnd, true);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI_IRQ*", Combine::WiredAnd, true);
    Signal& scsiRequestLine_ = machine_.addSignal("SCSI_DReq", Combine::Exclusive, false);
    // cuda's PA0, SHUTDOWN_ENABLE: the supply stays on while high
    Signal& pfwLine_ = machine_.addSignal("SHUTDOWN_ENABLE", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    // the ide drive's INTRQ on slot $D's line
    Signal& ideIrqLine_ = machine_.addSignal("IDE INTRQ (slot $D)", Combine::WiredAnd, true);
    int ideIrqDriver_ = ideIrqLine_.addDriver();
    PowerSupply supply_{machine_, false};
    Mc68881 fpu_;
    M68000 cpu_;
};

// the lc 630 (also the performa 630, DN ch. 1)
class MacintoshLC630 : public MacintoshQuadra630Family {
public:
    MacintoshLC630(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                   std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra630Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                   Board::Lc630) {}
};

// the lc 580 (april 1995): no developer note; its rom and service source
// the built-in display has the 13-inch rgb's timing; no external video
class MacintoshLC580 : public MacintoshQuadra630Family {
public:
    MacintoshLC580(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                   std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra630Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                   Board::Lc580) {}

    // the four push buttons: volume down, up, intensity down, up
    static constexpr std::array<const char*, 4> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Intensity Down", "Intensity Up"};
    void frontPanelButton(unsigned button, bool down) { pressPushButton(button, down); }
};

// the quadra 630
class MacintoshQuadra630 : public MacintoshQuadra630Family {
public:
    MacintoshQuadra630(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                       std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra630Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                   Board::Quadra630) {}
};

}  // namespace happymac
