// macintosh_quadra700.hpp - the quadra 700, 900 and 950
// references: Macintosh Quadra 700 Developer Note ("DN"); Quadra 900 and Quadra 950 Developer Notes; schematic 050-8020; Service Technical Procedures (072-0228); Guide to the Macintosh Family Hardware 2e; the ROMs 420DBFF3, 3DC27823

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/dafb.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/controllers/iop.hpp"
#include "happymac/devices/controllers/mcu.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/network/sonic.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/sound/dfac.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {

// a 25 MHz MC68040 on the system bus with the mcu, yancc, dafb, 53C96 (DN ch. 1)
// the i/o bus as the iifx's: enhanced asc, sonic, two vias, swim, scc
class MacintoshQuadra700 {
public:
    // the quadra 900 shares the rom: iops for the scc and swim, a second 53C96
    // the 950: the 900's board at 33 MHz, its own rom (its DN)
    enum class Board { Quadra700, Quadra900, Quadra950 };
    Board board() const { return board_; }
    // the 900's board: the 900 itself or the 950
    bool isQuadra900Board() const { return board_ != Board::Quadra700; }
    bool isQuadra950() const { return board_ == Board::Quadra950; }
    // the processor's and system bus's clock
    Hertz cpuClock() const { return cpuClock_; }
    // --- the physical map (DN figure 1-2) ---
    static constexpr Address kBankA = 0x00000000;
    static constexpr Address kBankB = 0x04000000;
    // two banks in fixed 64 MB spaces, as the rom's ram table sizes them
    static constexpr Address kBankSelect = 0xFC000000;
    // 128 MB of ram space below the rom block
    static constexpr Address kRamSpace = 0x07FFFFFF;
    static constexpr Address kBankSpace = 0x04000000;
    static constexpr Address kRamSpace900 = 0x0FFFFFFF;
    // a quadra 900 bank: four 1 MB or 4 MB simms
    static constexpr size_t kBank4 = 4u * 1024u * 1024u;
    static constexpr size_t kBank16 = 16u * 1024u * 1024u;
    // banks for a total: 16 MB banks first, then 4 MB, at most four
    static std::array<size_t, 4> banks900For(size_t total) {
        for (size_t big = 5; big-- > 0;) {
            if (big * kBank16 > total) continue;
            const size_t rest = total - big * kBank16;
            if (rest % kBank4 == 0 && big + rest / kBank4 <= 4) {
                std::array<size_t, 4> sizes{};
                for (size_t i = 0; i < 4; ++i)
                    sizes[i] = i < big ? kBank16 : i < big + rest / kBank4 ? kBank4 : 0;
                return sizes;
            }
        }
        return {total, 0, 0, 0};
    }
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;

    // i/o selects: figure 1-2 and the rom's base table for decoder type 8
    static constexpr Address kVia1Base = 0x50000000;
    static constexpr Address kVia2Base = 0x50002000;
    static constexpr Address kEthernetRomBase = 0x50008000;
    // the ethernet address prom, 32 x 8 (sheet 31); each byte bit-reversed
    static constexpr size_t kEthernetRomBytes = 32;
    // the station address until one is given: apple's block, serial 1
    static constexpr std::array<uint8_t, 6> kStationAddress = {0x08, 0x00, 0x07, 0x00, 0x00, 0x01};
    static std::vector<uint8_t> ethernetRomImage(const std::array<uint8_t, 6>& station) {
        auto reverse = [](uint8_t b) {
            uint8_t r = 0;
            for (unsigned i = 0; i < 8; ++i) r = uint8_t((r << 1) | ((b >> i) & 1u));
            return r;
        };
        // unread bytes are a choice; byte 7 makes the xor $FF
        std::vector<uint8_t> image(kEthernetRomBytes, 0xFF);
        uint8_t sum = 0;
        for (unsigned i = 0; i < 6; ++i) sum ^= (image[i] = reverse(station[i]));
        image[6] = 0x00;
        image[7] = uint8_t(0xFF ^ sum);
        return image;
    }
    static constexpr Address kSonicBase = 0x5000A000;
    static constexpr Address kSccBase = 0x5000C000;
    static constexpr Address kMcuBase = 0x5000E000;
    static constexpr Address kScsiBase = 0x5000F000;
    // scsi, $5000F000-$5000F400, in the repeated images (figure 1-2)
    static constexpr Address kScsiSelect = 0xFC03FC00;
    static constexpr Address kScsiDack = 0x100;
    // the quadra 900's second 53C96
    static constexpr Address kScsi1Offset = 0x400;
    static constexpr Address kAscBase = 0x50014000;
    static constexpr Address kSwimBase = 0x5001E000;
    static constexpr Address kYanccBase = 0x50028000;
    // dafb and its vram take slot $9's addresses (DN)
    static constexpr Address kVramBase = 0xF9000000;
    static constexpr Address kDafbBase = 0xF9800000;
    // 512 KB of vram as fitted (DN)
    static constexpr size_t kVramBytes = 512u * 1024u;
    // 1, 2 or 4 vram banks of 512 KB, consecutive from $F9000000 (DN table 1-1)
    static constexpr size_t kVramBankBytes = 512u * 1024u;
    static constexpr size_t kVramSizes[] = {512u * 1024u, 1024u * 1024u, 2048u * 1024u};
    // the i/o block repeats to $54000000 (figure 1-2)
    static constexpr Address kIoRepeat = 0xFC03E000;

    // 25 MHz (DN)
    static constexpr Hertz kCpuClock = 25'000'000;
    // the 950's 33.333 MHz, taken as written (its DN)
    static constexpr Hertz kCpuClock950 = 33'333'000;
    // the i/o bus at 15.6672 MHz; the vias at 783.36 kHz (DN; GMFH ch. 4)
    static constexpr Hertz kIoClock = 15'667'200;
    // the 950's i/o bus at 24.28416 MHz; the vias keep 783.36 kHz (its DN)
    static constexpr Hertz kIoClock950 = 24'284'160;
    static constexpr Hertz kViaClock = kIoClock / 20;
    static_assert(kIoClock950 / 31 == kViaClock && kIoClock950 % 31 == 0);
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB soldered in the first bank (DN)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;

    // VIA1 port A: the cpu id lines, mask $56; this machine $40
    enum Via1PortA : unsigned {
        kTestFixture = 0,
        kCpuId0 = 1, kCpuId1 = 2, kSync = 3, kCpuId2 = 4, kHeadSel = 5,
        kCpuId3 = 6, kSccWReq = 7,
    };
    // VIA2 port A: the pseudo-slot interrupts (DN table 2-6)
    enum Via2PortA : unsigned {
        kVia2Ethernet = 0, kVia2SlotD = 4, kVia2SlotE = 5, kVia2Video = 6,
    };
    // the monitors dafb drives, from the built-in video's sresources
    // the 12-inch rgb is left out until its 1-bit mode is understood
    static constexpr auto& kMonitors = kQuadra700Monitors;
    // connect a monitor before power-on; none leaves sense code 7
    void connectMonitor(const Monitor& m) { dafb_.connectMonitor(m); }
    // fit nubus cards before power-on: $D-$E, or $A-$E on the 900 (DN ch. 2)
    // a /NMRQ into VIA2 port A; an empty slot ends in the relayer's bus error
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        const unsigned first = isQuadra900Board() ? 0xAu : 0xDu;
        const unsigned count = isQuadra900Board() ? 5u : 2u;
        cards_.fit(machine_, fits, first, count,
                   [this, first](unsigned i) -> Signal& { return slotIrqLine(first + i); });
    }
    NuBusCardSet& slotCards() { return cards_; }
    // batman's version for the chime's exact compare
    static constexpr uint8_t kBatmanVersion = 0xB0;
    enum Via1PortB : unsigned {
        kRtcData = 0, kRtcClk = 1, kRtcEnb = 2, kFdbInt = 3, kFdbSt0 = 4,
        kFdbSt1 = 5,
    };

    explicit MacintoshQuadra700(RomImage rom, size_t ramBytes = kSolderedRam,
                                size_t vramBytes = kVramBytes,
                                Board board = Board::Quadra700,
                                std::vector<uint8_t> cabooseFirmware = {})
        : board_(board),
          cpuClock_(board == Board::Quadra950 ? kCpuClock950 : kCpuClock),
          caboose_(std::move(cabooseFirmware)),
          rom_(std::move(rom)),
          vram_("VRAM", vramBytes),
          // the relayer's watchdog: an unanswered select is a bus error (DN)
          machine_(board == Board::Quadra950   ? "Macintosh Quadra 950"
                   : board == Board::Quadra900 ? "Macintosh Quadra 900"
                                               : "Macintosh Quadra 700",
                   AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          fpu_(Mc68881::Variant::Mc68040),
          cpu_(machine_, M68000::Model::Mc68040) {
        cpu_.attachFloatingPoint(fpu_);
        if (board != Board::Quadra700) {
            // no soldered ram on the 900: banks of four simms, 4 or 16 MB (its DN; STP)
            const char* names[] = {"RAM bank A (SIMMs)", "RAM bank B (SIMMs)",
                                   "RAM bank C (SIMMs)", "RAM bank D (SIMMs)"};
            const auto sizes = banks900For(ramBytes);
            for (unsigned i = 0; i < 4; ++i)
                if (sizes[i]) banks900_[i] = std::make_unique<Ram>(names[i], sizes[i]);
            bankA_ = std::move(banks900_[0]);
        } else {
            bankA_ = std::make_unique<Ram>("RAM bank A (soldered)", kSolderedRam);
            if (ramBytes > kSolderedRam)
                bankB_ = std::make_unique<Ram>("RAM bank B (SIMMs)", ramBytes - kSolderedRam);
        }
        configureClocks();
        configureWaitStates();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(isQuadra950()        ? MachineKind::MacintoshQuadra950
                          : isQuadra900Board() ? MachineKind::MacintoshQuadra900
                                               : MachineKind::MacintoshQuadra700);
    }
    Machine& machine() { return machine_; }
    // bank A, the soldered 4 MB
    Ram& ram() { return *bankA_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    AdbTransceiver& adb() { return adb_; }
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    const AdbMouse& adbMouse() const { return adbMouse_; }

    // what dafb is scanning out; null while its timing is held in reset
    const uint8_t* screenPixels() const {
        if (dafb_.width() == 0 || (dafb_.registerAt(Dafb::kReset) & 1u)) return nullptr;
        // a direct, interlaced or convolved scan is resolved to 0xFFRRGGBB
        if (resolvesFrame()) {
            resolved_ = dafb_.frame(vram_.data(), vram_.size());
            for (uint32_t& p : resolved_) p = dafb_.monitor().shown(p) | 0xFF000000u;
            return resolved_.empty() ? nullptr : reinterpret_cast<const uint8_t*>(resolved_.data());
        }
        const size_t base = dafb_.frameOffset();
        return base < vram_.size() ? vram_.data() + base : nullptr;
    }
    unsigned screenWidth() const { return dafb_.width(); }
    unsigned screenHeight() const { return dafb_.height(); }
    unsigned rowBytes() const {
        if (resolvesFrame()) return dafb_.width() * 4u;
        return (dafb_.registerAt(Dafb::kRowWords) & 0xFFFu) * 4u;
    }
    unsigned bitsPerPixel() const { return resolvesFrame() ? 32u : dafb_.bitsPerPixel(); }
    bool resolvesFrame() const {
        return dafb_.bitsPerPixel() == 32 || dafb_.interlaced() || dafb_.convolved();
    }
    const uint8_t* paletteForDepth() const {
        for (unsigned i = 0; i < 256; ++i) {
            // what the monitor makes of the dac's colour
            const uint32_t c = dafb_.monitor().shown(dafb_.clutEntry(i));
            palette_[i * 3 + 0] = uint8_t(c >> 16);
            palette_[i * 3 + 1] = uint8_t(c >> 8);
            palette_[i * 3 + 2] = uint8_t(c);
        }
        return palette_.data();
    }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Via& via1() { return via1_; }
    Via& via2() { return via2_; }
    Mcu& mcu() { return mcu_; }
    Ncr53c96& scsi() { return scsi_; }
    Dafb& dafb() { return dafb_; }
    Iop& swimIop() { return swimIop_; }
    Iop& sccIop() { return sccIop_; }
    // the supply: VIA2 PB2 POWEROFF*, active low (sheet 22; STP)
    bool supplyOn() const { return isQuadra900Board() ? cabooseSupply_.on() : supply_.on(); }
    Sonic& sonic() { return sonic_; }
    // this unit's station address, before power-on
    void setStationAddress(const std::array<uint8_t, 6>& station) {
        ethernetRom_.program(ethernetRomImage(station));
    }
    const Dfac& dfac() const { return dfac_; }
    const Rom& ethernetRom() const { return ethernetRom_; }
    Ram& vram() { return vram_; }
    ScsiBus& scsiBus() { return scsiBus_; }
    // the quadra 900's external scsi bus, behind the second 53C96
    ScsiBus& scsiBusExternal() { return scsiBusExternal_; }
    Ncr53c96& scsiExternal() { return scsi1_; }
    Scc& scc() { return scc_; }
    Swim& swim() { return swim_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack opens its speaker contacts; nothing reads it
    void plugHeadphones(bool plugged) { asc_.setJackPlugged(plugged); }
    RealTimeClock& clockChip() { return rtc_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    Ram& bankA() { return *bankA_; }
    Ram* bankB() { return bankB_.get(); }

    void resetDevices() {
        cards_.reset();
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        mcu_.reset(true);   mcu_.reset(false);
        sonic_.reset(true); sonic_.reset(false);
        dafb_.reset(true);  dafb_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        if (isQuadra900Board()) {
            sccIop_.reset(true);  sccIop_.reset(false);
            swimIop_.reset(true); swimIop_.reset(false);
            scsi1_.reset(true);   scsi1_.reset(false);
        }
        asc_.reset();
        adb_.reset();
    }

    void powerOn() {
        resetDevices();
        cards_.start();
        if (isQuadra900Board()) {
            // caboose provides power-on reset as egret does
            machine_.decoder().setMode(MapMode::Overlay);
            machine_.setResetOutput([this] { resetDevices(); });
            cpu_.holdInReset(true);
            fpu_.reset();
            caboose_.reset();
            runCaboose();
            return;
        }
        // the mcu maps rom at 0 until the rom space is addressed (DN)
        machine_.decoder().setMode(MapMode::Overlay);
        rtc_.start();
        adb_.start();
        machine_.setResetOutput([this] { resetDevices(); });
        fpu_.reset();
        cpu_.reset();
    }

private:
    void configureClocks() {
        machine_.clock().addDomain(cpuClock_);
        machine_.clock().addDomain(Egret::kFastHz);
        // the 950's vias keep 783.36 kHz, so its i/o clock adds no domain
        if (!isQuadra950()) machine_.clock().addDomain(kIoClock);
        machine_.clock().addDomain(rate::kScc);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(cpuClock_));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // an i/o-bus access: 0.5 us, as a via's (GMFH ch. 4)
    // apple's floppy driver bounds it from below; the same on the 950
    static constexpr unsigned kIoBusAccessNanoseconds = 500;
    static constexpr unsigned kMc68040BusClocks = 2;
    unsigned ioBusAccessClocks() const {
        return unsigned((uint64_t(cpuClock_) * kIoBusAccessNanoseconds + 999'999'999u) /
                        1'000'000'000u);
    }
    void configureWaitStates() {
        const unsigned ioWaits = ioBusAccessClocks() - kMc68040BusClocks;
        machine_.setWaitStates([this, ioWaits](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            if ((a & 0xFC000000u) != kBlockIo) return 0u;
            const Address select = a & kIoRepeat;
            if (select == kMcuBase || (select & ~kScsi1Offset) == kScsiBase) return 0u;
            // the scc's 2.2 us recovery (GMFH ch. 3, 10); the 900's is the iop's
            if (select == kSccBase && !isQuadra900Board())
                return ioWaits + sccRecovery_.holdOff(machine_, cpuClock_,
                                                      ioWaits + kMc68040BusClocks);
            return ioWaits;
        });
        // each i/o cycle's wait passes where it falls, as egret's handshake needs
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

        // the banks as the mcu places them
        DecodeRule ram;
        ram.name = "RAM (MCU)";
        // the quadra 900's four 64 MB banks (its DN ch. 1)
        const Address ramSpace = isQuadra900Board() ? kRamSpace900 : kRamSpace;
        ram.significant = ~ramSpace;
        ram.match = 0;
        ram.select = ramSpace;
        ram.modes = MapMode::Normal;
        ram.device = &ramDecode_;
        d.addRule(ram);

        DecodeRule vramRule;
        vramRule.name = "VRAM";
        vramRule.significant = 0xFF800000;
        vramRule.match = kVramBase;
        // vram repeats through the window
        vramRule.select = static_cast<Address>(vram_.size() - 1);
        vramRule.modes = MapMode::Any;
        vramRule.device = &vram_;
        d.addRule(vramRule);
        DecodeRule dafbRule;
        dafbRule.name = "DAFB";
        dafbRule.significant = ~Address(Dafb::kBlockBytes - 1u);
        dafbRule.match = kDafbBase;
        dafbRule.select = Dafb::kBlockBytes - 1u;
        dafbRule.modes = MapMode::Any;
        dafbRule.device = &dafb_;
        dafbRule.termination = Termination::Dtack;
        dafbRule.portBytes = 4;
        d.addRule(dafbRule);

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
                      Address select, Termination how) {
            DecodeRule r;
            r.name = name;
            r.significant = kIoRepeat;
            r.match = base;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            r.portBytes = 1;
            d.addRule(r);
        };
        // the mcu is on the system bus, only at $5000E000
        DecodeRule mcuRule;
        mcuRule.name = "MCU";
        mcuRule.significant = ~Address(Mcu::kBlockBytes - 1u);
        mcuRule.match = kMcuBase;
        mcuRule.select = Mcu::kBlockBytes - 1u;
        mcuRule.modes = MapMode::Any;
        mcuRule.device = &mcu_;
        mcuRule.termination = Termination::Dtack;
        mcuRule.portBytes = 4;
        d.addRule(mcuRule);

        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa);
        io("VIA2", kVia2Base, &via2_, 0x1E00, Termination::Vpa);
        if (isQuadra900Board()) {
            // the iops, as on the iifx: host registers at select + $20
            io("IOP (SCC)", kSccBase, &sccIop_, 0x1FFF, Termination::Dtack);
            io("IOP (SWIM & ADB)", kSwimBase, &swimIop_, 0x1FFF, Termination::Dtack);
        } else {
            io("SCC", kSccBase, &scc_, 0x0007, Termination::Dtack);
        }
        // the 53C96: register n at base + n x $10; DACK at base + $100
        {
            DecodeRule r;
            r.name = "SCSI (53C96)";
            r.significant = kScsiSelect;
            r.match = kScsiBase;
            r.select = 0x00F0;
            r.modes = MapMode::Any;
            r.device = &scsi_;
            r.termination = Termination::Dtack;
            r.portBytes = 1;
            // the dack window first: the register rule would claim it
            DecodeRule dack = r;
            dack.name = "SCSI DMA (53C96 DACK)";
            dack.significant = kScsiSelect | kScsiDack;
            dack.match = kScsiBase | kScsiDack;
            dack.select = 0;
            dack.device = &scsiDma_;
            // a 16-bit port: the rom's blind transfers are words
            dack.portBytes = 2;
            d.addRule(dack);
            d.addRule(r);
            if (isQuadra900Board()) {
                // the 900's second 53C96, the same spacing (its DN)
                DecodeRule r1 = r;
                r1.name = "SCSI #1 (53C96, external)";
                r1.match = kScsiBase | kScsi1Offset;
                r1.device = &scsi1_;
                DecodeRule dack1 = dack;
                dack1.name = "SCSI #1 DMA (53C96 DACK)";
                dack1.match = kScsiBase | kScsi1Offset | kScsiDack;
                dack1.device = &scsi1Dma_;
                d.addRule(dack1);
                d.addRule(r1);
            }
        }
        io("Ethernet address PROM", kEthernetRomBase, &ethernetRom_,
           kEthernetRomBytes - 1u, Termination::Dtack);
        io("Sound (ASC)", kAscBase, &asc_, 0x1FFF, Termination::Dtack);
        {
            // sonic is a 32-bit device on the i/o bus (figure 1-1)
            DecodeRule r;
            r.name = "Sonic (DP83932)";
            r.significant = kIoRepeat;
            r.match = kSonicBase;
            r.select = Sonic::kBlockBytes - 1u;
            r.modes = MapMode::Any;
            r.device = &sonic_;
            r.termination = Termination::Dtack;
            r.portBytes = 4;
            d.addRule(r);
        }
        if (!isQuadra900Board()) io("SWIM", kSwimBase, &swim_, 0x1E00, Termination::Dtack);
        // batman, the enhanced asc: version $B0, wave tables kept (DN ch. 3)
        AppleSoundChip::Variant batman;
        batman.version = kBatmanVersion;
        batman.fifoLevelBits = true;
        batman.secondFifoLevelBits = true;
        batman.soundInput = true;
        batman.recordRateBitInverted = true;
        // the jack's closed contacts sum both channels into the speaker amplifier
        // (700 schematic sheet 30, R102/R119; 900 sheet 19, R94/R296); no sense line
        batman.speakerMixesChannels = true;
        asc_.setVariant(batman);
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    void configureWiring() {
        via1_.attachPortA(kTestFixture, testFixtureLine_);
        via1_.attachPortA(kCpuId0, cpuId0Line_);
        via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kSync, syncModemLine_);
        via1_.attachPortA(kCpuId2, cpuId2Line_);
        via1_.attachPortA(kHeadSel, headSelLine_);
        via1_.attachPortA(kCpuId3, cpuId3Line_);
        via1_.attachPortA(kSccWReq, sccWReqLine_);
        if (isQuadra900Board()) {
            configureCaboose();
        } else {
            via1_.attachPortB(kRtcData, rtcDataLine_);
            via1_.attachPortB(kRtcClk, rtcClockLine_);
            via1_.attachPortB(kRtcEnb, rtcEnableLine_);
            via1_.attachPortB(kFdbInt, adbInterruptLine_);
            via1_.attachPortB(kFdbSt0, adbState0Line_);
            via1_.attachPortB(kFdbSt1, adbState1Line_);
        }
        if (!isQuadra900Board()) {
            via1_.attachCb1(adbClockLine_);
            via1_.attachCb2(adbDataLine_);
        }
        // the 60.15 Hz interrupt: VIA2 PB7, timer 1's output, to VIA1 CA1 (sheet 22)
        via2_.attachPortB(7, verticalBlankLine_);
        via1_.attachCa1(verticalBlankLine_);
        // VIA2 CB1 sound, CB2 scsi; PB2 POWEROFF*, PB5 SPEED33 (sheet 22)
        via2_.attachCb1(ascInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        via2_.attachCb2(scsiInterruptLine_);
        scsi_.attachInterrupt(scsiInterruptLine_, true);
        via2_.attachPortB(2, powerOffLine_);
        supply_.attachPowerOff(powerOffLine_);
        via2_.attachPortB(5, speed33Line_);
        // the sound configuration word: VIA2 PB3 data, PB4 clock, PB0 latch
        via2_.attachPortB(kConfigData, configDataLine_);
        via2_.attachPortB(kConfigClock, configClockLine_);
        via2_.attachPortB(kConfigLatch, configLatchLine_);
        configClockLine_.observe([this](bool level) {
            if (level) dfac_.clock(configDataLine_.level());
        });
        configLatchLine_.observe([this](bool level) {
            if (level) dfac_.latch();
        });
        via1_.attachCa2(oneSecondLine_);
        if (isQuadra900Board()) {
            // the quadra 900's adb is the swim iop's, as the iifx's
            swimIop_.attachAdb(adbLine_);
            adbWire_.addDevice(adbKeyboard_);
            adbWire_.addDevice(adbMouse_);
        } else {
            adb_.attachClock(adbClockLine_);
            adb_.attachData(adbDataLine_);
            adb_.attachState0(adbState0Line_);
            adb_.attachState1(adbState1Line_);
            adb_.attachInterrupt(adbInterruptLine_);
            adb_.addDevice(adbKeyboard_);
            adb_.addDevice(adbMouse_);
        }
        if (!isQuadra900Board()) {
            rtc_.attachEnable(rtcEnableLine_);
            rtc_.attachClock(rtcClockLine_);
            rtc_.attachData(rtcDataLine_);
            rtc_.attachOneSecond(oneSecondLine_);
        }
        if (isQuadra900Board()) {
            // the swim and scc behind their iops, as the iifx's
            swimIop_.attachDevice(&swim_);
            swimIop_.attachDmaRequest([this] { return swim_.dmaRequest(); });
            swim_.selFromHdsel(true);
            sccIop_.attachDevice(&scc_);
            sccIop_.attachDeviceInterrupt(sccInterrupt_);
            sccIop_.attachDmaChannel(0, [this] { return scc_.dmaRequest(Scc::kChannelA); }, 3, 3);
            sccIop_.attachDmaChannel(1, [this] { return scc_.dmaRequest(Scc::kChannelB); }, 2, 2);
            // the scc iop at level 4; the swim iop's request on VIA2 CA2
            sccIop_.hostInterrupt().observe([this](bool) { updateInterruptLines(); });
            // a new driver starts low: give the line the iop's level now, or
            // CA2 never sees a falling edge
            swimIopIrqDriver_ = swimIopIrqLine_.addDriver();
            swimIopIrqLine_.drive(swimIopIrqDriver_, !swimIop_.hostInterrupt().level());
            swimIop_.hostInterrupt().observe([this](bool asserted) {
                swimIopIrqLine_.drive(swimIopIrqDriver_, !asserted);
            });
            via2_.attachCa2(swimIopIrqLine_);
            scsi1_.attachInterrupt(scsiInterruptLine_, true);
            scsi1_.attachClock(machine_.scheduler(), machine_.clock());
            scsi1_.setWordDma(true);
        } else {
            swim_.attachSelect(headSelLine_);
        }
        internalDrive_.setSelfRegulating(true);
        externalDrive_.setSelfRegulating(true);
        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        scsi_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.setWordDma(true);
        dafb_.attachClock(machine_.scheduler(), machine_.clock());
        dafb_.attachScsiRequest([this] { return scsi_.dmaRequest(); });
        if (isQuadra900Board())
            dafb_.attachScsiRequestExternal([this] { return scsi1_.dmaRequest(); });
        // a 13-inch rgb on the video connector until another is connected
        dafb_.connectMonitor(happymac::kMonitor13InchRgb);
        // VIA2 port A: ethernet, slots $D and $E, video; ORed into CA1 (DN ch. 2)
        via2_.attachPortA(kVia2Ethernet, ethernetIrqLine_);
        via2_.attachPortA(kVia2SlotD, slotDIrqLine_);
        via2_.attachPortA(kVia2SlotE, slotEIrqLine_);
        via2_.attachPortA(kVia2Video, videoIrqLine_);
        // PA1-PA3 not connected: released high; the 900's slots $A-$C
        if (isQuadra900Board()) {
            via2_.attachPortA(1, slotAIrqLine_);
            via2_.attachPortA(2, slotBIrqLine_);
            via2_.attachPortA(3, slotCIrqLine_);
        } else {
            for (unsigned bit = 1; bit <= 3; ++bit) via2_.attachPortA(bit, notConnectedLine_);
        }
        for (Signal* s : {&ethernetIrqLine_, &slotAIrqLine_, &slotBIrqLine_, &slotCIrqLine_,
                          &slotDIrqLine_, &slotEIrqLine_, &videoIrqLine_})
            s->observe([this](bool) { updateSlotOr(); });
        via2_.attachCa1(slotInterruptOr_);
        slotInterruptOrDriver_ = slotInterruptOr_.addDriver();
        updateSlotOr();
        dafb_.attachInterrupt(videoIrqLine_);
        // sonic's interrupt on VIA2 PA0; it masters memory itself (sheet 31)
        sonic_.attachInterrupt(ethernetIrqLine_);
        // an apple transceiver on the aaui port, the user's choice
        sonic_.fitTransceiver(true);
        sonic_.attachClock(machine_.scheduler(), machine_.clock());
        sonic_.attachMemory(
            [this](uint32_t a, unsigned bytes) { return uint32_t(machine_.read(a, bytes)); },
            [this](uint32_t a, unsigned bytes, uint32_t v) { machine_.write(a, bytes, v); });
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        // VIA1 PB6 AUX_INTEN* and PB7 SOFT_IRQ* to the interrupt pal (sheet 22)
        via1_.attachPortB(kAuxInterruptEnable, auxInterruptEnableLine_);
        via1_.attachPortB(kSoftwareInterrupt, softwareInterruptLine_);
        for (Signal* line : {&auxInterruptEnableLine_, &softwareInterruptLine_,
                             &ascInterruptLine_, &ethernetIrqLine_})
            line->observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    // --- caboose (the quadra 900) ---
    // caboose: keyswitch, power, clock and pram (900 DN); spoken to as egret
    // modelled as egret on the iisi's pins; its own pins are not known
    enum CaboosePortA : unsigned { kCaboosePfw = 0, kCabooseKeyboardPower = 2, kCabooseDfacLatch = 4 };
    enum CaboosePortB : unsigned {
        kCaboosePowerSense = 0, kCabooseXcvrSession = 1, kCabooseViaFull = 2,
        kCabooseSysSession = 3, kCabooseShiftClock = 4, kCabooseShiftData = 5,
        kCabooseDfacData = 6, kCabooseDfacClock = 7,
    };
    enum CaboosePortC : unsigned { kCabooseReset = 3 };
    // VIA1 port B on the quadra 900, as the lc and iisi
    enum Via1CabooseB : unsigned { kViaXcvrSession = 3, kViaViaFull = 4, kViaSysSession = 5 };

    void configureCaboose() {
        Egret::Pins pins;
        pins.portLevel = [this](unsigned port) {
            uint8_t v = 0xFF;
            auto put = [&](unsigned bit, bool level) {
                if (!level) v = static_cast<uint8_t>(v & ~(1u << bit));
            };
            switch (port) {
            case 0: put(kCabooseKeyboardPower, keyboardPowerLine_.level()); break;
            case 1:
                put(kCaboosePowerSense, cabooseSupply_.on());
                put(kCabooseViaFull, viaFullLine_.level());
                put(kCabooseSysSession, sysSessionLine_.level());
                put(kCabooseShiftClock, shiftClockLine_.level());
                put(kCabooseShiftData, shiftDataLine_.level());
                break;
            case 2: put(kCabooseReset, cabooseResetLine_.level()); break;
            }
            return v;
        };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) {
            auto out = [&](unsigned bit) { return (driven >> bit) & 1u; };
            auto high = [&](unsigned bit) { return (level >> bit) & 1u; };
            switch (port) {
            case 0: {
                pfwLine_.driveTristate(pfwDriver_, high(kCaboosePfw), out(kCaboosePfw));
                // a rising latch strobe; a released pin taken as high
                const bool latch = !out(kCabooseDfacLatch) || high(kCabooseDfacLatch);
                if (latch && !dfacLatchLevel_) dfac_.latch();
                dfacLatchLevel_ = latch;
                break;
            }
            case 1: {
                const bool clock = !out(kCabooseDfacClock) || high(kCabooseDfacClock);
                const bool data = !out(kCabooseDfacData) || high(kCabooseDfacData);
                if (clock && !dfacClockLevel_) dfac_.clock(data);
                dfacClockLevel_ = clock;
            }
                xcvrSessionLine_.driveTristate(xcvrSessionDriver_, high(kCabooseXcvrSession),
                                               out(kCabooseXcvrSession));
                shiftClockLine_.driveTristate(shiftClockDriver_, high(kCabooseShiftClock),
                                              out(kCabooseShiftClock));
                shiftDataLine_.driveTristate(shiftDataDriver_, high(kCabooseShiftData),
                                             out(kCabooseShiftData));
                break;
            case 2:
                cabooseResetLine_.driveTristate(cabooseResetDriver_, high(kCabooseReset),
                                                out(kCabooseReset));
                break;
            }
        };
        caboose_.setPins(pins);
        // a pin caboose reads changing first rewinds its run-ahead
        cabooseSupply_.observe([this](bool) { caboose_.inputChanged(); });
        for (Signal* line : {&keyboardPowerLine_, &cabooseResetLine_, &viaFullLine_, &sysSessionLine_,
                             &shiftClockLine_, &shiftDataLine_})
            line->observe([this](bool) { caboose_.inputChanged(); });
        caboose_.setRunAhead(true);
        xcvrSessionDriver_ = xcvrSessionLine_.addDriver();
        shiftClockDriver_ = shiftClockLine_.addDriver();
        shiftDataDriver_ = shiftDataLine_.addDriver();
        cabooseResetDriver_ = cabooseResetLine_.addDriver();
        pfwDriver_ = pfwLine_.addDriver();
        pfwLine_.driveTristate(pfwDriver_, true, false);
        cabooseSupply_.attachPowerFailWarning(pfwLine_);
        keyboardPowerDriver_ = keyboardPowerLine_.addDriver();
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, true, false);
        via1_.attachPortB(kViaXcvrSession, xcvrSessionLine_);
        via1_.attachPortB(kViaViaFull, viaFullLine_);
        via1_.attachPortB(kViaSysSession, sysSessionLine_);
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
        cabooseResetLine_.observe([this](bool high) {
            if (high && cpu_.heldInReset()) {
                applyBattery();
                resetDevices();
                machine_.decoder().setMode(MapMode::Overlay);
                cpu_.holdInReset(false);
            } else if (!high && !cpu_.heldInReset()) {
                cpu_.holdInReset(true);
            }
        });
    }

    void runCaboose() {
        // each instruction's read and write at their own cycles
        caboose_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(Egret::kFastHz));
    }

    void applyBattery() {
        if (hasPendingSeconds_) {
            for (unsigned i = 0; i < 4; ++i)
                caboose_.poke(uint16_t(0xAB + i), uint8_t(pendingSeconds_ >> (24 - 8 * i)));
            hasPendingSeconds_ = false;
        }
        for (size_t i = 0; i < pendingPram_.size(); ++i)
            caboose_.setParameterRam(unsigned(i), pendingPram_[i]);
        pendingPram_.clear();
    }

protected:
    Egret& cabooseChip() { return caboose_; }
    void setPendingBattery(uint32_t seconds, const uint8_t* pram) {
        pendingSeconds_ = seconds;
        hasPendingSeconds_ = true;
        if (pram) pendingPram_.assign(pram, pram + 256);
    }
    uint32_t cabooseSeconds() {
        if (hasPendingSeconds_) return pendingSeconds_;
        uint32_t s = 0;
        for (unsigned i = 0; i < 4; ++i) s = (s << 8) | caboose_.peek(uint16_t(0xAB + i));
        return s;
    }
    // the power key grounds adb pin 2 and reports itself (GMFH fig. 8-9)
    void pressPowerKey(bool down) {
        keyboardPowerLine_.driveTristate(keyboardPowerDriver_, false, down);
        adbKeyboard_.key(AdbKeyboard::kPowerKey, down);
    }

private:
    void updateSlotOr() {
        const bool any = !ethernetIrqLine_.level() || !slotAIrqLine_.level() ||
                         !slotBIrqLine_.level() || !slotCIrqLine_.level() ||
                         !slotDIrqLine_.level() ||
                         !slotEIrqLine_.level() || !videoIrqLine_.level();
        slotInterruptOr_.drive(slotInterruptOrDriver_, !any);
    }

    // interrupt levels (DN table 2-7): mac mapping, or a/ux with AUX_INTEN*
    // both bits read released high: mac mapping, no software interrupt
    void updateInterruptLines() {
        unsigned level = 0;
        if (!auxInterruptEnableLine_.level()) {
            if (!softwareInterruptLine_.level()) level = 1;
            if (via2_.interruptRequest().level()) level = 2;
            if (!ethernetIrqLine_.level()) level = 3;
            if (sccLevel()) level = 4;
            if (!ascInterruptLine_.level()) level = 5;
            if (via1_.interruptRequest().level()) level = 6;
        } else {
            if (via1_.interruptRequest().level()) level = 1;
            if (via2_.interruptRequest().level()) level = 2;
            if (sccLevel()) level = 4;
        }
        cpu_.setInterruptLevel(level);
    }
    // level 4: the scc, or the 900's scc iop
    bool sccLevel() { return isQuadra900Board() ? sccIop_.hostInterrupt().level() : sccInterrupt_.level(); }
    static constexpr unsigned kAuxInterruptEnable = 6;  // VIA1 PB6, AUX_INTEN*
    static constexpr unsigned kSoftwareInterrupt = 7;  // VIA1 PB7, SOFT_IRQ*

    const Board board_;
    const Hertz cpuClock_;
    Egret caboose_;
    // caboose's dfac lines' last levels
    bool dfacLatchLevel_ = true, dfacClockLevel_ = true;
    RomImage rom_;
    Ram vram_;
    Machine machine_;
    std::unique_ptr<Ram> bankA_;
    std::unique_ptr<Ram> bankB_;
    // the quadra 900's banks B-D
    std::array<std::unique_ptr<Ram>, 4> banks900_;
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Via via2_{"VIA2", machine_, kViaClock, 9};
    Mcu mcu_{"MCU"};
    Dafb dafb_{"DAFB"};
    Sonic sonic_{"Sonic"};
    Rom ethernetRom_{"Ethernet address PROM", ethernetRomImage(kStationAddress)};
    mutable std::array<uint8_t, 256u * 3u> palette_{};
    mutable std::vector<uint32_t> resolved_;
    DsackResponder emptyBank_{"RAM bank B (no SIMMs)"};
    // the mcu's ram decode: bank B from Mcu::bankBBase, bank A below
    // an empty bank still ends its cycle, as the rom's sizing needs
    struct RamDecode : Device {
        MacintoshQuadra700& mac;
        std::string name_ = "RAM (MCU)";
        explicit RamDecode(MacintoshQuadra700& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            Address at = 0;
            if (Ram* bank = bankAt(a, at)) bank->access(c, at);
            else mac.emptyBank_.access(c, 0);
        }
        uint8_t* lineAt(Address a, bool write) override {
            Address at = 0;
            Ram* bank = bankAt(a, at);
            return bank ? bank->lineAt(at, write) : nullptr;
        }
        Ram* bankAt(Address a, Address& at) {
            if (mac.isQuadra900Board()) return bankAt900(a, at);
            const Address base = mac.mcu_.bankBBase();
            Ram* bank = nullptr;
            if (a < base) bank = mac.bankA_.get();
            else if (a - base < kBankSpace) bank = mac.bankB_.get();
            if (bank) at = Address((a < base ? a : a - base) % bank->size());
            return bank;
        }
        // the 900's four banks: the highest start at or below wins
        Ram* bankAt900(Address a, Address& at) {
            unsigned owner = 0;
            Address start = 0;
            for (unsigned b = 1; b < 4; ++b) {
                const Address base = mac.mcu_.bankBase(b);
                if (base <= a && base >= start) { owner = b; start = base; }
            }
            Ram* bank = owner == 0 ? mac.bankA_.get() : mac.banks900_[owner].get();
            if (!bank || a - start >= kBankSpace) return nullptr;
            at = Address((a - start) % bank->size());
            return bank;
        }
    } ramDecode_{*this};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive externalDrive_{"external drive", false, true};
    // the swim's register select: A9-A12, or the iop's A0-A3
    Swim swim_{"SWIM", machine_, board_ != Board::Quadra700 ? 0u : 9u, internalDrive_, externalDrive_};
    RealTimeClock rtc_{"RTC", machine_};
    ScsiBus scsiBus_;
    // CLK: conversion factor 5, the 25 MHz system clock (the rom)
    Ncr53c96 scsi_{"SCSI", scsiBus_, cpuClock_, 4};
    // the 53C96's dack window: one dma transfer a cycle
    // dafb holds a dack cycle until DREQ (derived from system 7.0.1)
    struct ScsiDmaPort : Device {
        Ncr53c96& chip;
        std::string name_ = "SCSI DMA";
        explicit ScsiDmaPort(Ncr53c96& c) : chip(c) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (chip.dmaAwaitingTarget()) return;  // the cycle stays Pending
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
    // the 900's external 53C96, on a separate bus (its DN)
    ScsiBus scsiBusExternal_;
    Ncr53c96 scsi1_{"SCSI #1", scsiBusExternal_, cpuClock_, 4};
    ScsiDmaPort scsi1Dma_{scsi1_};
    Iop sccIop_{"SCC IOP", machine_};
    Iop swimIop_{"SWIM IOP", machine_};
    // the scc's A/B and D/C pins: the iop's A0, A1 or the cpu's A1, A2
    Scc scc_{"SCC", board_ != Board::Quadra700 ? 0u : 1u};
    SccRecovery sccRecovery_;
    AdbTransceiver adb_{"ADB", machine_};
    AppleSoundChip asc_{"ASC"};
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;

    // the identification: PA6 high, PA4, PA2, PA1 low
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, false);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, false);
    // CPU.ID2 (PA4) high on the 900 ($50); the 950 is $10
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, board_ != Board::Quadra700);
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, board_ != Board::Quadra950);
    // PA0 is read for a test fixture; released high
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::WiredAnd, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    Signal& ascInterruptLine_ = machine_.addSignal("SND IRQ*", Combine::WiredAnd, true);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI IRQ*", Combine::WiredAnd, true);
    Signal& powerOffLine_ = machine_.addSignal("POWEROFF*", Combine::Exclusive, true);
    static constexpr unsigned kConfigLatch = 0;  // VIA2 PB0, CONFIGLE
    static constexpr unsigned kConfigData = 3;  // VIA2 PB3, CONFIGDATA
    static constexpr unsigned kConfigClock = 4;  // VIA2 PB4, CONFIGCLK
    Signal& configDataLine_ = machine_.addSignal("CONFIGDATA", Combine::Exclusive, true);
    Signal& configClockLine_ = machine_.addSignal("CONFIGCLK", Combine::Exclusive, true);
    Signal& configLatchLine_ = machine_.addSignal("CONFIGLE", Combine::Exclusive, true);
    Dfac dfac_;
    // released high: mac mapping and no software interrupt
    Signal& auxInterruptEnableLine_ = machine_.addSignal("AUX_INTEN*", Combine::Exclusive, true);
    Signal& softwareInterruptLine_ = machine_.addSignal("SOFT_IRQ*", Combine::Exclusive, true);
    PowerSupply supply_{machine_};
    // VIA2 PB5 SPEED33: low on the 700 (R132); taken as high on the 950
    Signal& speed33Line_ = machine_.addSignal("SPEED33", Combine::Exclusive, board_ == Board::Quadra950);
    Signal& adbClockLine_ = machine_.addSignal("ADB clock", Combine::WiredAnd, true);
    Signal& adbDataLine_ = machine_.addSignal("ADB data", Combine::WiredAnd, true);
    Signal& adbState0Line_ = machine_.addSignal("ADB.ST0", Combine::Exclusive, true);
    Signal& adbState1Line_ = machine_.addSignal("ADB.ST1", Combine::Exclusive, true);
    Signal& adbInterruptLine_ = machine_.addSignal("/ADB.INT", Combine::WiredAnd, true);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& ethernetIrqLine_ = machine_.addSignal("/ETHERNET.IRQ", Combine::WiredAnd, true);
    Signal& slotAIrqLine_ = machine_.addSignal("/NMRQ.A", Combine::WiredAnd, true);
    Signal& slotBIrqLine_ = machine_.addSignal("/NMRQ.B", Combine::WiredAnd, true);
    Signal& slotCIrqLine_ = machine_.addSignal("/NMRQ.C", Combine::WiredAnd, true);
    Signal& slotDIrqLine_ = machine_.addSignal("/NMRQ.D", Combine::WiredAnd, true);
    Signal& slotEIrqLine_ = machine_.addSignal("/NMRQ.E", Combine::WiredAnd, true);
    Signal& videoIrqLine_ = machine_.addSignal("/VIDEO.IRQ", Combine::WiredAnd, true);
    Signal& notConnectedLine_ = machine_.addSignal("VIA2 PA1-PA3 (not connected)", Combine::WiredAnd, true);
    // slot $A-$E's /NMRQ line
    Signal& slotIrqLine(unsigned slot) {
        Signal* lines[] = {&slotAIrqLine_, &slotBIrqLine_, &slotCIrqLine_, &slotDIrqLine_,
                           &slotEIrqLine_};
        return *lines[slot - 0xA];
    }
    NuBusCardSet cards_;
    Signal& slotInterruptOr_ = machine_.addSignal("slot interrupt", Combine::WiredAnd, true);
    int slotInterruptOrDriver_ = 0;
    Signal& adbLine_ = machine_.addSignal("ADB", Combine::WiredAnd, true);
    AdbWire adbWire_{machine_, adbLine_};
    Signal& swimIopIrqLine_ = machine_.addSignal("PIC ISM IRQ*", Combine::Exclusive, true);
    int swimIopIrqDriver_ = 0;
    // caboose's link and power lines (the quadra 900)
    Signal& xcvrSessionLine_ = machine_.addSignal("XcvrSession", Combine::Exclusive, true);
    Signal& viaFullLine_ = machine_.addSignal("ViaFull", Combine::Exclusive, true);
    Signal& sysSessionLine_ = machine_.addSignal("SysSession", Combine::Exclusive, true);
    Signal& shiftClockLine_ = machine_.addSignal("Caboose shift clock", Combine::WiredAnd, true);
    Signal& shiftDataLine_ = machine_.addSignal("Caboose shift data", Combine::WiredAnd, true);
    Signal& cabooseResetLine_ = machine_.addSignal("/RESET (Caboose)", Combine::WiredAnd, true);
    Signal& pfwLine_ = machine_.addSignal("PFW", Combine::Exclusive, true);
    Signal& keyboardPowerLine_ = machine_.addSignal("keyboard power", Combine::WiredAnd, true);
    int xcvrSessionDriver_ = 0, shiftClockDriver_ = 0, shiftDataDriver_ = 0;
    int cabooseResetDriver_ = 0, pfwDriver_ = 0, keyboardPowerDriver_ = 0;
    // plugged in, off until the power key
    PowerSupply cabooseSupply_{machine_, false};
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Mc68881 fpu_;
    M68000 cpu_;
};

}  // namespace happymac

namespace happymac {

// the quadra 900 (october 1991): iops, two scsi buses, four banks, caboose
class MacintoshQuadra900 : public MacintoshQuadra700 {
public:
    // 1 MB of vram standard (STP)
    static constexpr size_t kVramBytes = 1024u * 1024u;
    static constexpr size_t kVramSizes[] = {1024u * 1024u, 2048u * 1024u};
    // cabooseFirmware: caboose's 68HC05 program, chosen in settings
    explicit MacintoshQuadra900(RomImage rom, size_t ramBytes = 4u * 1024u * 1024u,
                                size_t vramBytes = kVramBytes,
                                std::vector<uint8_t> cabooseFirmware = {})
        : MacintoshQuadra700(std::move(rom), ramBytes, vramBytes, Board::Quadra900,
                             std::move(cabooseFirmware)) {}

protected:
    MacintoshQuadra900(RomImage rom, size_t ramBytes, size_t vramBytes,
                       std::vector<uint8_t> cabooseFirmware, Board board)
        : MacintoshQuadra700(std::move(rom), ramBytes, vramBytes, board,
                             std::move(cabooseFirmware)) {}

public:
    const MachineProfile& profile() const { return profileFor(MachineKind::MacintoshQuadra900); }
    // no clock chip: caboose keeps the time and pram
    RealTimeClock& clockChip() = delete;
    Egret& egret() { return cabooseChip(); }
    // caboose runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { cabooseChip().setRunAhead(on); }
    // the clock as caboose keeps it now, where restoreBattery puts it
    uint32_t batterySeconds() { return cabooseSeconds(); }
    // what the battery kept, applied when caboose releases /RESET
    void restoreBattery(uint32_t seconds, const uint8_t* pram) { setPendingBattery(seconds, pram); }
    void powerKey(bool down) { pressPowerKey(down); }
};

// the quadra 950 (may 1992): the 900 at 33.333 MHz, faster i/o and vram
class MacintoshQuadra950 : public MacintoshQuadra900 {
public:
    static constexpr Hertz kCpuClock = kCpuClock950;
    explicit MacintoshQuadra950(RomImage rom, size_t ramBytes = 4u * 1024u * 1024u,
                                size_t vramBytes = kVramBytes,
                                std::vector<uint8_t> cabooseFirmware = {})
        : MacintoshQuadra900(std::move(rom), ramBytes, vramBytes,
                             std::move(cabooseFirmware), Board::Quadra950) {}
    const MachineProfile& profile() const { return profileFor(MachineKind::MacintoshQuadra950); }
};

}  // namespace happymac
