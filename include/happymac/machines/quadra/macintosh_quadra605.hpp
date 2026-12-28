// macintosh_quadra605.hpp - the lc 475, quadra 605 and lc 575
// references: Macintosh LC 475 and Macintosh Quadra 605 Developer Note ("DN"); Macintosh LC 575 Developer Note; PRIMUS Logic Board Schematics; SC11412 data sheet (Sierra Semiconductor); the machines' ROM

#pragma once

#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/dafb.hpp"
#include "happymac/devices/sound/dfac2.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/expansion/lc_ethernet_card.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/network/sonic.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/push_button_via2.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/centris/macintosh_centris.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// gazelle, the 605's SC11412 video clock (sheet 8; SC11412 data sheet)
// memcjr shifts in 20-bit words from $3C0: bit 0 data, 1 wr, 3 le/pr
// the rom programs clock generator 2, MCLK, as the dot clock
class GazelleDotClock : public Dafb::SerialClock {
public:
    static constexpr double kReferenceHz = 31'334'400.0;  // sheet 8, G2 "31.3344M"
    static constexpr unsigned kWordBits = 20;  // a 20-bit serial shift register

    void write(unsigned offset, uint32_t value) override {
        if (offset != kPortOffset) return;
        const bool latchEnable = value & kLatchEnable, wr = value & kWrite;
        // a rising LE/PR resets the pointer (data sheet)
        if (latchEnable && !latchEnable_) { shift_ = 0; pointer_ = 0; }
        // with LE/PR high, a rising WR shifts in DATA (data sheet)
        if (latchEnable && wr && !write_) {
            shift_ |= (value & kData) << pointer_;
            if (++pointer_ == kWordBits) {
                load(shift_);
                shift_ = 0;
                pointer_ = 0;
            }
        }
        latchEnable_ = latchEnable;
        write_ = wr;
    }
    double frequencyHz() const override { return hz_; }

private:
    static constexpr unsigned kPortOffset = 0xC0;  // $3C0
    static constexpr uint32_t kData = 1u, kWrite = 2u, kLatchEnable = 8u;
    static constexpr uint32_t kAddress = 1u << 0;  // DS0: 1 PCLK, 0 MCLK
    static constexpr uint32_t kTristate = 1u << 1;  // DS1
    static constexpr uint32_t kDisable = 1u << 2;  // DS2
    static constexpr uint32_t kInternal = 1u << 3;  // DS3: 1 internal mode

    static unsigned ratio(unsigned v) { return v < 2 ? 1u : v; }  // 0 and 1 divide by 1

    void load(uint32_t w) {
        if (w & kAddress) {
            char text[80];
            std::snprintf(text, sizeof text, "Gazelle PCLK word $%05X not modelled",
                          unsigned(w));
            Log::info("video", text);
            return;
        }
        if (w == loaded_) return;
        loaded_ = w;
        const unsigned n = ratio((w >> 6) & 0x7Fu), m = ratio((w >> 13) & 0x7Fu);
        const unsigned p = 1u << ((w >> 4) & 3u);
        // tri-stated, stopped, or internal mode: no dot clock
        hz_ = (w & (kTristate | kDisable | kInternal)) ? 0.0 : kReferenceHz * n / (m * p);
        if (hz_ == 0) {
            char text[80];
            std::snprintf(text, sizeof text, "Gazelle MCLK word $%05X gives no dot clock",
                          unsigned(w));
            Log::info("video", text);
        }
    }

    bool latchEnable_ = false, write_ = false;
    uint32_t shift_ = 0;
    unsigned pointer_ = 0;
    uint32_t loaded_ = ~0u;
    double hz_ = 0;
};

// the lc 475 and quadra 605 (october 1993): memcjr, primetime, dfac ii, cuda, antelope
// electrically as the centris 650, with its base table (DN ch. 2)
class MacintoshQuadra605Family {
public:
    // the boards: one strap tells the 475 and 605 apart (sheet 7)
    // the lc 575: the same electronics in the lc 520's case (its DN)
    enum class Board { Lc475, Quadra605, Lc575 };
    Board board() const { return board_; }
    Hertz cpuClock() const { return cpuClock_; }
    static Hertz cpuClockFor(Board b) { return b == Board::Lc575 ? kCpuClock33 : kCpuClock; }

    // --- the centris's i/o map, the same base table ---
    static constexpr Address kBlockRom = MacintoshCentris::kBlockRom;
    static constexpr Address kVia1Base = MacintoshCentris::kVia1Base;
    static constexpr Address kVia2Base = MacintoshCentris::kVia2Base;
    static constexpr Address kEthernetRomBase = MacintoshCentris::kEthernetRomBase;
    static constexpr Address kSonicBase = MacintoshCentris::kSonicBase;
    // the lc 575's communication slot's modem space
    static constexpr Address kCommSlotBase = 0x50009000;
    static constexpr Address kSccBase = MacintoshCentris::kSccBase;
    static constexpr Address kMemcBase = MacintoshCentris::kMemcBase;
    static constexpr Address kScsiBase = MacintoshCentris::kScsiBase;
    static constexpr Address kScsiDack = MacintoshCentris::kScsiDack;
    static constexpr Address kSoundBase = MacintoshCentris::kSoundBase;
    static constexpr Address kIosbBase = MacintoshCentris::kIosbBase;
    static constexpr Address kSwimBase = MacintoshCentris::kSwimBase;
    static constexpr Address kVramBase = MacintoshCentris::kVramBase;
    static constexpr Address kDafbBase = MacintoshCentris::kDafbBase;
    static constexpr Address kIoRepeat = MacintoshCentris::kIoRepeat;
    static constexpr Address kCpuIdRegister = MacintoshCentris::kCpuIdRegister;
    static constexpr uint8_t kBatmanVersion = MacintoshCentris::kBatmanVersion;

    // the cpu id register: $A55A222x, the low nibble the board's straps
    // D1:D0 the clock straps, D2 primus/aladdin, D3 test point (sheet 7)
    // the sheet's strap note disagrees; the rom's records are taken
    // the lc 575 reads $222E, as its own board straps it (sheet 7)
    static constexpr uint32_t kCpuIdHigh = 0xA55A2220;
    static constexpr uint32_t kCpuIdClock25 = 0x1;
    static constexpr uint32_t kCpuIdClock33 = 0x2;
    static constexpr uint32_t kCpuIdQuadra605 = 0x4;
    static constexpr uint32_t kCpuIdOptimus = 0x8 | 0x4;
    static uint32_t cpuIdFor(Board b) {
        if (b == Board::Lc575) return kCpuIdHigh | kCpuIdClock33 | kCpuIdOptimus;
        return kCpuIdHigh | kCpuIdClock25 | (b == Board::Quadra605 ? kCpuIdQuadra605 : 0u);
    }

    // 25 MHz MC68LC040, no fpu (DN ch. 1)
    static constexpr Hertz kCpuClock = 25'000'000;
    // the lc 575 at 33 MHz (its DN ch. 1; the rom's record)
    // its DN's ch. 2 says 25 MHz; the table and record are taken
    static constexpr Hertz kCpuClock33 = 33'000'000;
    // the i/o and via clocks as the centris's
    static constexpr Hertz kIoClock = MacintoshCentris::kIoClock;
    static constexpr Hertz kViaClock = MacintoshCentris::kViaClock;
    static constexpr Hertz kEgretClock = Egret::kFastHz;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB on the board, one 72-pin simm to 36 MB (DN ch. 1)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    static constexpr size_t kVramBytes = 512u * 1024u;
    // 512 KB or 1 MB of vram, all in the simms (DN)
    static constexpr size_t kVramSizes[] = {512u * 1024u, 1024u * 1024u};

    // VIA1 ports as sheet 9 names them; cuda's link as the color classic's
    enum Via1PortA : unsigned { kTestFixture = 0, kHeadSel = 5, kSccWReq = 7 };
    enum Via1PortB : unsigned { kTreq = 3, kByteAck = 4, kTip = 5 };
    // cuda's pins (sheet 12); the switch on the back is the power
    // on the lc 575 PA0 is SHUTDOWN_ENABLE: the supply stays on while high
    enum CudaPortA : unsigned {
        kCudaShutdownEnable = 0, kCudaPowerKey = 2, kCudaPa4 = 4, kCudaAdbIn = 6, kCudaAdbOut = 7,
    };
    enum CudaPortB : unsigned {
        kCudaPowerSense = 0, kCudaTreq = 1, kCudaByteAck = 2, kCudaTip = 3,
        kCudaViaClock = 4, kCudaViaData = 5, kCudaIicData = 6, kCudaIicClock = 7,
    };
    enum CudaPortC : unsigned { kCudaReset = 3 };

    // cudaRom: version 2.37, 341S0788 (sheet 1)
    MacintoshQuadra605Family(RomImage rom, size_t ramBytes, size_t vramBytes,
                       std::vector<uint8_t> cudaRom, Board board)
        : board_(board),
          cpuClock_(cpuClockFor(board)),
          rom_(std::move(rom)),
          vram_("VRAM", vramBytes),
          machine_(board == Board::Quadra605 ? "Macintosh Quadra 605"
                   : board == Board::Lc575   ? "Macintosh LC 575"
                                             : "Macintosh LC 475",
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
        configureClocks();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(board_ == Board::Quadra605 ? MachineKind::MacintoshQuadra605
                          : board_ == Board::Lc575   ? MachineKind::MacintoshLC575
                                                     : MachineKind::MacintoshLC475);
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
    // no sonic on the board (DN table 1-1): ethernet is the pds card's
    bool ethernetFitted() const { return sonicPart_.fitted(); }
    // an ethernet card in the lc 575's comm slot, before power-on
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
    AdbWire& adbWire() { return adbWire_; }
    AdbMouse& adbMouse() { return adbMouse_; }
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
    // the keyboard's power key: cuda's PA2, not the supply here (DN)
    // on the lc 575 it is the way on, through PA0
    void powerKey(bool down) {
        if (board_ != Board::Lc575) {
            pressKeyboardPower(down);
            return;
        }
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
    void connectMonitor(const Monitor& m) { dafb_.connectMonitor(m); }
    Dafb& dafb() { return dafb_; }

    // the lc 575's display: power, brightness, contrast (derived from .BCScreen)
    // VIA2 PB4 set for off; the pwms at $50F18500/1 are kept, not modelled
    static constexpr unsigned kVia2ScreenOff = 4;
    bool screenPowered() const { return !(board_ == Board::Lc575 && screenOffLine_.level()); }
    static constexpr unsigned kBrightnessPwm = 0x500, kContrastPwm = 0x501;
    uint8_t brightnessLevel() const { return screenPwms_.level[0]; }
    uint8_t contrastLevel() const { return screenPwms_.level[1]; }

    // an MC68040 in the processor socket (DN ch. 4)
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }

    // the lc pds slot (DN ch. 1); its /SLOTIRQ is VIA2 PA5
    bool fitPdsCard(std::vector<uint8_t> rom, const std::array<uint8_t, 6>& address) {
        if (pdsCard_) return false;
        pdsCard_ = std::make_unique<LcEthernetCard>(std::move(rom), address);
        pdsCard_->fit(machine_, slotEIrqLine_);
        return true;
    }
    LcEthernetCard* pdsCard() { return pdsCard_.get(); }

    // this unit's station address
    void setStationAddress(const std::array<uint8_t, 6>& station) {
        ethernetRom_.program(ethernetRomImage(station));
    }

    const uint8_t* screenPixels() const {
        if (dafb_.width() == 0 || (dafb_.registerAt(Dafb::kReset) & 1u)) return nullptr;
        if (dafb_.bitsPerPixel() >= 16) {
            resolved_ = dafb_.frame(vram_.data(), vram_.size());
            const bool lit = screenPowered();
            for (uint32_t& p : resolved_) p = (lit ? dafb_.monitor().shown(p) : 0u) | 0xFF000000u;
            return resolved_.empty() ? nullptr : reinterpret_cast<const uint8_t*>(resolved_.data());
        }
        const size_t base = dafb_.frameOffset();
        return base < vram_.size() ? vram_.data() + base : nullptr;
    }
    unsigned screenWidth() const { return dafb_.width(); }
    unsigned screenHeight() const { return dafb_.height(); }
    unsigned rowBytes() const {
        if (dafb_.bitsPerPixel() >= 16) return dafb_.width() * 4u;
        return (dafb_.registerAt(Dafb::kRowWords) & 0xFFFu) * 4u;
    }
    unsigned bitsPerPixel() const { return dafb_.bitsPerPixel() >= 16 ? 32u : dafb_.bitsPerPixel(); }
    const uint8_t* paletteForDepth() const {
        for (unsigned i = 0; i < 256; ++i) {
            const uint32_t c = screenPowered() ? dafb_.monitor().shown(dafb_.clutEntry(i)) : 0u;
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
        dafb_.reset(true);  dafb_.reset(false);
        asc_.reset();
        if (pdsCard_) pdsCard_->reset();
    }

    void powerOn() {
        resetDevices();
        // the centris's power-up map
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        // cuda holds the system in reset until its firmware lets go (sheet 12)
        cpu_.holdInReset(true);
        fpu_.reset();
        // cuda runs on the battery first; the switch goes on after its cold start
        cuda_.reset();
        cuda_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kEgretClock));
        if (board_ == Board::Lc575) {
            // no switch: the supply waits for cuda, which waits for the power key
            keyboardReadyAt_ = machine_.scheduler().now() +
                               Tick(machine_.clock().masterRate() / 1000u * kSwitchDelayMs);
            return;
        }
        powerSwitchLine_.drive(powerSwitchDriver_, false);
        machine_.scheduler().scheduleAfter(
            Tick(machine_.clock().masterRate() / 1000u * kSwitchDelayMs),
            [this] { powerSwitchLine_.drive(powerSwitchDriver_, true); }, "power switch");
    }
    static constexpr unsigned kSwitchDelayMs = 500;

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

protected:
    bool supplyIsOn() const { return supply_.on(); }
    void pressPushButton(unsigned button, bool down) { pushButtonVia2_.press(button, down); }

private:
    void configureClocks() {
        machine_.clock().addDomain(cpuClock_);
        machine_.clock().addDomain(kIoClock);
        machine_.clock().addDomain(kEgretClock);
        machine_.clock().addDomain(rate::kScc);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(cpuClock_));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        // the centris's i/o-bus cost, primetime in the iosb's place
        const unsigned ioWaits = unsigned((uint64_t(cpuClock_) * 500u + 999'999'999u) /
                                          1'000'000'000u) - 2u;
        // primetime's pseudo-dma port, as fast as the iosb's
        const unsigned dackWaits = MacintoshCentris::pseudoDmaClocks(cpuClock_) - 2u;
        machine_.setWaitStates([this, ioWaits, dackWaits](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            if ((a & 0xFC000000u) != MacintoshCentris::kBlockIo) return 0u;
            const Address select = a & kIoRepeat;
            if (select == kMemcBase || select == kSonicBase) return 0u;
            if (select == kScsiBase && (a & kScsiDack)) return dackWaits;
            if (select == kSccBase)
                return ioWaits + sccRecovery_.holdOff(machine_, cpuClock_, ioWaits + 2u);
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

        DecodeRule vramRule;
        vramRule.name = "VRAM";
        vramRule.significant = 0xFF800000;
        vramRule.match = kVramBase;
        vramRule.select = static_cast<Address>(vram_.size() - 1);
        vramRule.modes = MapMode::Any;
        vramRule.device = &vram_;
        d.addRule(vramRule);
        DecodeRule dafbRule;
        dafbRule.name = "DAFB (MEMCjr)";
        dafbRule.significant = ~Address(Dafb::kBlockBytes - 1u);
        dafbRule.match = kDafbBase;
        dafbRule.select = Dafb::kBlockBytes - 1u;
        dafbRule.modes = MapMode::Any;
        dafbRule.device = &dafbPath_;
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
        io("VIA1", kVia1Base, &via1_, 0x1E00, Termination::Vpa, 1);
        if (board_ == Board::Lc575)
            io("VIA2 (push buttons)", kVia2Base, &pushButtonVia2_, 0x1E07, Termination::Vpa, 1);
        else
            io("VIA2", kVia2Base, &via2_, 0x1E00, Termination::Vpa, 1);
        // the lc 575's empty comm slot: a bus error there is a sad mac
        if (board_ == Board::Lc575) {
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
        io("Ethernet address PROM", kEthernetRomBase, &ethernetRomPart_, 0x1F, Termination::Dtack, 1);
        io("Sonic (DP83932)", kSonicBase, &sonicPart_, Sonic::kBlockBytes - 1u, Termination::Dtack, 4);
        io("SCC", kSccBase, &scc_, 0x0007, Termination::Dtack, 1);
        io("MEMCjr", kMemcBase, &memcjr_, LatchedRegisters::kBlockBytes - 1u, Termination::Dtack, 4);
        if (board_ == Board::Lc575) {
            DecodeRule pwms;
            pwms.name = "PrimeTime screen PWMs";
            pwms.significant = kIoRepeat | (LatchedRegisters::kBlockBytes - 2u);
            pwms.match = kIosbBase | kBrightnessPwm;
            pwms.select = 1;
            pwms.modes = MapMode::Any;
            pwms.device = &screenPwms_;
            pwms.termination = Termination::Dtack;
            pwms.portBytes = 1;
            d.addRule(pwms);
        }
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
        io("SWIM II (PrimeTime)", kSwimBase, &swim_, 0x1E00, Termination::Dtack, 1);
        // primetime's sound as the iosb's batman (DN ch. 2)
        AppleSoundChip::Variant batman;
        batman.version = kBatmanVersion;
        batman.fifoLevelBits = true;
        batman.secondFifoLevelBits = true;
        batman.soundInput = true;
        batman.recordRateBitInverted = true;
        // the lc 575's pair of speakers (DN: "a pair of built-in stereo speakers")
        batman.stereoSpeakers = board_ == Board::Lc575;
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
            put(kCudaPowerKey, keyboardPowerLine_.level());
            put(kCudaPa4, false);  // R55 pulls it down
            if (board_ == Board::Lc575)
                put(kCudaShutdownEnable, shutdownEnableLine_.level());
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
            // ADB_OUT high pulls the adb line low through Q1 (sheet 12)
            adbLine_.drive(adbDriver_, !(out(kCudaAdbOut) && high(kCudaAdbOut)));
            if (board_ == Board::Lc575)
                shutdownEnableLine_.driveTristate(shutdownEnableDriver_, high(kCudaShutdownEnable),
                                                  out(kCudaShutdownEnable));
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
        for (Signal* line : {&adbLine_, &shutdownEnableLine_, &keyboardPowerLine_, &byteAckLine_, &tipLine_,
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
        shutdownEnableLine_.driveTristate(shutdownEnableDriver_, true, false);
        if (board_ == Board::Lc575) {
            // the pull-up is on main +5 V: high only with the supply on
            shutdownEnableLine_.setIdleLevel(supply_.on());
            supply_.observe([this](bool on) { shutdownEnableLine_.setIdleLevel(on); });
        }
        supply_.attachPowerFailWarning(board_ == Board::Lc575 ? shutdownEnableLine_ : powerSwitchLine_);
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
        dafb_.attachClock(machine_.scheduler(), machine_.clock());
        dafb_.attachSerialClock(dotClock_);
        dafb_.fitAntelope();
        dafb_.attachScsiRequest([this] { return scsi_.dmaRequest(); });
        dafb_.connectMonitor(happymac::kMonitor13InchRgb);
        // VIA2 as the centris's: ethernet, slot $E, video, sound, scsi
        via2_.attachPortA(0, ethernetIrqLine_);
        for (unsigned bit = 1; bit <= 4; ++bit) via2_.attachPortA(bit, slotLinesReleased_);
        via2_.attachPortA(5, slotEIrqLine_);
        via2_.attachPortA(6, videoIrqLine_);
        for (Signal* s : {&ethernetIrqLine_, &slotEIrqLine_, &videoIrqLine_})
            s->observe([this](bool) { updateSlotOr(); });
        via2_.attachCa1(slotInterruptOr_);
        slotInterruptOrDriver_ = slotInterruptOr_.addDriver();
        updateSlotOr();
        dafb_.attachInterrupt(videoIrqLine_);
        sonic_.attachInterrupt(ethernetIrqLine_);
        via2_.attachPortB(7, verticalBlankLine_);
        if (board_ == Board::Lc575) via2_.attachPortB(kVia2ScreenOff, screenOffLine_);
        via1_.attachCa1(verticalBlankLine_);
        via2_.attachCb1(ascInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        via2_.attachCb2(scsiInterruptLine_);
        scsi_.attachInterrupt(scsiInterruptLine_, true);
        // DREQ on VIA2 CA2, active high, its level not a latched edge
        // derived from the rom's selects; netbsd and linux read it so
        via2_.attachCa2(scsiRequestLine_);
        via2_.setCa2FlagFollowsLevel(true);
        scsi_.attachDmaRequest(scsiRequestLine_, false);
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateSlotOr() {
        const bool any = !ethernetIrqLine_.level() || !slotEIrqLine_.level() || !videoIrqLine_.level();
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

    // the banks: the board's 4 MB as bank 0; the simm's sides banks 1 and 2 (sheet 5)
    void fitRam(size_t total) {
        banks_[0] = std::make_unique<Ram>("RAM bank 0 (logic board)", kSolderedRam);
        const size_t simm = total > kSolderedRam ? total - kSolderedRam : 0;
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
        MacintoshQuadra605Family& mac;
        std::string name_ = "RAM (MEMCjr)";
        explicit RamDecode(MacintoshQuadra605Family& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        uint8_t* lineAt(Address a, bool write) override {
            const unsigned unit = unsigned(a / kBankUnit);
            const int bank = mac.unitBank_[unit];
            if (bank < 0) return nullptr;
            Ram& r = *mac.banks_[unsigned(bank)];
            return r.lineAt(Address((mac.unitOffset_[unit] + a % kBankUnit) % r.size()), write);
        }
        void access(BusCycle& c, Address a) override {
            const unsigned unit = unsigned(a / kBankUnit);
            const int bank = mac.unitBank_[unit];
            if (bank < 0) { mac.emptyBank_.access(c, 0); return; }
            Ram& r = *mac.banks_[unsigned(bank)];
            r.access(c, (mac.unitOffset_[unit] + a % kBankUnit) % r.size());
        }
    };

    const Board board_;
    const Hertz cpuClock_;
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
    LatchedRegisters memcjr_{"MEMCjr"};
    LatchedRegisters primeTime_{"PrimeTime"};
    Sonic sonic_{"Sonic"};
    Rom ethernetRom_{"Ethernet address PROM", ethernetRomImage()};
    OptionalPart sonicPart_{"Sonic (DP83932)", sonic_};
    OptionalPart ethernetRomPart_{"Ethernet address PROM", ethernetRom_};
    DsackResponder emptyBank_{"RAM (no bank)"};
    EmptyCommSlot commSlot_;
    // the card in the pds slot, if fitted
    std::unique_ptr<LcEthernetCard> pdsCard_;
    // the lc 575's brightness and contrast pwms: kept as written
    struct ScreenPwms : Device {
        std::string name_ = "PrimeTime screen PWMs";
        std::array<uint8_t, 2> level{};
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { level[a & 1u] = uint8_t(c.data); c.completeWrite(); }
            else c.completeRead(BusData(level[a & 1u]));
        }
    } screenPwms_;
    RamDecode ramDecode_{*this};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    FloppyDrive noDrive_{"no drive", false, false, false};
    Swim swim_{"SWIM II", machine_, 9u, internalDrive_, noDrive_, Swim::Generation::Swim2};
    ScsiBus scsiBus_;
    Ncr53c96 scsi_{"SCSI", scsiBus_, cpuClockFor(board_), 4};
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
    // the lc 575's push buttons
    PushButtonVia2 pushButtonVia2_{via2_, [this] { updateInterruptLines(); }};
    Scc scc_{"SCC", 1u};
    SccRecovery sccRecovery_;
    AppleSoundChip asc_{"ASC"};
    GazelleDotClock dotClock_;
    Dafb dafb_{"DAFB (MEMCjr)"};
    // the frame buffer registers' six-bit path through memcjr's $7C (derived)
    struct DafbPath : Device {
        static constexpr unsigned kHighBits = 0x7C;
        static constexpr unsigned kPathBits = 6;
        Dafb& dafb;
        LatchedRegisters& memcjr;
        DafbPath(Dafb& d, LatchedRegisters& m) : dafb(d), memcjr(m) {}
        const std::string& name() const override { return dafb.name(); }
        void access(BusCycle& c, Address offset) override {
            dafb.access(c, offset);
            if (c.kind != AccessKind::Read) return;
            const uint32_t v = uint32_t(c.data);
            memcjr.load(kHighBits, (v >> kPathBits) | (v << (32u - kPathBits)));
        }
    } dafbPath_{dafb_, memcjr_};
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
    Signal& slotLinesReleased_ = machine_.addSignal("VIA2 PA1-PA4 (released)", Combine::WiredAnd, true);
    Signal& slotEIrqLine_ = machine_.addSignal("SLOTE_IRQ*", Combine::WiredAnd, true);
    Signal& slotInterruptOr_ = machine_.addSignal("slot interrupt", Combine::WiredAnd, true);
    int slotInterruptOrDriver_ = 0;
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    Signal& ascInterruptLine_ = machine_.addSignal("SND IRQ*", Combine::WiredAnd, true);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI_IRQ*", Combine::WiredAnd, true);
    Signal& scsiRequestLine_ = machine_.addSignal("SCSI_DReq", Combine::Exclusive, false);
    // the power switch on the back (DN ch. 1); it starts off
    Signal& powerSwitchLine_ = machine_.addSignal("power switch", Combine::Exclusive, false);
    int powerSwitchDriver_ = powerSwitchLine_.addDriver();
    // the lc 575's SHUTDOWN_ENABLE on cuda PA0
    Signal& shutdownEnableLine_ = machine_.addSignal("SHUTDOWN_ENABLE", Combine::Exclusive, true);
    int shutdownEnableDriver_ = shutdownEnableLine_.addDriver();
    // the lc 575's VIA2 PB4: high turns the display off
    Signal& screenOffLine_ = machine_.addSignal("screen off (VIA2 PB4)", Combine::Exclusive, false);
    Tick keyboardReadyAt_ = 0;  // lc 575: when cuda's cold start is done
    Tick lastKeyAt_ = 0;
    PowerSupply supply_{machine_, false};
    Mc68881 fpu_;
    M68000 cpu_;
};

// the lc 475 (aladdin)
class MacintoshLC475 : public MacintoshQuadra605Family {
public:
    MacintoshLC475(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                   std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra605Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom), Board::Lc475) {}
};

// the lc 575 (optimus): 33 MHz, a built-in display, soft power, buttons
class MacintoshLC575 : public MacintoshQuadra605Family {
public:
    MacintoshLC575(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                   std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra605Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom), Board::Lc575) {}

    // supply on: from the power key until cuda drops SHUTDOWN_ENABLE
    bool supplyOn() const { return supplyIsOn(); }

    // the four push buttons: volume down, up, intensity down, up
    static constexpr std::array<const char*, 4> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Intensity Down", "Intensity Up"};
    void frontPanelButton(unsigned button, bool down) { pressPushButton(button, down); }

    // the cd's sound: the dfac ii's auxiliary input (DN fig. 2-1)
    // heard when register $0D bit 3 routes it to the output
    CodecCdPath cdThroughCodec() const {
        const Dfac2& d = dfac();
        const bool selected = d.source() == Dfac2::kSourceAuxiliary;
        return {d.auxiliaryToOutput() || (selected && d.playthrough()), selected};
    }
};

// the quadra 605 (primus)
class MacintoshQuadra605 : public MacintoshQuadra605Family {
public:
    MacintoshQuadra605(RomImage rom, size_t ramBytes = kSolderedRam,
                              size_t vramBytes = kVramBytes, std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra605Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                             Board::Quadra605) {}
};

}  // namespace happymac
