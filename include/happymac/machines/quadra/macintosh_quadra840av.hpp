// macintosh_quadra840av.hpp - the quadra 840av and centris 660av
// references: Macintosh Quadra 840AV and Macintosh Centris 660AV Developer Note ("DN"); their Service Sources; Centris 660AV schematic 051-0124-A; Apple's ROM source (UniversalTables.a, PSCEqu.a, HardwarePrivateEqu.a, MaceEqu.a, NewAgeDrvr.a)

#pragma once

#include <array>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/developer.hpp"
#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/video/civic.hpp"
#include "happymac/cpu/dsp/dsp3210.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/network/mace.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/controllers/psc.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/devices/expansion/muni.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/floppy/new_age.hpp"
#include "happymac/devices/controllers/ymca.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// an MC68040 at 40 or 25 MHz with the ymca, psc, muni, civic, sebastian (DN ch. 2)
// curio (mace, 53C94, scc), new age, cuda, singer and a DSP3210; one rom
// the i/o map is the rom source's CycloneDecoderTable
class MacintoshQuadra840avFamily {
public:
    enum class Board { Quadra840av, Centris660av };
    Board board() const { return board_; }
    Hertz cpuClock() const { return board_ == Board::Quadra840av ? kCpuClock : kCentrisCpuClock; }

    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;
    // the i/o decode compares A31-A28 and A17-A10, as the centris
    static constexpr Address kIoCompare = 0xF003FC00;
    static constexpr Address kVia1Base = 0x50000000;
    static constexpr Address kVia2Base = 0x50002000;
    static constexpr Address kSccBase = 0x50004000;
    static constexpr Address kScsiBase = 0x50018000;
    // mace: a byte register every 16 bytes (MaceEqu.a)
    static constexpr Address kMaceBase = 0x5001C000;
    // a receive buffer: 8 status bytes, 8 fill, the packet; 2048 bytes (Mace.a)
    static constexpr uint32_t kMaceReceiveBufferBytes = 2048;
    static constexpr uint32_t kMaceFrameOffset = 16;
    // the ethernet address prom (MACEecfg.r)
    static constexpr Address kEthernetPromBase = 0x50008000;
    static constexpr Address kNewAgeBase = 0x5002A000;
    static constexpr Address kMuniBase = 0x50030000;
    static constexpr Address kYmcaBase = 0x50030400;
    static constexpr Address kSebastianBase = 0x50030800;
    static constexpr Address kPscBase = 0x50031000;
    static constexpr Address kCivicBase = 0x50036000;
    // endeavor, or the 660av's clifton at the same address
    static constexpr Address kEndeavorBase = 0x5002E000;
    // vram at $50100000, inside the i/o block (VideoInfoCyclone)
    // 1 MB standard (their Service Sources)
    static constexpr Address kVramBase = 0x50100000;
    static constexpr size_t kVramBytes = 1024u * 1024u;
    // the 840av's second megabyte with the vram simms (DN ch. 2)
    static constexpr size_t kVramExpandedBytes = 2u * kVramBytes;
    // the cpu id register: $A55A2830 (UniversalEqu.a)
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    static constexpr uint32_t kCpuId = 0xA55A2830;
    // the ymca's supplemental id: $F the 840av, $B the 660av
    static constexpr unsigned kYmcaId840av = 0xF;
    static constexpr unsigned kYmcaId660av = 0xB;

    // BClk 40 or 25 MHz (DN table 2-2)
    static constexpr Hertz kCpuClock = 40'000'000;
    static constexpr Hertz kCentrisCpuClock = 25'000'000;
    // C16M 15.6672 MHz; the vias at its twentieth (DN table 2-2)
    static constexpr Hertz kIoClock = 15'667'200;
    static constexpr Hertz kViaClock = kIoClock / 20;
    // C25M 25 MHz for scsi (DN table 2-2)
    static constexpr Hertz kScsiClock = 25'000'000;
    static constexpr Hertz kCudaClock = Egret::kFastHz;
    static constexpr size_t kRomSize = 2u * 1024u * 1024u;
    static constexpr size_t kMb = 1024u * 1024u;
    // the 660av: 4 MB soldered, two simm slots (DN ch. 2)
    static constexpr size_t kCentrisSolderedRam = 4 * kMb;
    // up to 16 MB a bank (DN ch. 2)
    static constexpr size_t kLargestBank = 16 * kMb;

    // cuda's link through VIA1 PB3-PB5 (VIA1InitCyclone)
    enum Via1PortB : unsigned { kTreq = 3, kByteAck = 4, kTip = 5 };
    // cuda's pins as the 630's
    enum CudaPortA : unsigned {
        kCudaShutdownEnable = 0, kCudaPowerKey = 2, kCudaPa4 = 4, kCudaAdbIn = 6, kCudaAdbOut = 7,
    };
    enum CudaPortB : unsigned {
        kCudaPowerSense = 0, kCudaTreq = 1, kCudaByteAck = 2, kCudaTip = 3,
        kCudaViaClock = 4, kCudaViaData = 5, kCudaIicData = 6, kCudaIicClock = 7,
    };
    enum CudaPortC : unsigned { kCudaReset = 3 };

    MacintoshQuadra840avFamily(RomImage rom, size_t ramBytes, std::vector<uint8_t> cudaRom,
                               Board board, size_t vramBytes = kVramBytes)
        : board_(board),
          rom_(std::move(rom)),
          machine_(board == Board::Quadra840av ? "Macintosh Quadra 840AV" : "Macintosh Centris 660AV",
                   AddressDecoder::Unmapped::BusError),
          romDevice_("ROM", rom_.bytes()),
          ymca_("YMCA", board == Board::Quadra840av ? kYmcaId840av : kYmcaId660av),
          vram_("VRAM", vramBytes == kVramExpandedBytes ? kVramExpandedBytes : kVramBytes),
          cuda_(std::move(cudaRom)),
          fpu_(Mc68881::Variant::Mc68040),
          cpu_(machine_, M68000::Model::Mc68040) {
        fitRam(ramBytes);
        cpuId_.value = kCpuId;
        cpu_.attachFloatingPoint(fpu_);
        configureClocks();
        configureDecoder();
        configureWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(board_ == Board::Quadra840av ? MachineKind::MacintoshQuadra840AV
                                                       : MachineKind::MacintoshCentris660AV);
    }
    Machine& machine() { return machine_; }
    Ram& ram() { return *banks_[0]; }
    M68000& cpu() { return cpu_; }
    const RomImage& rom() const { return rom_; }
    Via& via1() { return via1_; }
    Psc& psc() { return psc_; }
    Ymca& ymca() { return ymca_; }
    Ncr53c96& scsi() { return scsi_; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    Scc& scc() { return scc_; }
    // the internal superdrive on new age's ENBL0; nothing on ENBL1
    FloppyDrive& internalDrive() { return internalDrive_; }
    NewAge& newAge() { return newAge_; }
    Egret& egret() { return cuda_; }
    // cuda runs ahead between its port writes (exact); off to compare against
    void setMicrocontrollerRunAhead(bool on) { cuda_.setRunAhead(on); }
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
    bool supplyOn() const { return supply_.on(); }

    void resetDevices() {
        cards_.reset();
        via1_.reset(true);  via1_.reset(false);
        ymca_.reset(true);  ymca_.reset(false);
        civic_.reset(true); civic_.reset(false);
        muni_.reset(true);  muni_.reset(false);
        newAge_.reset(true); newAge_.reset(false);
        sebastian_.reset(true); sebastian_.reset(false);
        psc_.reset();
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        mace_.reset(true);  mace_.reset(false);
        updateInterruptLines();
    }

    void powerOn() {
        resetDevices();
        cards_.start();
        // the mca maps rom at 0 until its first access (DN ch. 2)
        machine_.decoder().setMode(MapMode::Overlay);
        machine_.setResetOutput([this] { resetDevices(); });
        cpu_.holdInReset(true);
        fpu_.reset();
        cuda_.reset();
        cuda_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(kCudaClock));
        keyboardReadyAt_ = machine_.scheduler().now() +
                           Tick(machine_.clock().masterRate() / 1000u * kBatteryBeforeKeyMs);
        startSixtyHertz();
    }
    // cuda's cold start is long over when the power key is pressed
    static constexpr unsigned kBatteryBeforeKeyMs = 500;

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

    // the codec's output, for the host
    PscSound& codec() { return psc_.sound(); }
    Civic& civic() { return civic_; }
    Sebastian& sebastian() { return sebastian_; }
    Ram& vram() { return vram_; }
    // the built-in ethernet, for a cable
    Mace& mace() { return mace_; }
    // the DSP3210
    Dsp3210& dsp() { return dsp_; }
    // a unit's own address in its prom
    void setStationAddress(const std::array<uint8_t, 6>& station) {
        ethernetProm_.program(ethernetPromImage(station));
    }
    void connectMonitor(const Monitor& m) { civic_.connectMonitor(m); }
    // fit nubus cards before power-on: slots $C-$E, the 660av $C alone (DN ch. 2)
    // an empty slot ends in muni's bus error
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        const unsigned count = board_ == Board::Quadra840av ? 3u : 1u;
        cards_.fit(machine_, fits, kFirstNuBusSlot, count,
                   [this](unsigned i) -> Signal& { return *slotIrqLines_[i]; });
        // the 660av's muni is on the adapter a card needs
        if (board_ == Board::Centris660av && cards_.occupied(kFirstNuBusSlot)) addMuniRule();
    }
    NuBusCardSet& slotCards() { return cards_; }
    static constexpr unsigned kFirstNuBusSlot = 0xC;

    // civic's frame through sebastian's clut; null while casio is stopped
    const uint8_t* screenPixels() const {
        resolved_ = civic_.frame(vram_.data(), vram_.size());
        return resolved_.empty() ? nullptr : reinterpret_cast<const uint8_t*>(resolved_.data());
    }
    unsigned screenWidth() const { return civic_.width(); }
    unsigned screenHeight() const { return civic_.height(); }
    unsigned rowBytes() const { return civic_.width() * 4u; }
    unsigned bitsPerPixel() const { return 32u; }

private:
    void configureClocks() {
        machine_.clock().addDomain(cpuClock());
        machine_.clock().addDomain(kIoClock);
        machine_.clock().addDomain(kCudaClock);
        machine_.clock().addDomain(kScsiClock);
        machine_.clock().addDomain(rate::kScc);
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(cpuClock()));
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        configureWaitStates();
    }

    // a device behind the psc: 0.5 us less the 68040's two clocks (GMFH ch. 4)
    // the psc's own registers and the cpu-bus devices are not charged
    static constexpr unsigned kIoBusAccessNanoseconds = 500;
    // psc via2 cell: 261 BClk, via1 128 (derived from apple's floppy driver)
    // format bound from NewAgeDrvr.a; via1 keeps the read bound for cuda
    static constexpr unsigned kPscVia2AccessBusClocks = 261;
    static constexpr unsigned kPscVia1AccessBusClocks = 128;
    static constexpr unsigned kMc68040BusClocks = 2;
    enum class IoPath { None, Bus, PscVia1, PscVia2 };
    static IoPath ioPath(Address a) {
        if ((a & 0xF0000000u) != kBlockIo) return IoPath::None;
        const unsigned megabyte = (a >> 20) & 0xFu;
        if (megabyte == 1 || megabyte == 2) return IoPath::None;  // vram
        switch (a & 0x0003E000u) {
            case kVia1Base - kBlockIo:
                return IoPath::PscVia1;
            case kVia2Base - kBlockIo:
                return IoPath::PscVia2;
            case kSccBase - kBlockIo:
            case kScsiBase - kBlockIo:
            case kMaceBase - kBlockIo:
            case kNewAgeBase - kBlockIo:
                return IoPath::Bus;
            default:
                return IoPath::None;
        }
    }
    // one scsi dma word: a 53C94 access over the i/o bus
    void scheduleScsiDma() {
        if (scsiDmaPending_) return;
        if (!scsi_.dmaRequest()) return;
        PscScsiChannel& ch = psc_.scsiChannel();
        if (!ch.ready(true) && !ch.ready(false)) return;
        scsiDmaPending_ = true;
        const Tick wordTicks =
            Tick(double(machine_.clock().masterRate()) * kIoBusAccessNanoseconds / 1e9);
        machine_.scheduler().scheduleAfter(wordTicks, [this] {
            scsiDmaPending_ = false;
            moveScsiDmaWord();
            scheduleScsiDma();
        }, "PSC SCSI DMA");
    }
    void moveScsiDmaWord() {
        if (!scsi_.dmaRequest()) return;
        PscScsiChannel& ch = psc_.scsiChannel();
        if (ch.ready(true)) {
            const uint16_t w = scsi_.dmaReadWord();
            ch.toMemory(uint8_t(w >> 8));
            ch.toMemory(uint8_t(w));
        } else if (ch.ready(false)) {
            uint8_t hi = 0, lo = 0;
            ch.fromMemory(hi);
            ch.fromMemory(lo);
            scsi_.dmaWriteWord(uint16_t((hi << 8) | lo));
        }
    }

    void configureWaitStates() {
        const unsigned ioWaits =
            unsigned((uint64_t(cpuClock()) * kIoBusAccessNanoseconds + 999'999'999u) /
                     1'000'000'000u) - kMc68040BusClocks;
        const unsigned via1Waits = kPscVia1AccessBusClocks - kMc68040BusClocks;
        const unsigned via2Waits = kPscVia2AccessBusClocks - kMc68040BusClocks;
        machine_.setWaitStates([ioWaits, via1Waits, via2Waits](const BusCycle& cycle) -> unsigned {
            switch (ioPath(cycle.address)) {
                case IoPath::PscVia1: return via1Waits;
                case IoPath::PscVia2: return via2Waits;
                case IoPath::Bus: return ioWaits;
                default: return 0u;
            }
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
        ram.name = "RAM (YMCA)";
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

        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/AVEC)";
        autovectorRule.significant = 0xFFFFFFF0;
        autovectorRule.match = 0xFFFFFFF0;
        autovectorRule.select = 0x0000000E;
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);

        auto io = [this](const char* name, Address base, Address span, Device* device, Address select,
                         Termination how, unsigned portBytes) {
            addIoRule(name, base, span, device, select, how, portBytes);
        };
        // vram first: its megabytes are inside the i/o block
        // an unfitted second megabyte ends with nothing driven
        auto vramMb = [&](const char* name, Address base, Device* device, Address offset) {
            DecodeRule r;
            r.name = name;
            r.significant = 0xFFF00000u;
            r.match = base;
            r.select = 0x000FFFFFu;
            r.deviceOffset = offset;
            r.modes = MapMode::Any;
            r.device = device;
            d.addRule(r);
        };
        vramMb("VRAM", kVramBase, &vram_, 0);
        if (vram_.size() == kVramExpandedBytes)
            vramMb("VRAM (second megabyte)", kVramBase + 0x100000u, &vram_, 0x100000u);
        else
            vramMb("VRAM (second megabyte, not fitted)", kVramBase + 0x100000u, &noVram_, 0);
        io("VIA1 (PSC)", kVia1Base, 0x2000, &via1_, 0x1E00, Termination::Vpa, 1);
        io("VIA2 (PSC)", kVia2Base, 0x2000, &psc_.via2(), 0x1FFF, Termination::Dtack, 1);
        io("SCC (Curio)", kSccBase, 0x2000, &scc_, 0x0007, Termination::Dtack, 1);
        io("SCSI (Curio 53C94)", kScsiBase, 0x2000, &scsi_, 0x00F0, Termination::Dtack, 1);
        // new age: A2-A0 on address lines 6-8
        io("New Age", kNewAgeBase, 0x2000, &newAge_, 0x01C0, Termination::Dtack, 1);
        io("YMCA", kYmcaBase, 0x400, &ymca_, 0x3FF, Termination::Dtack, 4);
        // the address prom: a byte every $10, the whole block answers (derived)
        io("Ethernet address PROM", kEthernetPromBase, 0x2000, &ethernetProm_, 0x7F,
           Termination::Dtack, 1);
        // mace's 32 registers on A8-A4
        io("MACE", kMaceBase, 0x2000, &mace_, 0x01F0, Termination::Dtack, 1);
        // the psc's registers run past $50F32000 (PSCEqu.a)
        io("PSC", kPscBase, 0x1000, &pscLow_, 0x0FFF, Termination::Dtack, 4);
        io("PSC (DMA sets)", kPscBase + 0x1000, 0x1000, &pscHigh_, 0x0FFF, Termination::Dtack, 4);
        io("Civic", kCivicBase, 0x1000, &civic_, 0x07FF, Termination::Dtack, 4);
        io("Sebastian", kSebastianBase, 0x400, &sebastian_, 0x3F, Termination::Dtack, 1);
        // the 660av's clifton plus at endeavor's address; every write clocks it
        if (board_ == Board::Quadra840av)
            io("Endeavor", kEndeavorBase, 0x400, &endeavor_, 0x3F, Termination::Dtack, 1);
        else
            io("Clifton", kEndeavorBase, 0x400, &clifton_, 0x3F, Termination::Dtack, 1);
        // muni on the 840av's board; the 660av's comes with its nubus adapter
        if (board_ == Board::Quadra840av) addMuniRule();
    }

    void addMuniRule() {
        addIoRule("MUNI", kMuniBase, Muni::kBlockBytes, &muni_, Muni::kBlockBytes - 1u,
                  Termination::Dtack, 4);
    }

    void addIoRule(const char* name, Address base, Address span, Device* device, Address select,
                   Termination how, unsigned portBytes) {
        DecodeRule r;
        r.name = name;
        r.significant = kIoCompare & ~(span - 1u);
        r.match = base;
        r.select = select;
        r.modes = MapMode::Any;
        r.device = device;
        r.termination = how;
        r.portBytes = portBytes;
        machine_.decoder().addRule(r);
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
            put(kCudaPa4, false);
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
        // the pull-up is on main +5 V: SHUTDOWN_ENABLE high only with the supply on
        pfwLine_.setIdleLevel(supply_.on());
        supply_.observe([this](bool on) {
            cuda_.inputChanged();  // its power sense pin
            pfwLine_.setIdleLevel(on);
        });
        // a pin cuda read changing first rewinds its run-ahead
        for (Signal* line : {&adbLine_, &pfwLine_, &keyboardPowerLine_, &byteAckLine_, &tipLine_,
                             &shiftClockLine_, &shiftDataLine_, &iicDataLine_, &iicClockLine_, &resetLine_})
            line->observe([this](bool) { cuda_.inputChanged(); });
        cuda_.setRunAhead(true);
        // the adb wire is the chip's alone: its traffic is quiet
        cuda_.setUnseenBits(0, uint8_t(1u << kCudaAdbIn | 1u << kCudaAdbOut));
        adbWire_.setQuiet(true);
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

        // VIA1 port A: vSync and the scc mux, no id bits; released high
        for (unsigned bit = 0; bit < 8; ++bit) via1_.attachPortA(bit, portALinesReleased_);
        via1_.attachPortB(kTreq, treqLine_);
        via1_.attachPortB(kByteAck, byteAckLine_);
        via1_.attachPortB(kTip, tipLine_);
        via1_.attachCb1(shiftClockLine_);
        via1_.attachCb2(shiftDataLine_);
        via1_.attachCa1(sixtyHertzLine_);
        internalDrive_.setSelfRegulating(true);

        scc_.attachInterrupt(sccInterrupt_);
        scc_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.attachInterrupt(scsiInterruptLine_, true);

        // the psc's interrupt sources (PSCEqu.a)
        psc_.attachLevelSource(4, Psc::kL4SccA, [this] { return scc_.channelInterruptPending(Scc::kChannelA); });
        psc_.attachLevelSource(4, Psc::kL4SccB, [this] { return scc_.channelInterruptPending(Scc::kChannelB); });
        psc_.attachLevelSource(6, Psc::kL6SccA, [this] { return scc_.channelInterruptPending(Scc::kChannelA); });
        psc_.attachLevelSource(6, Psc::kL6SccB, [this] { return scc_.channelInterruptPending(Scc::kChannelB); });
        // bit 3 is the 53C94's IRQ, bit 0 its DREQ (derived from apple's code)
        psc_.attachVia2Source(Psc::kScsi0, [this] { return scsi_.dmaRequest(); });
        psc_.attachVia2Source(Psc::kScsi3, [this] { return !scsiInterruptLine_.level(); });
        // sound dma reads ram or rom (DN ch. 2)
        psc_.sound().attach(machine_.scheduler(), machine_.clock(),
                            [this](uint32_t a, unsigned bytes) { return uint32_t(machine_.read(a, bytes)); });
        // civic's vbl is slot 0's
        psc_.attachSlotLine(6, [this] { return civic_.vblRequest(); });
        // bits 3-5: slots $C-$E's /NMRQ (PSCEqu.a)
        for (unsigned i = 0; i < slotIrqLines_.size(); ++i) {
            psc_.attachSlotLine(3 + i, [this, i] { return !slotIrqLines_[i]->level(); });
            slotIrqLines_[i]->observe([this](bool) { updateInterruptLines(); });
        }

        // new age: INT on VIA2 bit 5, data on the psc's channel 3
        newAge_.attachDrive(0, &internalDrive_);
        newAge_.attachDrive(1, nullptr);
        newAge_.onInterruptChange([this] { updateInterruptLines(); });
        psc_.attachVia2Source(Psc::kFdc, [this] { return newAge_.interruptRequest(); });
        psc_.fdcChannel().attach(
            [this](uint32_t a, uint8_t v) { machine_.write(a, 1, v); },
            [this](uint32_t a) { return uint8_t(machine_.read(a, 1)); });
        newAge_.attachDma([this](uint8_t v) { return psc_.fdcChannel().toMemory(v); },
                          [this](uint8_t& v) { return psc_.fdcChannel().fromMemory(v); });
        psc_.attachLevelSource(4, Psc::kDma, [this] { return psc_.dmaStatus() != 0; });

        // mace behind the psc: level 3, receive channel 1, transmit channel 2
        mace_.attachClock(machine_.scheduler(), machine_.clock());
        mace_.onInterruptChange([this] { updateInterruptLines(); });
        psc_.attachLevelSource(3, Psc::kMace, [this] { return mace_.interruptRequest(); });
        auto memoryWrite = [this](uint32_t a, uint8_t v) { machine_.write(a, 1, v); };
        auto memoryRead = [this](uint32_t a) { return uint8_t(machine_.read(a, 1)); };
        psc_.maceReceiveChannel().attach(memoryWrite, memoryRead);
        psc_.maceTransmitChannel().attach(memoryWrite, memoryRead);
        psc_.maceReceiveChannel().onProgrammed([this] { updateInterruptLines(); });
        psc_.maceTransmitChannel().onProgrammed([this] {
            mace_.pullTransmit();
            updateInterruptLines();
        });
        mace_.attachReceive([this](const std::vector<uint8_t>& frame,
                                   const std::array<uint8_t, 4>& status) {
            std::vector<uint8_t> image(kMaceFrameOffset, 0);
            for (unsigned i = 0; i < 4; ++i) image[2 * i] = image[2 * i + 1] = status[i];
            image.insert(image.end(), frame.begin(), frame.end());
            const bool taken = psc_.maceReceiveChannel().frameToMemory(image, kMaceReceiveBufferBytes);
            updateInterruptLines();
            return taken;
        });
        mace_.attachTransmit([this](uint8_t& v, bool& endOfFrame) {
            auto& channel = psc_.maceTransmitChannel();
            if (!channel.ready(false)) return false;
            endOfFrame = channel.remaining() == 1;
            const bool moved = channel.fromMemory(v);
            if (endOfFrame) updateInterruptLines();
            return moved;
        });

        // the 53C94's dma on the psc's channel 0, 16 bits (DN table 2-10)
        scsi_.setWordDma(true);
        scsi_.attachDmaRequest(scsiDmaRequestLine_, false);
        psc_.scsiChannel().attach(
            [this](uint32_t a, uint8_t v) { machine_.write(a, 1, v); },
            [this](uint32_t a) { return uint8_t(machine_.read(a, 1)); });
        scsiDmaRequestLine_.observe([this](bool) {
            updateInterruptLines();
            scheduleScsiDma();
        });
        psc_.scsiChannel().onProgrammed([this] { scheduleScsiDma(); });

        // the DSP3210's pins (the 660av schematic's dsp sheet)
        // BIO5-6 pulled up, BIO7 down: processor mode at reset
        dsp_.setBioInputs(kDspBioPulledUp);
        dsp_.attachBus(Dsp3210::Bus{
            [this](uint32_t a, unsigned bytes, uint32_t& v, unsigned& clocks) {
                Termination how = Termination::Dtack;
                v = uint32_t(machine_.read(a, bytes, &how));
                clocks = kDspReadClocks;
                traceDspAccess('R', a, bytes, v, how == Termination::Berr);
                return how != Termination::Berr;
            },
            [this](uint32_t a, unsigned bytes, uint32_t v, unsigned& clocks) {
                clocks = kDspWriteClocks;
                const bool berr = machine_.write(a, bytes, BusData(v)) == Termination::Berr;
                traceDspAccess('W', a, bytes, v, berr);
                return !berr;
            }});
        dsp_.setInterruptPin(0, true);
        dsp_.onInterruptAcknowledge([this](unsigned n) {
            if (n == 1) psc_.sound().acknowledgeFrame();
        });
        dsp_.onBioChange([this] {
            if (dspTrace_ && dsp_.instructions() >= dspTraceFrom_)
                std::fprintf(dspTrace_, "# %llu bioc $%02X bio $%02X at %.6f s\n",
                             static_cast<unsigned long long>(dsp_.instructions()),
                             unsigned(dsp_.bioDirections()), unsigned(dsp_.bioOutputs()),
                             double(machine_.scheduler().now()) / double(machine_.clock().masterRate()));
            const bool level = dspToHostLevel();
            if (level != dspToHostWas_) psc_.latchRequest(5, Psc::kDspToHost);
            dspToHostWas_ = level;
            updateInterruptLines();
        });
        psc_.sound().onDspLines([this] { updateDspLines(); });
        // an instrument: HAPPYMAC_DSP_TRACE=FILE traces the dsp
        // _FROM the first instruction, _LIMIT how many (200,000)
        if (const char* path = developerSetting("HAPPYMAC_DSP_TRACE")) {
            dspTrace_ = std::fopen(path, "w");
            const char* limit = developerSetting("HAPPYMAC_DSP_TRACE_LIMIT");
            dspTraceLeft_ = limit ? std::strtoull(limit, nullptr, 0) : 200000u;
            const char* from = developerSetting("HAPPYMAC_DSP_TRACE_FROM");
            dspTraceFrom_ = from ? std::strtoull(from, nullptr, 0) : 0u;
            // HAPPYMAC_DSP_TRACE_REGS=1: the registers too
            dspTraceRegisters_ = developerSetting("HAPPYMAC_DSP_TRACE_REGS") != nullptr;
            if (dspTrace_) {
                dsp_.onInstruction([this](uint32_t a, uint32_t w) {
                    if (!dspTraceLeft_ || dsp_.instructions() < dspTraceFrom_) return;
                    --dspTraceLeft_;
                    std::fprintf(dspTrace_, "%llu %08X %08X %s\n",
                                 static_cast<unsigned long long>(dsp_.instructions()), a, w,
                                 Dsp3210::disassemble(w, a).c_str());
                    if (dspTraceRegisters_) {
                        std::fprintf(dspTrace_, "   ");
                        for (unsigned n = 1; n < 23; ++n) std::fprintf(dspTrace_, " r%u=%X", n, dsp_.reg(n));
                        std::fprintf(dspTrace_, "\n");
                    }
                    if (!dspTraceLeft_) std::fflush(dspTrace_);
                });
                dsp_.onOnChipWrite([this](uint32_t a, unsigned bytes, uint32_t v) {
                    traceDspAccess('w', a, bytes, v, false);
                });
            }
        }
        psc_.makeLatched(5, Psc::kDspToHost);
        psc_.attachLevelSource(5, Psc::kFrameOverrun, [this] { return psc_.sound().frameOverrun(); });
        psc_.attachVia2Source(Psc::kSoundFrame, [this] { return psc_.sound().hostFrameFlag(); });

        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
        scsiInterruptLine_.observe([this](bool) { updateInterruptLines(); });
    }

    // the dsp's CKI: 200/3 or 55.5 MHz, run in slices (DN table 2-2)
    double dspClock() const { return board_ == Board::Quadra840av ? 200e6 / 3.0 : 55.5e6; }
    static constexpr unsigned kDspSliceClocks = 256;
    // a dsp access: a read 9 CKI, a write 8 (DN table 2-3)
    static constexpr unsigned kDspReadClocks = 9, kDspWriteClocks = 8;
    // BIO5 and BIO6 pulled up, BIO7 pulled down (RP89)
    static constexpr uint8_t kDspBioPulledUp = 0x60;
    static constexpr unsigned kDspToHostBio = 0;  // BIO0, /DSP2HOST
    // /DSP2HOST: the psc latches each change (derived); released high
    bool dspToHostLevel() const {
        if (!((dsp_.bioDirections() >> kDspToHostBio) & 1u)) return true;
        return (dsp_.bioOutputs() >> kDspToHostBio) & 1u;
    }
    void traceDspAccess(char kind, uint32_t a, unsigned bytes, uint32_t v, bool berr) {
        if (!dspTrace_ || !dspTraceLeft_ || dsp_.instructions() < dspTraceFrom_) return;
        std::fprintf(dspTrace_, "  %c%u $%08X = $%0*X%s\n", kind, bytes, a, int(2 * bytes), v,
                     berr ? " bus error" : "");
    }
    void updateDspLines() {
        if (dspTrace_ && dspTraceLeft_)
            std::fprintf(dspTrace_, "# %llu RESTN %d IR1N %d overrun %d at %.6f s\n",
                         static_cast<unsigned long long>(dsp_.instructions()),
                         int(psc_.sound().dspResetHigh()), int(!psc_.sound().frameRequest()),
                         int(psc_.sound().frameOverrun()),
                         double(machine_.scheduler().now()) / double(machine_.clock().masterRate()));
        dsp_.setResetPin(psc_.sound().dspResetHigh());
        dspToHostWas_ = dspToHostLevel();  // reset makes BIO0 an input
        dsp_.setInterruptPin(1, !psc_.sound().frameRequest());
        updateInterruptLines();
        wakeDsp();
    }
    void wakeDsp() {
        if (dspEvent_ || dsp_.sleeping()) return;
        dspEvent_ = machine_.scheduler().scheduleAfter(dspSliceTicks(), [this] { runDsp(); }, "DSP3210");
    }
    Tick dspSliceTicks() {
        return Tick(double(machine_.clock().masterRate()) * kDspSliceClocks / dspClock() + 0.5);
    }
    void runDsp() {
        dspEvent_ = 0;
        dspOwed_ += double(dspSliceTicks()) * dspClock() / double(machine_.clock().masterRate());
        if (dspOwed_ > 0) dspOwed_ -= double(dsp_.run(uint64_t(dspOwed_ + 1.0)));
        if (dsp_.sleeping()) {
            dspOwed_ = 0;
            return;
        }
        wakeDsp();
    }

    // the 60.15 Hz on VIA1 CA1: C16M / 260,480 (derived)
    static constexpr unsigned kSixtyHertzDivisor = 260'480;
    void startSixtyHertz() {
        if (sixtyHertzRunning_) return;
        sixtyHertzRunning_ = true;
        const Tick half = Tick(double(machine_.clock().masterRate()) * kSixtyHertzDivisor /
                               double(kIoClock) / 2.0);
        std::function<void()> tick;
        tick = [this, half] {
            sixtyHertzHigh_ = !sixtyHertzHigh_;
            sixtyHertzLine_.drive(sixtyHertzDriver_, sixtyHertzHigh_);
            machine_.scheduler().scheduleAfter(half, [this] { sixtyHertzTick_(); }, "60.15 Hz");
        };
        sixtyHertzTick_ = tick;
        machine_.scheduler().scheduleAfter(half, [this] { sixtyHertzTick_(); }, "60.15 Hz");
    }

    void updateInterruptLines() {
        unsigned level = psc_.requestedLevel();
        if (level == 0 && via1_.interruptRequest().level()) level = 1;
        cpu_.setInterruptLevel(level);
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

    // the banks: largest first; the 660av's soldered 4 MB as bank 0
    void fitRam(size_t total) {
        unsigned bank = 0;
        size_t left = total;
        if (board_ == Board::Centris660av) {
            banks_[bank] = std::make_unique<Ram>("RAM bank 0 (logic board)", kCentrisSolderedRam);
            ++bank;
            left = total > kCentrisSolderedRam ? total - kCentrisSolderedRam : 0;
        }
        for (; bank < Ymca::kBanks && left >= kMb; ++bank) {
            size_t size = kLargestBank;
            while (size > left) size /= 2;
            char label[48];
            std::snprintf(label, sizeof label, "RAM bank %u (SIMM)", bank);
            banks_[bank] = std::make_unique<Ram>(label, size);
            left -= size;
        }
        for (unsigned n = 0; n < Ymca::kBanks; ++n) ymca_.fitBank(n, banks_[n].get());
    }

    // ram space through the ymca: an empty unit drives nothing
    struct RamDecode : Device {
        MacintoshQuadra840avFamily& mac;
        std::string name_ = "RAM (YMCA)";
        explicit RamDecode(MacintoshQuadra840avFamily& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        uint8_t* lineAt(Address a, bool write) override {
            const unsigned unit = unsigned(a / Ymca::kChunk);
            const int bank = mac.ymca_.bankFor(unit);
            Ram* r = bank < 0 ? nullptr : mac.ymca_.dram(unsigned(bank));
            return r ? r->lineAt(Address((mac.ymca_.offsetFor(unit) + a % Ymca::kChunk) % r->size()), write)
                     : nullptr;
        }
        void access(BusCycle& c, Address a) override {
            const unsigned unit = unsigned(a / Ymca::kChunk);
            const int bank = mac.ymca_.bankFor(unit);
            Ram* r = bank < 0 ? nullptr : mac.ymca_.dram(unsigned(bank));
            if (!r) { mac.emptyBank_.access(c, 0); return; }
            r->access(c, (mac.ymca_.offsetFor(unit) + a % Ymca::kChunk) % r->size());
        }
    };

    // the psc's block as two decode rules
    struct PscWindow : Device {
        Psc& psc;
        unsigned bias;
        std::string name_;
        PscWindow(Psc& p, unsigned b, std::string n) : psc(p), bias(b), name_(std::move(n)) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override { psc.registers().access(c, bias + (a & 0xFFFu)); }
    };

    const Board board_;
    RomImage rom_;
    Machine machine_;
    std::array<std::unique_ptr<Ram>, Ymca::kBanks> banks_;
    Rom romDevice_;
    Ymca ymca_;
    VpaResponder autovector_{"autovector"};
    CpuIdRegister cpuId_;
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Psc psc_{[this] { updateInterruptLines(); }};
    PscWindow pscLow_{psc_, 0x0000, "PSC"};
    PscWindow pscHigh_{psc_, 0x1000, "PSC (DMA sets)"};
    DsackResponder emptyBank_{"RAM (no bank)"};
    Ram vram_{"VRAM", kVramBytes};
    DsackResponder noVram_{"VRAM (not fitted)"};
    Sebastian sebastian_{"Sebastian"};
    Endeavor endeavor_{"Endeavor", [this] { return ymca_.clockSelect(); }};
    Clifton clifton_{"Clifton", [this] { return ymca_.clockSelect(); }};
    Muni muni_{"MUNI"};
    Civic civic_{"Civic", machine_, sebastian_,
                 [this] { return board_ == Board::Quadra840av ? endeavor_.frequencyHz()
                                                              : clifton_.frequencyHz(); },
                 [this] { updateInterruptLines(); }};
    mutable std::vector<uint32_t> resolved_;
    RamDecode ramDecode_{*this};
    FloppyDrive internalDrive_{"internal drive", true, true, true};
    NewAge newAge_{"New Age", machine_};
    ScsiBus scsiBus_;
    // the prom's contents: the sonic quadras' layout (MaceEnet.a)
    // the default address: apple's block, serial 1
    static constexpr std::array<uint8_t, 6> kStationAddress = {0x08, 0x00, 0x07, 0x00, 0x00, 0x01};
    static std::vector<uint8_t> ethernetPromImage(const std::array<uint8_t, 6>& kStation) {
        auto reverse = [](uint8_t b) {
            uint8_t r = 0;
            for (unsigned i = 0; i < 8; ++i) r = uint8_t((r << 1) | ((b >> i) & 1u));
            return r;
        };
        std::array<uint8_t, 8> prom{};
        uint8_t sum = 0;
        for (unsigned i = 0; i < 6; ++i) sum ^= (prom[i] = reverse(kStation[i]));
        prom[6] = 0x00;
        prom[7] = uint8_t(0xFF ^ sum);
        std::vector<uint8_t> image(0x80);
        for (unsigned k = 0; k < image.size(); ++k) image[k] = prom[k >> 4];
        return image;
    }
    Rom ethernetProm_{"Ethernet address PROM", ethernetPromImage(kStationAddress)};
    Mace mace_{"MACE"};
    Dsp3210 dsp_;
    Scheduler::Handle dspEvent_ = 0;
    std::FILE* dspTrace_ = nullptr;
    unsigned long long dspTraceLeft_ = 0, dspTraceFrom_ = 0;
    double dspOwed_ = 0;
    bool dspToHostWas_ = true;  // /DSP2HOST's level, for its edges
    bool dspTraceRegisters_ = false;
    Ncr53c96 scsi_{"SCSI", scsiBus_, kScsiClock, 4};
    Signal& scsiDmaRequestLine_ = machine_.addSignal("SCSI DREQ", Combine::Exclusive, false);
    bool scsiDmaPending_ = false;
    Scc scc_{"SCC", 1u};
    Egret cuda_;
    Signal& iicDataLine_ = machine_.addSignal("IIC_Data", Combine::WiredAnd, true);
    int iicDataDriver_ = iicDataLine_.addDriver();
    Signal& iicClockLine_ = machine_.addSignal("IIC_Clk", Combine::WiredAnd, true);
    int iicClockDriver_ = iicClockLine_.addDriver();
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
    Tick keyboardReadyAt_ = 0;
    Tick lastKeyAt_ = 0;
    uint32_t pendingSeconds_ = 0;
    bool hasPendingSeconds_ = false;
    std::vector<uint8_t> pendingPram_;
    Signal& portALinesReleased_ = machine_.addSignal("VIA1 port A (released)", Combine::WiredAnd, true);
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& scsiInterruptLine_ = machine_.addSignal("SCSI_IRQ*", Combine::WiredAnd, true);
    Signal& sixtyHertzLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive, true);
    int sixtyHertzDriver_ = sixtyHertzLine_.addDriver();
    bool sixtyHertzHigh_ = true;
    bool sixtyHertzRunning_ = false;
    std::function<void()> sixtyHertzTick_;
    std::array<Signal*, 3> slotIrqLines_{&machine_.addSignal("/NMRQ.C", Combine::WiredAnd, true),
                                         &machine_.addSignal("/NMRQ.D", Combine::WiredAnd, true),
                                         &machine_.addSignal("/NMRQ.E", Combine::WiredAnd, true)};
    NuBusCardSet cards_;
    Signal& pfwLine_ = machine_.addSignal("SHUTDOWN_ENABLE", Combine::Exclusive, true);
    int pfwDriver_ = 0;
    PowerSupply supply_{machine_, false};
    Mc68881 fpu_;
    M68000 cpu_;
};

// the quadra 840av: 40 MHz, three nubus slots, all ram on simms
class MacintoshQuadra840AV : public MacintoshQuadra840avFamily {
public:
    // 1 MB, or 2 MB with the vram simms (DN ch. 2)
    static constexpr size_t kVramSizes[] = {kVramBytes, kVramExpandedBytes};

    MacintoshQuadra840AV(RomImage rom, size_t ramBytes = 8 * kMb, std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra840avFamily(std::move(rom), ramBytes, std::move(cudaRom), Board::Quadra840av) {}
    MacintoshQuadra840AV(RomImage rom, size_t ramBytes, std::vector<uint8_t> cudaRom, unsigned)
        : MacintoshQuadra840AV(std::move(rom), ramBytes, std::move(cudaRom)) {}
    MacintoshQuadra840AV(RomImage rom, size_t ramBytes, size_t vramBytes, std::vector<uint8_t> cudaRom)
        : MacintoshQuadra840avFamily(std::move(rom), ramBytes, std::move(cudaRom), Board::Quadra840av,
                                     vramBytes) {}
};

// the centris 660av: 25 MHz, 4 MB on the board
class MacintoshCentris660AV : public MacintoshQuadra840avFamily {
public:
    MacintoshCentris660AV(RomImage rom, size_t ramBytes = kCentrisSolderedRam, std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra840avFamily(std::move(rom), ramBytes, std::move(cudaRom), Board::Centris660av) {}
    MacintoshCentris660AV(RomImage rom, size_t ramBytes, std::vector<uint8_t> cudaRom, unsigned)
        : MacintoshCentris660AV(std::move(rom), ramBytes, std::move(cudaRom)) {}
};

}  // namespace happymac
