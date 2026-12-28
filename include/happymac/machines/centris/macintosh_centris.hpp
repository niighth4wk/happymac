// macintosh_centris.hpp - the centris 610/650, quadra 610/650 and quadra 800
// references: Macintosh Centris 610, Centris 650, and Quadra 800 Developer Note ("DN"); Macintosh Quadra 610 and 650 Developer Note; the boards' ROM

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
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/dafb.hpp"
#include "happymac/devices/sound/dfac.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/expansion/optional_part.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/system/dsack_responder.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/network/sonic.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// control registers not yet modelled: keep and read back
// MEMC at $5000E000 and the IOSB's own at $50018000 (DN figure 2-4)
class LatchedRegisters : public Device {
public:
    explicit LatchedRegisters(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }
    static constexpr unsigned kBlockBytes = 0x2000;

    void reset(bool asserted) override {
        if (asserted) registers_.fill(0);
    }
    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(offset) & (kBlockBytes - 1u) & ~3u;
        if (c.kind == AccessKind::Write) {
            registers_[at / 4] = uint32_t(c.data);
            if (hook_) hook_(at, true, uint32_t(c.data));
            if (written_) written_(at);
            c.termination = Termination::Dtack;
            return;
        }
        const uint32_t v = at == 0 ? (registers_[0] & ~fixedMask_) | fixedBits_
                                   : registers_[at / 4];
        if (hook_) hook_(at, false, v);
        c.completeRead(static_cast<BusData>(v));
    }
    using AccessHook = std::function<void(unsigned offset, bool write, uint32_t value)>;
    void onAccess(AccessHook h) { hook_ = std::move(h); }
    // the board's reaction to a write (not an instrument)
    void onWrite(std::function<void(unsigned offset)> f) { written_ = std::move(f); }
    uint32_t registerAt(unsigned offset) const { return registers_[(offset & (kBlockBytes - 1u)) / 4]; }
    // bits of the first register the chip drives itself
    void fixFirstRegister(uint32_t mask, uint32_t bits) {
        fixedMask_ = mask;
        fixedBits_ = bits & mask;
    }
    // a register the board loads itself
    void load(unsigned offset, uint32_t v) { registers_[(offset & (kBlockBytes - 1u)) / 4] = v; }

private:
    std::string name_;
    std::array<uint32_t, kBlockBytes / 4> registers_{};
    uint32_t fixedMask_ = 0, fixedBits_ = 0;
    AccessHook hook_;
    std::function<void(unsigned)> written_;
};

// an empty comm slot: the i/o data bus keeps the last write
// the rom's modem probe reads it back; no card answers
struct EmptyCommSlot : Device {
    std::string name_ = "Communication slot (empty)";
    uint8_t floating = 0xFF;
    const std::string& name() const override { return name_; }
    void access(BusCycle& c, Address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        if (c.kind == AccessKind::Write) {
            floating = uint8_t(c.data);
            c.completeWrite();
            return;
        }
        BusData d = 0;
        for (unsigned i = 0; i < c.size; ++i) d = (d << 8) | floating;
        c.completeRead(d);
    }
};

// a clock record's 46 bits: 16 + 16 + top 14
constexpr uint64_t centrisClockWord(uint16_t a, uint16_t b, uint16_t c) {
    return (uint64_t(a) << 30) | (uint64_t(b) << 14) | (uint64_t(c) >> 2);
}

// the dot clock synthesizer, loaded through $303 and latched by $313
// the chip and its formula are unsourced: known words give known clocks
class CentrisDotClock : public Dafb::SerialClock {
public:
    static constexpr unsigned kWordBits = 46;
    // the load sequence's own bits, not frequency
    static constexpr uint64_t kLoadBits = (uint64_t(0x0108) << 30);

    struct Known { uint64_t word; double hz; const char* monitor; };
    // the rom's monitor records and their dot clocks (GMFH ch. 12; LC 475/605 DN)
    static constexpr Known kKnown[] = {
        {centrisClockWord(0x1C05, 0x8190, 0x6700), 30'240'000.0, "13-inch RGB"},
        {centrisClockWord(0x2C05, 0x8130, 0x3F00), 25'175'000.0, "VGA"},
        {centrisClockWord(0x2C05, 0x01A0, 0x7E00), 57'283'200.0, "Portrait"},
        {centrisClockWord(0x1C05, 0x40A0, 0x7A00), 15'667'200.0, "12-inch RGB"},
        {centrisClockWord(0x3C04, 0x0040, 0x0400), 80'000'000.0, "19-inch RGB"},
        {centrisClockWord(0x1C04, 0x0040, 0x1400), 100'000'000.0, "21-inch RGB"},
        {centrisClockWord(0x1C04, 0x80A0, 0x3600), 36'000'000.0, "SVGA (56 Hz)"},
    };

    void write(unsigned offset, uint32_t value) override {
        if (offset == kShiftOffset) {
            shift_ = ((shift_ << 1) | (value & 1u)) & ((uint64_t(1) << kWordBits) - 1u);
        } else if (offset == kLatchOffset) {
            const uint64_t w = shift_ & ~kLoadBits;
            if (w != latched_) {
                latched_ = w;
                hz_ = 0;
                for (const Known& k : kKnown)
                    if (k.word == w) hz_ = k.hz;
                if (hz_ == 0) {
                    char text[96];
                    std::snprintf(text, sizeof text, "unknown dot clock word $%012llX: no clock",
                                  static_cast<unsigned long long>(w));
                    Log::info("video", text);
                }
            }
        }
    }
    double frequencyHz() const override { return hz_; }

private:
    static constexpr unsigned kShiftOffset = 0x00;  // `$300`, the byte at `$303`
    static constexpr unsigned kLatchOffset = 0x10;  // `$310`, the byte at `$313`
    uint64_t shift_ = 0;
    uint64_t latched_ = ~uint64_t(0);
    double hz_ = 0;
};

// the centris 610 and 650, february 1993
// new ICs: MEMC, IOSB, Kiwi (DN ch. 2)
class MacintoshCentris {
public:
    // the five boards (Quadra 610/650 DN; DN)
    enum class Board { Centris610, Centris650, Quadra610, Quadra650, Quadra800 };
    Board board() const { return board_; }
    bool isCentris610() const { return board_ == Board::Centris610; }
    // the 610's low-profile board: two simms, slot $E, no soft power
    bool lowProfile() const { return board_ == Board::Centris610 || board_ == Board::Quadra610; }
    Hertz cpuClock() const { return cpuClock_; }

    // --- DN figure 2-4 and the rom's base table for decoder $0D ---
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;
    static constexpr Address kVia1Base = 0x50000000;
    static constexpr Address kVia2Base = 0x50002000;
    static constexpr Address kEthernetRomBase = 0x50008000;
    static constexpr Address kSonicBase = 0x5000A000;
    static constexpr Address kSccBase = 0x5000C000;
    static constexpr Address kMemcBase = 0x5000E000;
    static constexpr Address kScsiBase = 0x50010000;
    // the sound's version, the rom's exact compare
    static constexpr uint8_t kBatmanVersion = 0xB0;
    // the 53C96's DACK window, as the quadra 700's
    static constexpr Address kScsiDack = 0x100;
    // the iosb's pseudo-dma cycle: 3 clocks to 25 MHz, 4 at 33, 5 at 40 (apple's
    // equates; the dafb ii ers gives 3 to 5 for the same 53c96 interface)
    static constexpr Hertz kThreeClockPdmaUpTo = 25'000'000;
    static constexpr Hertz kFourClockPdmaUpTo = 33'333'334;
    static constexpr unsigned pseudoDmaClocks(Hertz bus) {
        return bus <= kThreeClockPdmaUpTo ? 3u : bus <= kFourClockPdmaUpTo ? 4u : 5u;
    }
    static constexpr Address kSoundBase = 0x50014000;
    static constexpr Address kAdbBase = 0x50016000;
    static constexpr Address kIosbBase = 0x50018000;
    static constexpr Address kSwimBase = 0x5001E000;
    static constexpr Address kKiwiBase = 0x50028000;
    // the rom's base table, index 26
    static constexpr Address kVramBase = 0xF9000000;
    static constexpr Address kDafbBase = 0xF9800000;
    enum Via2PortA : unsigned {
        kVia2Ethernet = 0, kVia2SlotC = 3, kVia2SlotD = 4, kVia2SlotE = 5, kVia2Video = 6,
    };
    // repeated images up to $54000000
    static constexpr Address kIoRepeat = 0xFC03E000;
    // the cpu id register: $A55A, then $2BAD (derived from the records)
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    static constexpr uint32_t kCpuId = 0xA55A2BAD;

    // 20 and 25 MHz (DN ch. 2)
    static constexpr Hertz kCpuClock610 = 20'000'000;
    static constexpr Hertz kCpuClock650 = 25'000'000;
    // 33.33 MHz for the quadra 800 and 650 (DN; the id lines)
    static constexpr Hertz kCpuClock33 = 33'333'333;
    static Hertz cpuClockFor(Board b) {
        switch (b) {
            case Board::Centris610: return kCpuClock610;
            case Board::Centris650:
            case Board::Quadra610: return kCpuClock650;
            case Board::Quadra650:
            case Board::Quadra800: break;
        }
        return kCpuClock33;
    }
    // VIA1 PA6, PA4, PA2, PA1 per board, and its gestalt value
    static uint8_t idLinesFor(Board b) {
        switch (b) {
            case Board::Centris610: return 0x40;
            case Board::Centris650: return 0x46;
            case Board::Quadra610: return 0x44;
            case Board::Quadra650: return 0x52;
            case Board::Quadra800: break;
        }
        return 0x12;
    }
    static const char* nameFor(Board b) {
        switch (b) {
            case Board::Centris610: return "Macintosh Centris 610";
            case Board::Centris650: return "Macintosh Centris 650";
            case Board::Quadra610: return "Macintosh Quadra 610";
            case Board::Quadra650: return "Macintosh Quadra 650";
            case Board::Quadra800: break;
        }
        return "Macintosh Quadra 800";
    }
    // the vias' clock, as every earlier macintosh's (GMFH ch. 4)
    static constexpr Hertz kIoClock = 15'667'200;
    static constexpr Hertz kViaClock = kIoClock / 20;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB on the board (DN table 1-1)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    // MEMC's banks on 64 MB boundaries, packed contiguous (DN ch. 4)
    // bank n's register at $04 + 4n: base in 4 MB units; top at $2C
    static constexpr unsigned kBanks = 10;
    static constexpr unsigned kBankRegister = 0x04;
    static constexpr unsigned kTopRegister = 0x2C;
    // register 0: interleave enables in bits 4-0, the chip's version in bits 11-9
    static constexpr uint32_t kMemcVersionMask = 0xE00;
    static constexpr uint32_t kMemcVersion1 = 0x200;
    static constexpr size_t kBankUnit = 4u * 1024u * 1024u;
    static constexpr unsigned kRamUnits = 256;  // $00000000-$3FFFFFFF in 4 MB units
    // 4 or 16 MB banks; 72-pin simms of 4 to 32 MB
    static constexpr size_t kSimmSizes[] = {32u << 20, 16u << 20, 8u << 20, 4u << 20};
    // 512 KB of vram, 1 MB with expansion (DN)
    static constexpr size_t kVramBytes = 512u * 1024u;
    static constexpr size_t kVramSizes[] = {512u * 1024u, 1024u * 1024u};

    // VIA1 port A: id lines (mask $56)
    // PA4:PA2 also index MEMC's refresh count by cpu clock
    enum Via1PortA : unsigned {
        kTestFixture = 0, kCpuId0 = 1, kCpuId1 = 2, kSync = 3, kCpuId2 = 4,
        kHeadSel = 5, kCpuId3 = 6, kSccWReq = 7,
    };
    enum Via1PortB : unsigned {
        kRtcData = 0, kRtcClk = 1, kRtcEnb = 2, kFdbInt = 3, kFdbSt0 = 4, kFdbSt1 = 5,
    };

    explicit MacintoshCentris(RomImage rom, size_t ramBytes = kSolderedRam,
                              size_t vramBytes = kVramBytes,
                              Board board = Board::Centris650)
        : board_(board),
          cpuClock_(cpuClockFor(board)),
          rom_(std::move(rom)),
          vram_("VRAM", vramBytes),
          machine_(nameFor(board), AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          fpu_(Mc68881::Variant::Mc68040),
          cpu_(machine_, M68000::Model::Mc68040) {
        // the 610 has an MC68LC040; the others an MC68040 (DN table 1-1)
        if (board != Board::Centris610) cpu_.attachFloatingPoint(fpu_);
        fitRam(ramBytes);
        memc_.onWrite([this](unsigned offset) {
            if (offset >= kBankRegister && offset <= kTopRegister) rebuildRamMap();
        });
        // the rom interleaves equal bank pairs on a version above 0 (Centris DN, "interleaved access")
        memc_.fixFirstRegister(kMemcVersionMask, kMemcVersion1);
        rebuildRamMap();
        cpuId_.value = kCpuId;
        configureClocks();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        switch (board_) {
            case Board::Centris610: return profileFor(MachineKind::MacintoshCentris610);
            case Board::Centris650: return profileFor(MachineKind::MacintoshCentris650);
            case Board::Quadra610: return profileFor(MachineKind::MacintoshQuadra610);
            case Board::Quadra650: return profileFor(MachineKind::MacintoshQuadra650);
            case Board::Quadra800: break;
        }
        return profileFor(MachineKind::MacintoshQuadra800);
    }
    Machine& machine() { return machine_; }
    Ram& ram() { return *banks_[0]; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Via& via1() { return via1_; }
    Via& via2() { return via2_; }
    LatchedRegisters& memc() { return memc_; }
    Ncr53c96& scsi() { return scsi_; }
    ScsiBus& scsiBus() { return scsiBus_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    Scc& scc() { return scc_; }
    Swim& swim() { return swim_; }
    Sonic& sonic() { return sonic_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack disconnects the speaker (IM III)
    void plugHeadphones(bool plugged) { asc_.setJackPlugged(plugged); }
    RealTimeClock& clockChip() { return rtc_; }
    FloppyDrive& internalDrive() { return internalDrive_; }
    Ram& vram() { return vram_; }
    AdbTransceiver& adb() { return adb_; }
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }
    const AdbMouse& adbMouse() const { return adbMouse_; }
    bool supplyOn() const { return supply_.on(); }
    void connectMonitor(const Monitor& m) { dafb_.connectMonitor(m); }
    Dafb& dafb() { return dafb_; }

    // an MC68040 in the 610's socket (DN table 1-1)
    void fitFpuCard(bool fitted) {
        if (isCentris610()) fitFloatingPoint(fitted);
    }
    // an MC68LC040 in the 650 or quadra 610 (DN ch. 4)
    void fitMc68Lc040(bool lc040) {
        if (board_ == Board::Centris650 || board_ == Board::Quadra610) fitFloatingPoint(!lc040);
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }

    // built-in ethernet is optional (DN table 1-1, ch. 2)
    void fitEthernet(bool fitted) {
        sonicPart_.fit(fitted);
        ethernetRomPart_.fit(fitted);
    }
    bool ethernetFitted() const { return sonicPart_.fitted(); }

    // this unit's station address, before power-on
    void setStationAddress(const std::array<uint8_t, 6>& station) {
        ethernetRom_.program(ethernetRomImage(station));
    }

    // nubus slots $C-$E, or the 610's one $E slot (DN ch. 2, 3)
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        const unsigned first = lowProfile() ? 0xEu : 0xCu;
        const unsigned count = lowProfile() ? 1u : 3u;
        cards_.fit(machine_, fits, first, count,
                   [this, first](unsigned i) -> Signal& { return slotIrqLine(first + i); });
    }
    NuBusCardSet& slotCards() { return cards_; }

    // what the frame buffer controller scans out; null in reset
    const uint8_t* screenPixels() const {
        if (dafb_.width() == 0 || (dafb_.registerAt(Dafb::kReset) & 1u)) return nullptr;
        // direct modes through the clut, 32 bits a pixel
        if (dafb_.bitsPerPixel() >= 16) {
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
        if (dafb_.bitsPerPixel() >= 16) return dafb_.width() * 4u;
        return (dafb_.registerAt(Dafb::kRowWords) & 0xFFFu) * 4u;
    }
    unsigned bitsPerPixel() const { return dafb_.bitsPerPixel() >= 16 ? 32u : dafb_.bitsPerPixel(); }
    const uint8_t* paletteForDepth() const {
        for (unsigned i = 0; i < 256; ++i) {
            const uint32_t c = dafb_.monitor().shown(dafb_.clutEntry(i));
            palette_[i * 3 + 0] = uint8_t(c >> 16);
            palette_[i * 3 + 1] = uint8_t(c >> 8);
            palette_[i * 3 + 2] = uint8_t(c);
        }
        return palette_.data();
    }

    void resetDevices() {
        cards_.reset();
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        memc_.reset(true);  memc_.reset(false);
        rebuildRamMap();
        iosb_.reset(true);  iosb_.reset(false);
        sonic_.reset(true); sonic_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        dafb_.reset(true);  dafb_.reset(false);
        asc_.reset();
        adb_.reset();
    }

    void powerOn() {
        resetDevices();
        cards_.start();
        // overlay at reset, as the quadra 700's MCU
        machine_.decoder().setMode(MapMode::Overlay);
        rtc_.start();
        adb_.start();
        machine_.setResetOutput([this] { resetDevices(); });
        fpu_.reset();
        cpu_.reset();
    }

private:
    void fitFloatingPoint(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }

    void configureClocks() {
        machine_.clock().addDomain(cpuClock_);
        machine_.clock().addDomain(kIoClock);
        machine_.clock().addDomain(rate::kScc);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(cpuClock_));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        configureWaitStates();
    }

    // an i/o bus access: 0.5 us, as the quadra 700
    // the floppy driver's polls need at least ~0.26 us
    static constexpr unsigned kIoBusAccessNanoseconds = 500;
    static constexpr unsigned kMc68040BusClocks = 2;
    unsigned ioBusAccessClocks() const {
        return unsigned((uint64_t(cpuClock_) * kIoBusAccessNanoseconds + 999'999'999u) /
                        1'000'000'000u);
    }
    void configureWaitStates() {
        const unsigned ioWaits = ioBusAccessClocks() - kMc68040BusClocks;
        const unsigned dackWaits = pseudoDmaClocks(cpuClock_) - kMc68040BusClocks;
        machine_.setWaitStates([this, ioWaits, dackWaits](const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            if ((a & 0xFC000000u) != kBlockIo) return 0u;
            const Address select = a & kIoRepeat;
            if (select == kMemcBase || select == kSonicBase) return 0u;
            if (select == kScsiBase && (a & kScsiDack)) return dackWaits;
            // the SCC's 2.2 us recovery (GMFH ch. 3, ch. 10)
            if (select == kSccBase)
                return ioWaits + sccRecovery_.holdOff(machine_, cpuClock_,
                                                      ioWaits + kMc68040BusClocks);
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
        ram.name = "RAM (MEMC)";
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

        // the frame buffer controller, as the quadra 700's DAFB (derived)
        DecodeRule vramRule;
        vramRule.name = "VRAM";
        vramRule.significant = 0xFF800000;
        vramRule.match = kVramBase;
        vramRule.select = static_cast<Address>(vram_.size() - 1);
        vramRule.modes = MapMode::Any;
        vramRule.device = &vram_;
        d.addRule(vramRule);
        DecodeRule dafbRule;
        dafbRule.name = "DAFB (MEMC)";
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
        io("VIA2", kVia2Base, &via2_, 0x1E00, Termination::Vpa, 1);
        io("Ethernet address PROM", kEthernetRomBase, &ethernetRomPart_, 0x1F, Termination::Dtack, 1);
        io("Sonic (DP83932)", kSonicBase, &sonicPart_, Sonic::kBlockBytes - 1u, Termination::Dtack, 4);
        io("SCC", kSccBase, &scc_, 0x0007, Termination::Dtack, 1);
        io("MEMC", kMemcBase, &memc_, LatchedRegisters::kBlockBytes - 1u, Termination::Dtack, 4);
        io("IOSB", kIosbBase, &iosb_, LatchedRegisters::kBlockBytes - 1u, Termination::Dtack, 4);
        {
            // the DACK window before the registers; 16-bit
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
        io("Sound (IOSB)", kSoundBase, &asc_, 0x1FFF, Termination::Dtack, 1);
        io("SWIM II (IOSB)", kSwimBase, &swim_, 0x1E00, Termination::Dtack, 1);
        // the IOSB's sound: batman, version $B0 (derived)
        AppleSoundChip::Variant batman;
        batman.version = kBatmanVersion;
        batman.fifoLevelBits = true;
        batman.secondFifoLevelBits = true;
        batman.soundInput = true;
        batman.recordRateBitInverted = true;
        // both channels to the speaker (apple's ProductInfo: SoundStereoMixing)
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
        via1_.attachPortB(kRtcData, rtcDataLine_);
        via1_.attachPortB(kRtcClk, rtcClockLine_);
        via1_.attachPortB(kRtcEnb, rtcEnableLine_);
        via1_.attachPortB(kFdbInt, adbInterruptLine_);
        via1_.attachPortB(kFdbSt0, adbState0Line_);
        via1_.attachPortB(kFdbSt1, adbState1Line_);
        via1_.attachCb1(adbClockLine_);
        via1_.attachCb2(adbDataLine_);
        via1_.attachCa2(oneSecondLine_);
        adb_.attachClock(adbClockLine_);
        adb_.attachData(adbDataLine_);
        adb_.attachState0(adbState0Line_);
        adb_.attachState1(adbState1Line_);
        adb_.attachInterrupt(adbInterruptLine_);
        adb_.addDevice(adbKeyboard_);
        adb_.addDevice(adbMouse_);
        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachData(rtcDataLine_);
        rtc_.attachOneSecond(oneSecondLine_);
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
        dafb_.attachClock(machine_.scheduler(), machine_.clock());
        dafb_.attachSerialClock(dotClock_);
        dafb_.fitAntelope();
        dafb_.attachScsiRequest([this] { return scsi_.dmaRequest(); });
        dafb_.connectMonitor(happymac::kMonitor13InchRgb);
        // VIA2 port A and CA1 as the quadra 700's; slots $C-$E on PA3-PA5
        via2_.attachPortA(kVia2Ethernet, ethernetIrqLine_);
        for (unsigned bit = 1; bit <= 2; ++bit) via2_.attachPortA(bit, slotLinesReleased_);
        via2_.attachPortA(kVia2SlotC, slotCIrqLine_);
        via2_.attachPortA(kVia2SlotD, slotDIrqLine_);
        via2_.attachPortA(kVia2SlotE, slotEIrqLine_);
        via2_.attachPortA(kVia2Video, videoIrqLine_);
        for (Signal* s : {&ethernetIrqLine_, &slotCIrqLine_, &slotDIrqLine_, &slotEIrqLine_,
                          &videoIrqLine_})
            s->observe([this](bool) { updateSlotOr(); });
        via2_.attachCa1(slotInterruptOr_);
        slotInterruptOrDriver_ = slotInterruptOr_.addDriver();
        updateSlotOr();
        dafb_.attachInterrupt(videoIrqLine_);
        sonic_.attachInterrupt(ethernetIrqLine_);
        // VIA2 port B and the CB lines as the quadra 700's (050-8020 sheet 22)
        via2_.attachPortB(7, verticalBlankLine_);
        via1_.attachCa1(verticalBlankLine_);
        via2_.attachCb1(ascInterruptLine_);
        asc_.attachInterrupt(ascInterruptLine_);
        via2_.attachCb2(scsiInterruptLine_);
        scsi_.attachInterrupt(scsiInterruptLine_, true);
        // DREQ on VIA2 CA2, its level not a latched edge: the rom, scsi
        // manager 4.3 (InitItt.c, wombat) and netbsd read IFR bit 0 as dreq now
        via2_.attachCa2(scsiRequestLine_);
        via2_.setCa2FlagFollowsLevel(true);
        scsi_.attachDmaRequest(scsiRequestLine_, false);
        via2_.attachPortB(2, powerOffLine_);
        if (!lowProfile()) supply_.attachPowerOff(powerOffLine_);
        via2_.attachPortB(kConfigData, configDataLine_);
        via2_.attachPortB(kConfigClock, configClockLine_);
        via2_.attachPortB(kConfigLatch, configLatchLine_);
        configClockLine_.observe([this](bool level) {
            if (level) dfac_.clock(configDataLine_.level());
        });
        configLatchLine_.observe([this](bool level) {
            if (level) dfac_.latch();
        });
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateSlotOr() {
        const bool any = !ethernetIrqLine_.level() || !slotCIrqLine_.level() ||
                         !slotDIrqLine_.level() || !slotEIrqLine_.level() ||
                         !videoIrqLine_.level();
        slotInterruptOr_.drive(slotInterruptOrDriver_, !any);
    }

    // GMFH ch. 3's mapping: VIA1 1, VIA2 2, SCC 4
    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (via2_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        cpu_.setInterruptLevel(level);
    }

    // the ethernet prom, as the quadra 700's
    static constexpr std::array<uint8_t, 6> kStationAddress = {0x08, 0x00, 0x07, 0x00, 0x00, 0x01};
    static std::vector<uint8_t> ethernetRomImage(const std::array<uint8_t, 6>& station = kStationAddress) {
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

    // the cpu id register, read only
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

    // banks: the board's first, then simms, largest first
    void fitRam(size_t total) {
        const unsigned simmSlots = lowProfile() ? 2u : 4u;
        const auto simms = [simmSlots](size_t rest, std::array<size_t, 4>& out) {
            unsigned used = 0;
            for (size_t s : kSimmSizes)
                while (rest >= s && used < simmSlots) { out[used++] = s; rest -= s; }
            return rest == 0;
        };
        std::array<size_t, 4> fitted{};
        size_t board = kSolderedRam;
        if (board_ == Board::Quadra800) {
            board = 2 * kSolderedRam;
            if (total < board || !simms(total - board, fitted)) fitted = {};
        } else if (total < board || !simms(total - board, fitted)) {
            fitted = {};
            if (!lowProfile() && total >= 2 * kSolderedRam && simms(total - 2 * kSolderedRam, fitted))
                board = 2 * kSolderedRam;
            else { fitted = {}; board = kSolderedRam; }
        }
        banks_[0] = std::make_unique<Ram>("RAM bank 0 (logic board)", kSolderedRam);
        if (board > kSolderedRam) banks_[1] = std::make_unique<Ram>("RAM bank 1 (logic board)", kSolderedRam);
        for (unsigned k = 0; k < simmSlots; ++k) {
            const size_t s = fitted[k];
            if (s == 0) continue;
            const bool twoSided = s == (8u << 20) || s == (32u << 20);
            const size_t bank = twoSided ? s / 2 : s;
            banks_[2 + 2 * k] = std::make_unique<Ram>("RAM (SIMM)", bank);
            if (twoSided) banks_[3 + 2 * k] = std::make_unique<Ram>("RAM (SIMM)", bank);
        }
    }

    // which bank answers each 4 MB
    void rebuildRamMap() {
        std::array<unsigned, kBanks> base{};
        for (unsigned n = 0; n < kBanks; ++n)
            base[n] = memc_.registerAt(kBankRegister + 4u * n) & 0xFFu;
        const uint32_t topRegister = memc_.registerAt(kTopRegister) & 0xFFu;
        const unsigned top = topRegister ? topRegister : kRamUnits;
        unitBank_.fill(-1);
        for (unsigned n = 0; n < kBanks; ++n) {
            if (!banks_[n]) continue;
            unsigned end = top;
            for (unsigned m = 0; m < kBanks; ++m)
                if (base[m] > base[n] && base[m] < end) end = base[m];
            for (unsigned u = base[n]; u < end && u < kRamUnits; ++u) {
                if (unitBank_[u] >= 0) continue;  // the lower bank number answers
                unitBank_[u] = int8_t(n);
                unitOffset_[u] = size_t(u - base[n]) * kBankUnit % banks_[n]->size();
            }
        }
    }

    struct RamDecode : Device {
        MacintoshCentris& mac;
        std::string name_ = "RAM (MEMC)";
        explicit RamDecode(MacintoshCentris& m) : mac(m) {}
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
    LatchedRegisters memc_{"MEMC"};
    LatchedRegisters iosb_{"IOSB"};
    Sonic sonic_{"Sonic"};
    Rom ethernetRom_{"Ethernet address PROM", ethernetRomImage()};
    OptionalPart sonicPart_{"Sonic (DP83932)", sonic_};
    OptionalPart ethernetRomPart_{"Ethernet address PROM", ethernetRom_};
    DsackResponder emptyBank_{"RAM (no bank)"};
    RamDecode ramDecode_{*this};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    // no external floppy port (DN)
    FloppyDrive noDrive_{"no drive", false, false, false};
    // the IOSB's SWIM2 (DN ch. 2)
    Swim swim_{"SWIM II", machine_, 9u, internalDrive_, noDrive_, Swim::Generation::Swim2};
    RealTimeClock rtc_{"RTC", machine_};
    ScsiBus scsiBus_;
    Ncr53c96 scsi_{"SCSI", scsiBus_, cpuClock_, 4};
    // the DACK window: one dma transfer per cycle, held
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
    Scc scc_{"SCC", 1u};
    SccRecovery sccRecovery_;
    AdbTransceiver adb_{"ADB", machine_};
    AppleSoundChip asc_{"ASC"};
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;
    CentrisDotClock dotClock_;
    Dafb dafb_{"DAFB (MEMC)"};
    mutable std::vector<uint32_t> resolved_;
    mutable std::array<uint8_t, 256u * 3u> palette_{};

    // each board's id lines: PA1, PA2, PA4, PA6
    Signal& cpuId0Line_ = machine_.addSignal("CPU.ID0", Combine::Exclusive, (idLinesFor(board_) >> kCpuId0) & 1u);
    Signal& cpuId1Line_ = machine_.addSignal("CPU.ID1", Combine::Exclusive, (idLinesFor(board_) >> kCpuId1) & 1u);
    Signal& cpuId2Line_ = machine_.addSignal("CPU.ID2", Combine::Exclusive, (idLinesFor(board_) >> kCpuId2) & 1u);
    Signal& cpuId3Line_ = machine_.addSignal("CPU.ID3", Combine::Exclusive, (idLinesFor(board_) >> kCpuId3) & 1u);
    Signal& testFixtureLine_ = machine_.addSignal("PA0 (test fixture)", Combine::WiredAnd, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    Signal& adbClockLine_ = machine_.addSignal("ADB clock", Combine::WiredAnd, true);
    Signal& adbDataLine_ = machine_.addSignal("ADB data", Combine::WiredAnd, true);
    Signal& adbState0Line_ = machine_.addSignal("ADB.ST0", Combine::Exclusive, true);
    Signal& adbState1Line_ = machine_.addSignal("ADB.ST1", Combine::Exclusive, true);
    Signal& adbInterruptLine_ = machine_.addSignal("/ADB.INT", Combine::WiredAnd, true);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& ethernetIrqLine_ = machine_.addSignal("/ETHERNET.IRQ", Combine::WiredAnd, true);
    Signal& videoIrqLine_ = machine_.addSignal("/VIDEO.IRQ", Combine::WiredAnd, true);
    Signal& slotLinesReleased_ = machine_.addSignal("VIA2 PA1-PA2 (released)", Combine::WiredAnd, true);
    Signal& slotCIrqLine_ = machine_.addSignal("/NMRQ.C", Combine::WiredAnd, true);
    Signal& slotDIrqLine_ = machine_.addSignal("/NMRQ.D", Combine::WiredAnd, true);
    Signal& slotEIrqLine_ = machine_.addSignal("/NMRQ.E", Combine::WiredAnd, true);
    // slot $C-$E's /NMRQ line
    Signal& slotIrqLine(unsigned slot) {
        return slot == 0xC ? slotCIrqLine_ : slot == 0xD ? slotDIrqLine_ : slotEIrqLine_;
    }
    NuBusCardSet cards_;
    Signal& slotInterruptOr_ = machine_.addSignal("slot interrupt", Combine::WiredAnd, true);
    int slotInterruptOrDriver_ = 0;
    Signal& verticalBlankLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive);
    Signal& ascInterruptLine_ = machine_.addSignal("SND IRQ*", Combine::WiredAnd, true);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI IRQ*", Combine::WiredAnd, true);
    Signal& scsiRequestLine_ = machine_.addSignal("SCSI DREQ", Combine::Exclusive, false);
    Signal& powerOffLine_ = machine_.addSignal("POWEROFF*", Combine::Exclusive, true);
    static constexpr unsigned kConfigLatch = 0;   ///< VIA2 PB0, CONFIGLE
    static constexpr unsigned kConfigData = 3;    ///< VIA2 PB3, CONFIGDATA
    static constexpr unsigned kConfigClock = 4;   ///< VIA2 PB4, CONFIGCLK
    Signal& configDataLine_ = machine_.addSignal("CONFIGDATA", Combine::Exclusive, true);
    Signal& configClockLine_ = machine_.addSignal("CONFIGCLK", Combine::Exclusive, true);
    Signal& configLatchLine_ = machine_.addSignal("CONFIGLE", Combine::Exclusive, true);
    Dfac dfac_;
    PowerSupply supply_{machine_};
    Mc68881 fpu_;
    M68000 cpu_;
};

// the centris 610: low-profile, MC68LC040 at 20 MHz
class MacintoshCentris610 : public MacintoshCentris {
public:
    explicit MacintoshCentris610(RomImage rom, size_t ramBytes = kSolderedRam,
                                 size_t vramBytes = kVramBytes)
        : MacintoshCentris(std::move(rom), ramBytes, vramBytes, Board::Centris610) {}
};

// the centris 650: MC68040 at 25 MHz
class MacintoshCentris650 : public MacintoshCentris {
public:
    explicit MacintoshCentris650(RomImage rom, size_t ramBytes = kSolderedRam,
                                 size_t vramBytes = kVramBytes)
        : MacintoshCentris(std::move(rom), ramBytes, vramBytes, Board::Centris650) {}
};

// the quadra 610: the 610's board at 25 MHz
class MacintoshQuadra610 : public MacintoshCentris {
public:
    explicit MacintoshQuadra610(RomImage rom, size_t ramBytes = kSolderedRam,
                                size_t vramBytes = kVramBytes)
        : MacintoshCentris(std::move(rom), ramBytes, vramBytes, Board::Quadra610) {}
};

// the quadra 650: the 650's board at 33 MHz
class MacintoshQuadra650 : public MacintoshCentris {
public:
    explicit MacintoshQuadra650(RomImage rom, size_t ramBytes = kSolderedRam,
                                size_t vramBytes = kVramBytes)
        : MacintoshCentris(std::move(rom), ramBytes, vramBytes, Board::Quadra650) {}
};

// the quadra 800: a minitower, 8 MB, 33.33 MHz
class MacintoshQuadra800 : public MacintoshCentris {
public:
    explicit MacintoshQuadra800(RomImage rom, size_t ramBytes = 2 * kSolderedRam,
                                size_t vramBytes = kVramBytes)
        : MacintoshCentris(std::move(rom), ramBytes, vramBytes, Board::Quadra800) {}
};

}  // namespace happymac
