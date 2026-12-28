// power_macintosh_6100.hpp - the power macintosh 6100 (pdm)
// references: Power Macintosh Computers Developer Note (1994, "DN") ch. 2; PowerPC 601 User's Manual; Apple's ROM source (UniversalTables.a InfoPDM, HMCDecoderTable, VIA1InitPDM; UniversalEqu.a; AMICEqu.a)

#pragma once

#include <algorithm>
#include <cstring>
#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/developer.hpp"
#include "happymac/core/log.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/cpu/ppc/ppc601.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/adb/egret.hpp"
#include "happymac/devices/controllers/amic.hpp"
#include "happymac/devices/controllers/hmc.hpp"
#include "happymac/devices/controllers/l2_cache.hpp"
#include "happymac/devices/expansion/hpv_card.hpp"
#include "happymac/devices/expansion/bart.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/floppy/swim3.hpp"
#include "happymac/devices/network/mace.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/video/ariel.hpp"
#include "happymac/devices/sound/awacs.hpp"
#include "happymac/machines/powermac/power_mac_board.hpp"

namespace happymac {

// a 601 at 60 MHz on a 30 MHz bus, with the hmc, amic, curio, swim iii,
// awacs, ariel ii, bart and cuda (DN ch. 2)
class PowerMacintosh6100 : public PowerMacBoard {
public:
    // --- the physical map (DN table 2-5) ---
    static constexpr uint32_t kRomBase = 0x40000000;
    static constexpr uint32_t kRomAlias = 0xFF000000;
    static constexpr size_t kRomBytes = 4u * 1024u * 1024u;
    // the first 8 MB are soldered to the board (DN ch. 2)
    static constexpr size_t kSolderedRamBytes = 8u * 1024u * 1024u;
    // pairs of 72-pin simms, each pair banked side by side (DN ch. 4); every
    // filled pair holds the same simms, from the first socket pair on
    struct Simms {
        size_t simmBytes = 0;  // 0: no simms
        bool twoBanks = false;  // a double-sided simm
        unsigned pairs = 1;
    };

    // --- the pdm boards: the 6100, 7100 and 8100 (DN ch. 1-2, tables 1-2, 1-5, 2-2) ---
    struct Model {
        const char* name;
        uint32_t cpuId;  // the board's id straps in the low bits (DN table 1-5; 051-0333 sheet 12)
        Hertz cpuClock;
        unsigned busRatio;  // processor clocks a bus clock (the 601's pll; DN table 2-2, enhanced DN table 1-2)
        unsigned simmPairs;  // socket pairs
        // MEMFIX, the pair select from CPUAddr<26> and <28> (051-0333 sheet 8)
        bool pairSelect;
        // bart and nubus slots $B-$D on the board, the pds as slot $E (DN ch. 1; sheets 22, 23)
        bool nuBusOnBoard;
        // a 53CF96 on the amic's scsi b channel for the internal bus, curio's then
        // the external (051-0333 sheet 14; ROM source InfoPDMcoldFusion)
        bool fastScsi;
        // bart 21, slot-specific bursts (enhanced models DN table 1-3)
        bool bart21;
        // the 9150's fat amic, and with it nubus slot $A (9150 DN p. 7)
        Amic::Kind amic;
        // the cache simm offered (9150 DN p. 5; service source p. 3)
        uint32_t cacheSimmBytes;
    };
    static constexpr Model k6100{"Power Macintosh 6100", 0xA55A3010, 60'000'000, 2, 1, false, false, false, false,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};
    static constexpr Model k7100{"Power Macintosh 7100", 0xA55A3012, 66'000'000, 2, 2, true, true, false, false,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};
    static constexpr Model k8100{"Power Macintosh 8100", 0xA55A3013, 80'000'000, 2, 4, true, true, true, false,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};
    // the enhanced models: their base boards' ids, faster clocks (enhanced models DN tables 1-2, ch. 2);
    // the 8100s' bus is a third of the processor's: 33.3333 and 36.6667 MHz
    static constexpr Model k6100at66{"Power Macintosh 6100/66", 0xA55A3010, 66'000'000, 2, 1, false, false, false, false,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};
    static constexpr Model k7100at80{"Power Macintosh 7100/80", 0xA55A3012, 80'000'000, 2, 2, true, true, false, false,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};
    static constexpr Model k8100at100{"Power Macintosh 8100/100", 0xA55A3013, 100'000'000, 3, 4, true, true, true, true,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};
    static constexpr Model k8100at110{"Power Macintosh 8100/110", 0xA55A3013, 110'000'000, 3, 4, true, true, true, true,
                                   Amic::Kind::Amic, L2Cache::kSimmBytes};

    // the workgroup server 9150: the 8100's board in the quadra 950's case, id straps 100
    // (its DN tables 1, 2, 4)
    static constexpr Model k9150at80{"Workgroup Server 9150/80", 0xA55A3014, 80'000'000, 2, 4, true, true, true, false,
                                     Amic::Kind::Fat1, 512u * 1024};
    static constexpr Model k9150at120{"Workgroup Server 9150/120", 0xA55A3014, 120'000'000, 3, 4, true, true, true, true,
                                      Amic::Kind::Fat2, 1024u * 1024};

    // ticks a bus clock: whole processor clocks, so a third of 100 MHz stays exact
    Tick busTicks() { return machine_.clock().ticksPerCycle(model_.cpuClock) * model_.busRatio; }

    // --- i/o, from the rom source's HMCDecoderTable ---
    static constexpr uint32_t kVia1Base = 0x50F00000;
    static constexpr uint32_t kVia1Bytes = 0x2000;
    static constexpr uint32_t kSccBase = 0x50F04000;
    static constexpr uint32_t kSccBData = 0x4;  // bData (HardwareEqu.a)
    static constexpr uint32_t kSccAData = 0x6;  // aData (HardwareEqu.a)
    static constexpr uint32_t kMaceBase = 0x50F0A000;
    // the ethernet address prom (PDMMaceEqu.a AddrPROM)
    static constexpr uint32_t kEthernetPromBase = 0x50F08000;
    static constexpr uint32_t kScsiBase = 0x50F10000;
    static constexpr uint32_t kAwacsBase = Awacs::kBase;
    // the amic's EMMO pin, pulled up with no tester (051-0333 sheets 12, 21)
    static constexpr bool kEmmoLevel = true;
    // the amic's undecoded-address error: 40 us, 1 / 25,000 s (DN "Memory Management")
    static constexpr Tick kAddressErrorHz = 25'000;
    static constexpr uint32_t kSwim3Base = 0x50F16000;
    static constexpr unsigned kSwim3RegisterShift = 9;  // A9 up
    static constexpr uint32_t kVdacBase = 0x50F24000;
    static constexpr uint32_t kHmcBase = 0x50F40000;
    // the cpu id: $A55A, pdm's $30, model 000 on the 6100 (DN table 1-5)
    static constexpr uint32_t kCpuIdRegister = 0x5FFFFFFC;
    static constexpr uint32_t kCpuId = 0xA55A3010;

    // --- clocks (DN tables 2-2, 2-3); the 6100's processor and bus, the rest shared ---
    static constexpr Hertz kCpuClock = 60'000'000;
    static constexpr Hertz kBusClock = 30'000'000;

    PowerMacintosh6100(RomImage rom, std::vector<uint8_t> cudaRom)
        : PowerMacintosh6100(std::move(rom), std::move(cudaRom), Simms{0, false}) {}
    // the simms giving ramBytes beside the soldered 8 MB: one pair while a pair
    // holds it, else as few full pairs of 32 MB simms as hold it (DN ch. 4)
    static Simms simmsFor(size_t ramBytes) {
        if (ramBytes <= kSolderedRamBytes) return Simms{0, false};
        const size_t extra = ramBytes - kSolderedRamBytes;
        const unsigned pairs = unsigned(std::max<size_t>(1, (extra + kLargestPairBytes - 1) / kLargestPairBytes));
        const size_t simm = extra / (2 * pairs);
        return Simms{simm, simm > kLargestBankBytes, pairs};
    }
    static constexpr size_t kLargestBankBytes = 16u * 1024u * 1024u;
    static constexpr size_t kLargestPairBytes = 4 * kLargestBankBytes;
    PowerMacintosh6100(RomImage rom, std::vector<uint8_t> cudaRom, Simms simms, const Model& model = k6100)
        : PowerMacBoard(model.name, std::move(rom), std::move(cudaRom), model.cpuClock),
          model_(model) {
        cpuId_.value = model.cpuId;
        fitSimms(simms);
        configureClocks();
        configureDecoder();
        configureWiring();
        attachProcessor();
        if (model_.bart21) bart_.setId(Bart::kBart21Id);
        amic_.setKind(model_.amic);
        if (model_.nuBusOnBoard) decodeBart("BART");
    }

    Ram& ram() { return ram_; }
    Amic& amic() { return amic_; }
    Hmc& hmc() { return hmc_; }
    Scc& scc() { return scc_; }
    Mace& mace() { return mace_; }
    Ariel& ariel() { return ariel_; }
    // curio's bus: the only one on the 6100 and 7100, the external one on the 8100
    ScsiBus& scsiBus() { return scsiBus_; }
    // the 8100's internal bus on its 53CF96, or null
    ScsiBus* fastScsiBus() { return model_.fastScsi ? &scsiBusB_ : nullptr; }
    Ncr53c96& fastScsi() { return scsiB_; }
    Ncr53c96& scsi() { return scsi_; }

    // --- the cache simm: the hmc's l2 cache, 256 KB (DN ch. 2, 4) ---
    // fitted before power-on; its size pins are latched at reset (PDM ERS A.1 4.5)
    void fitCacheSimm(bool fitted) {
        l2_.fit(fitted ? model_.cacheSimmBytes : 0);
        hmc_.setCacheSizePins(l2_.sizePins());
    }
    bool cacheSimmFitted() const { return l2_.fitted(); }
    const L2Cache& l2Cache() const { return l2_; }

    // --- nubus: on the 6100 the adapter card in the pds slot, bart and one short slot,
    // $E (DN ch. 4); on the 7100 and 8100 bart on the board and slots $B-$D, the pds
    // being slot $E (DN ch. 1; ROM source NuBusInfoCFusion; 051-0333 sheets 22, 23) ---
    static constexpr unsigned kAdapterSlot = 0xE;
    static constexpr unsigned kFirstBoardSlot = 0xA, kBoardSlots = 4;
    // slot $A only with the fat amic that takes its interrupt
    unsigned firstBoardSlot() const { return model_.amic == Amic::Kind::Amic ? 0xB : 0xA; }
    static constexpr unsigned kPdsSlot = 0xE;
    // the vram expansion card in the pds, or null
    HpvCard* hpvCard() { return hpv_.get(); }
    const HpvCard* hpvCard() const { return hpv_.get(); }
    // cards before power-on; on the 6100 a card brings the adapter with it, an empty
    // adapter is not offered
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        if (adapterFitted_ && !model_.nuBusOnBoard) {
            for (const NuBusFit& f : fits) cards_.refuse(f.slot);
            return;
        }
        auto& d = machine_.decoder();
        const size_t before = d.rules().size();
        if (model_.nuBusOnBoard) {
            if (slotsFitted_) {
                for (const NuBusFit& f : fits) cards_.refuse(f.slot);
                return;
            }
            slotsFitted_ = true;
            // the pds, slot $E, takes the hpv card and nothing else here
            std::vector<NuBusFit> nuBus;
            for (const NuBusFit& f : fits) {
                const bool hpv = !f.declarationRom.empty() &&
                                 NuBusCard("probe", f.slot, f.declarationRom).boardId() == HpvCard::kBoardId;
                if (f.slot != kPdsSlot && !hpv) nuBus.push_back(f);
                else if (f.slot == kPdsSlot && hpv && !hpv_) fitHpvCard(f);
                else cards_.refuse(f.slot);
            }
            const unsigned first = firstBoardSlot();
            cards_.fit(machine_, nuBus, first, kFirstBoardSlot + kBoardSlots - first, [this, first](unsigned index) -> Signal& {
                return *nuBusIrqLine_[first - kFirstBoardSlot + index];
            });
            // the cards' spaces go ahead of the unassigned space
            while (unassignedRule_ + 1 < d.rules().size()) {
                const size_t last = d.rules().size() - 1;
                DecodeRule catchAll = d.rules()[unassignedRule_];
                d.replaceRule(unassignedRule_, d.rules()[last]);
                d.replaceRule(last, catchAll);
                unassignedRule_ = last;
            }
            return;
        }
        cards_.fit(machine_, fits, kAdapterSlot, 1, [this](unsigned) -> Signal& { return pdsIrqLine_; });
        if (d.rules().size() == before) return;
        decodeBart("BART (NuBus adapter card)");
    }
    // the 7100's card has 128K-deep chips, the 8100's 256K-deep (DN ch. 4, VRAM SIMMs)
    void fitHpvCard(const NuBusFit& f) {
        hpv_ = std::make_unique<HpvCard>("HPV Display Card", kPdsSlot, f.declarationRom, model_.fastScsi, f.vramSimms);
        if (f.monitor) hpv_->connectMonitor(*f.monitor);
        hpv_->onNotBuilt([this](const std::string& what) { stop(what); });
        hpv_->attachClock(machine_);
        hpv_->attachInterrupt(pdsIrqLine_);
        auto rule = [this](const char* name, Address significant, Address base, Address select, Device& device) {
            DecodeRule r;
            r.name = name;
            r.significant = significant;
            r.match = hpv_->slotBase() | base;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = &device;
            machine_.decoder().addRule(r);
        };
        rule("HPV VRAM", ~Address(HpvCard::kVramWindow - 1) & 0xFFFFFFFF, 0, HpvCard::kVramWindow - 1, hpv_->vram());
        // the registers and rom, in the slot's upper half
        rule("HPV card", 0xFF800000, 0x00800000, 0x00FFFFFF, *hpv_);
    }
    // bart's registers, decoded ahead of the unassigned space: that rule goes back last
    void decodeBart(const char* name) {
        auto& d = machine_.decoder();
        adapterFitted_ = true;
        DecodeRule r;
        r.name = name;
        r.significant = ~Address(Bart::kSpan);
        r.match = Bart::kBase;
        r.select = Bart::kSpan;
        r.modes = MapMode::Any;
        r.device = &bart_;
        DecodeRule catchAll = d.rules()[unassignedRule_];
        d.replaceRule(unassignedRule_, r);
        catchAll.name = "unassigned space";
        catchAll.significant = 0;
        catchAll.match = 0;
        catchAll.select = 0xFFFFFFFF;
        catchAll.device = &unassigned_;
        d.addRule(catchAll);
        unassignedRule_ = d.rules().size() - 1;
    }
    NuBusCardSet& slotCards() { return cards_; }
    // an on-board slot's /NMRQ, slot $B first
    Signal& nuBusIrqLine(unsigned slot) { return *nuBusIrqLine_[slot - kFirstBoardSlot]; }
    bool nuBusAdapterFitted() const { return adapterFitted_; }
    Bart& bart() { return bart_; }

    // --- the built-in video's picture ---
    // dram from the hmc's video origin, through ariel's clut (VideoInfoPDM)
    static constexpr unsigned kDepthBits[] = {1, 2, 4, 8, 16};
    // $RRGGBB per pixel; false when the monitor code or depth is not built
    bool screen(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        const Amic::VideoTiming* t = amic_.monitorTiming();
        const unsigned depthCode = amic_.videoDepth();
        if (!t || depthCode >= std::size(kDepthBits)) return false;
        width = t->imageDots;
        height = t->imageLines;
        rgb.assign(size_t(width) * height, 0);
        if (amic_.videoMode() & Amic::kVideoBlank) return true;
        const unsigned bits = kDepthBits[depthCode];
        const size_t rowBytes = size_t(width) * bits / 8;
        const uint32_t origin = hmc_.videoOrigin();
        const uint8_t* fb = ram_.data() + origin;
        // a monochrome monitor shows the blue gun as grey
        const Monitor& monitor = amic_.monitor();
        if (rowBytes * height > kSolderedRamBytes - origin) return false;
        for (unsigned y = 0; y < height; ++y) {
            const uint8_t* row = fb + y * rowBytes;
            for (unsigned x = 0; x < width; ++x) {
                uint32_t& out = rgb[size_t(y) * width + x];
                if (bits == 16) {
                    const unsigned v = unsigned(row[x * 2]) << 8 | row[x * 2 + 1];
                    out = monitor.shown((ariel_.colour(uint8_t((v >> 10) & 0x1F)) & 0xFF0000) |
                                        (ariel_.colour(uint8_t((v >> 5) & 0x1F)) & 0x00FF00) |
                                        (ariel_.colour(uint8_t(v & 0x1F)) & 0x0000FF));
                    continue;
                }
                const size_t bit = size_t(x) * bits;
                const unsigned p = (row[bit / 8] >> (8 - bits - bit % 8)) & ((1u << bits) - 1);
                out = monitor.shown(ariel_.colour(uint8_t((p << (8 - bits)) | ((1u << (8 - bits)) - 1))));
            }
        }
        return true;
    }
    Swim3& swim3() { return swim3Chip_; }
    FloppyDrive& floppyDrive() { return floppy_; }
    // the built-in video's frames, by its vbl
    uint64_t frameCount() const { return amic_.verticalBlanks(); }

private:
    void resetDevices() override {
        via1_.reset(true);
        via1_.reset(false);
        amic_.reset();
        scc_.reset(true);  // curio's Reset* (sheet 13)
        scc_.reset(false);
        mace_.reset(true);
        mace_.reset(false);
        scsi_.reset(true);
        scsi_.reset(false);
        if (model_.fastScsi) {
            scsiB_.reset(true);  // Scsi96Reset, from Reset* (sheet 14)
            scsiB_.reset(false);
        }
        ariel_.reset();
        swim3Chip_.reset(true);
        swim3Chip_.reset(false);
        hmc_.clearRegisters();
        l2_.invalidate();
        awacs_.clearRegisters();
        // the pds connector's /Reset is nubus /RESET through the adapter
        bart_.clearRegisters();
        cards_.reset();
        if (hpv_) hpv_->clearRegisters();
        unassigned_.timing = false;
    }
    void startSlots() override { cards_.start(); }
    Tick soundFrameTicks() override { return amic_.soundFrameTicks(); }
    bool soundRunning() override { return amic_.soundRunning(); }
    void nmiChanged(bool high) override { amic_.setSource(Amic::kNmi, !high); }
    uint8_t cudaBoardPins(unsigned port, uint8_t level) const override {
        return port == 0 ? uint8_t(level & ~(1u << kCudaPa4)) : level;
    }

    void configureClocks() {
        machine_.clock().addDomain(model_.cpuClock);
        machine_.clock().addDomain(kIoClock);
        machine_.clock().addDomain(kCudaClock);
        machine_.clock().addDomain(Amic::kSoundClock);
        machine_.clock().addDomain(kEthernetClock);
        machine_.clock().addDomain(kSccRtxcClock);
        if (model_.fastScsi) machine_.clock().addDomain(kFastScsiClock);
        scsiBus_.useScheduler(machine_.scheduler(),
                              Tick(double(machine_.clock().masterRate()) *
                                   double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        scsiBusB_.useScheduler(machine_.scheduler(),
                               Tick(double(machine_.clock().masterRate()) *
                                    double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBusB_.useClock(machine_.clock());
        unassigned_.limit = machine_.clock().masterRate() / kAddressErrorHz;
        machine_.setBusClockTicks(busTicks());
        machine_.setBusWatchdog(Machine::kNoWatchdog);
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
        // the 601 counts its pipeline's clocks; each is this many ticks
        instructionTicks_ = std::max<Tick>(1, machine_.clock().ticksPerCycle(model_.cpuClock) / fasterMultiplier_);
        // a via1 access waits for and takes a whole phase 2 (R6522 datasheet)
        machine_.setWaitStatesWhereTheyFall(true);
        machine_.setDirectMemory(true);
        machine_.setWaitStates([this](const BusCycle& c) {
            if ((c.address & ~Address(kVia1Bytes - 1)) == kVia1Base) {
                const Tick phase2 = machine_.clock().ticksPerCycle(kViaClock);
                const Tick bus = busTicks();
                const Tick wait = phase2 - machine_.scheduler().now() % phase2 + phase2;
                return unsigned((wait + bus - 1) / bus);
            }
            return 0u;
        });
        idleTicks_ = machine_.clock().masterRate() / 1'000'000u;  // 1 us
    }

    void configureDecoder() {
        auto& d = machine_.decoder();
        auto rule = [&](const char* name, Address significant, Address match, Address select,
                        Device* device, unsigned portBytes = 0, Address deviceOffset = 0) {
            DecodeRule r;
            r.name = name;
            r.significant = significant;
            r.match = match;
            r.select = select;
            r.deviceOffset = deviceOffset;
            r.modes = MapMode::Any;
            r.device = device;
            r.portBytes = portBytes;
            d.addRule(r);
        };
        // --- memory ---
        rule("RAM (HMC)", ~Address(Hmc::kDramDecodeBytes - 1), 0, Hmc::kDramDecodeBytes - 1, &dram_);
        // the rom repeats through its block: the rom source's 68k rom base is $4080_0000
        rule("ROM", 0xF0000000, kRomBase, kRomBytes - 1, &romDevice_);
        rule("ROM alias", 0xFF000000, kRomAlias, kRomBytes - 1, &romDevice_);
        // --- i/o ---
        rule("CPU ID", 0xFFFFFFFC, kCpuIdRegister, 0x3, &cpuId_);
        // via1: a register every $200 (DN figure 2-2: IER at $50F0_1C00)
        rule("VIA1", ~Address(kVia1Bytes - 1), kVia1Base, 0x1E00, &via1_, 1);
        rule("AMIC (pseudo VIA2)", 0xFFFFE000, Amic::kPseudoVia2Base, 0x1FFF, &amic_.pseudoVia2());
        rule("AMIC (interrupts)", 0xFFFFE000, Amic::kInterruptBase, 0x1FFF, &amic_.interrupts());
        // the dma registers run from $50F3_1000 past $50F3_2000 (AMICEqu.a)
        rule("AMIC (DMA)", 0xFFFFF000, Amic::kDmaBase, 0x0FFF, &amic_.dma());
        rule("AMIC (DMA, second page)", 0xFFFFF000, Amic::kDmaBase + 0x1000, 0x0FFF, &amic_.dma(), 0,
             0x1000);
        rule("SCC (Curio)", 0xFFFFE000, kSccBase, 0x1FFF, &sccWindow_);
        rule("MACE (Curio)", 0xFFFFE000, kMaceBase, 0x1FFF, &maceWindow_);
        // u6's A0-A4 on A4-A8: a byte every $10, 32 of them (051-0333 sheet 12)
        rule("Ethernet address PROM", 0xFFFFE000, kEthernetPromBase, kEthernetPromSpan - 1, &ethernetProm_, 1);
        rule("SCSI (Curio)", 0xFFFFE000, kScsiBase, 0x1FFF, &scsiWindow_);
        rule("AMIC (sound)", ~(Amic::kSoundLowBytes - 1), Amic::kSoundBase + Amic::kSoundLowWindow,
             Amic::kSoundLowBytes - 1, &amic_.soundLow());
        rule("AMIC (sound)", ~(Amic::kSoundBytes - 1), Amic::kSoundBase + Amic::kSoundWindow, Amic::kSoundBytes - 1,
             &amic_.sound());
        rule("AMIC (video)", 0xFFFFE000, Amic::kVideoBase, 0x1FFF, &amic_.video());
        rule("AMIC (diagnostic)", 0xFFFFE000, Amic::kDiagnosticBase, 0x1FFF, &amic_.diagnostic());
        rule("AWACS", 0xFFFFE000, kAwacsBase, 0x1FFF, &awacs_);
        rule("SWIM III", 0xFFFFE000, kSwim3Base, 0x1FFF, &swim3_);
        rule("Ariel II (VDAC)", 0xFFFFE000, kVdacBase, 0x1FFF, &vdac_);
        rule("HMC", 0xFFFF0000, kHmcBase, 0xFFFF, &hmc_);
        rule("I/O space", 0xF0000000, 0x50000000, 0x0FFFFFFF, &io_);
        unassignedRule_ = d.rules().size();
        rule("unassigned space", 0x00000000, 0x00000000, 0xFFFFFFFF, &unassigned_);
    }

    void configureWiring() {
        awacs_.setInputPins(kAwacsInputPins);
        amic_.setEmmo(kEmmoLevel);
        // a 13-inch rgb on the video connector, as the other machines start; amic().connectMonitor changes it
        amic_.connectMonitor(kMonitor13InchRgb);
        amic_.attachSound(machine_.scheduler(), machine_.clock().ticksPerCycle(Amic::kSoundClock),
                          [this](uint32_t a) { return dmaRead(a); });
        amic_.attachVideo(machine_.scheduler(), machine_.clock().masterRate());
        awacs_.attachFrameClock(machine_.scheduler(), [this] { return amic_.soundFrameTicks(); });
        // the amic's frames go out through awacs to the speaker
        amic_.onSoundFrame([this](uint32_t frame) { speakerFrame(frame); });
        // awacs's adc frames come back over the same serial link into memory
        amic_.attachSoundInput(
            [this](Tick from, Tick to) {
                const Awacs::Frame f = awacs_.adcFrame(from, to);
                return uint32_t(uint16_t(f.left)) << 16 | uint16_t(f.right);
            },
            [this](uint32_t a, uint32_t frame) {
                if (uint8_t* p = dmaBytes(a, Amic::kSoundFrameBytes, "to"))
                    for (unsigned i = 0; i < Amic::kSoundFrameBytes; ++i) p[i] = uint8_t(frame >> (24 - 8 * i));
            });
        wireCuda();

        // slot $E's interrupt, as the amic's SLOTIRQ2 (051-0333 sheet 12):
        // through the 6100's adapter bart, but straight from a 7100's or 8100's pds card
        const auto slotE = [this] {
            const bool gated = !model_.nuBusOnBoard && bart_.slotEInterruptOff();
            amic_.setSlotInterrupt(kAdapterSlot, !pdsIrqLine_.level() && !gated);
        };
        pdsIrqLine_.observe([slotE](bool) { slotE(); });
        bart_.onSlotEGate(slotE);
        bart_.onNuBusReset([this] { cards_.reset(); });
        // slots $C and $D on SLOTIRQ0/1, slot $B on the pin the 6100 has as EMMO
        // (051-0333 sheet 12; DN figure 2-2's SLT0 at bit 2)
        if (model_.nuBusOnBoard) {
            for (unsigned i = 0; i < kBoardSlots; ++i)
                nuBusIrqLine_[i]->observe([this, i](bool level) {
                    amic_.setSlotInterrupt(kFirstBoardSlot + i, !level);
                    if (kFirstBoardSlot + i == 0xB) amic_.setEmmo(level);
                });
        }

        // VIA1 port A: modem sync, head select, scc wait/request; released high
        for (unsigned bit = 0; bit < 8; ++bit) via1_.attachPortA(bit, portALinesReleased_);
        wireVia1ToCuda();
        // CA1's 60.15 Hz is the amic's own (DN figure 2-2)
        via1_.attachCa1(sixtyHertzLine_);
        tickSixtyHertz();
        // via1 is the amic's first source; the amic drives INT
        via1_.interruptRequest().observe([this](bool asserted) { amic_.setSource(Amic::kVia1, asserted); });
        // curio's SccIntA* and SccIntB* both go to the amic (sheets 12, 13): one source here
        scc_.attachInterrupt(sccInterrupt_);
        sccInterrupt_.observe([this](bool asserted) { amic_.setSource(Amic::kScc, asserted); });
        // the amic's address line above d/c drives curio's E/N#, the ESCC's extended space
        scc_.enableExtendedAddress();
        scc_.onNotBuilt([this](const std::string& what) { stop(what); });
        // curio's request pins to the amic's scc channels (derived)
        scc_.attachTransmitRequest(Scc::kChannelA, sccTransmitRequestA_);
        scc_.attachWaitRequest(Scc::kChannelA, sccReceiveRequestA_);
        scc_.attachTransmitRequest(Scc::kChannelB, sccTransmitRequest_);
        scc_.attachWaitRequest(Scc::kChannelB, sccReceiveRequestB_);
        for (unsigned ch = 0; ch < Amic::kSccChannels; ++ch)
            sccRequest_[ch]->observe([this, ch](bool level) {
                if (!level && amic_.sccRunning(ch)) schedulePumpScc();
            });
        amic_.onSccRun([this] { schedulePumpScc(); });
        // pclk is c16m; rtxc a and b the 3.672 MHz
        scc_.attachClock(machine_.scheduler(), machine_.clock(), double(kSccClock), double(kSccRtxcClock),
                         double(kSccRtxcClock));
        // mace's INTR is the amic's ethernet source
        // curio's scsi interrupt: the pseudo via2's bit 3 (DN figure 2-2)
        scsi_.attachClock(machine_.scheduler(), machine_.clock());
        scsi_.attachInterrupt(scsiInterrupt_);
        scsi_.setWordDma(true);  // the rom moves rDMA a word at a time
        // DREQ: the pseudo via2's scsi-a drq flag (figure 2-2), and the amic's scsi channel
        scsi_.attachDmaRequest(scsiDmaRequest_);
        scsiDmaRequest_.observe([this](bool level) {
            amic_.setVia2Input(Amic::kVia2ScsiDrq, level);
            if (level) schedulePumpScsiDma();
        });
        amic_.onScsiRun([this] { schedulePumpScsiDma(); });
        scsiInterrupt_.observe([this](bool asserted) {
            amic_.setVia2Input(Amic::kVia2ScsiIrq, asserted);
        });
        // the 8100's 53CF96: INT and DREQ to the amic's SCSIB pins (sheets 12, 14)
        if (model_.fastScsi) {
            scsiB_.makeFastChip(kFastScsiChipId);
            scsiB_.attachClock(machine_.scheduler(), machine_.clock());
            scsiB_.attachInterrupt(scsiBInterrupt_);
            scsiB_.setWordDma(true);  // DB0-DB15
            scsiB_.attachDmaRequest(scsiBDmaRequest_);
            scsiBDmaRequest_.observe([this](bool level) {
                amic_.setVia2Input(Amic::kVia2ScsiBDrq, level);
                if (level) schedulePumpScsiDma();
            });
            scsiBInterrupt_.observe([this](bool asserted) {
                amic_.setVia2Input(Amic::kVia2ScsiBIrq, asserted);
            });
        }
        mace_.attachClock(machine_.scheduler(), machine_.clock());
        mace_.onInterruptChange([this] { amic_.setSource(Amic::kEthernet, mace_.interruptRequest()); });
        // swim iii's intreq: the pseudo via2's bit 5 (DN figure 2-2)
        swim3Chip_.attachInterrupt(floppyInterrupt_);
        // the superdrive sets its own speed for each zone; no pwm reaches it
        floppy_.setSelfRegulating(true);
        floppyInterrupt_.observe([this](bool asserted) {
            amic_.setVia2Input(Amic::kVia2Floppy, asserted);
        });
        // its dmareq and dmaack go to the amic's floppy channel (DN ch. 2)
        swim3Chip_.attachDma(
            [this](uint8_t b) {
                if (!amic_.floppyDmaReady(false)) return false;
                uint8_t* p = dmaBytes(amic_.floppyDmaAddress(), 1, "to");
                if (!p) return false;
                *p = b;
                amic_.advanceFloppyDma();
                return true;
            },
            [this](uint8_t& b) {
                if (!amic_.floppyDmaReady(true)) return false;
                const uint8_t* p = dmaBytes(amic_.floppyDmaAddress(), 1, "from");
                if (!p) return false;
                b = *p;
                amic_.advanceFloppyDma();
                return true;
            });
        // a received frame into the ring behind its status (PDMMace.a)
        mace_.attachReceive([this](const std::vector<uint8_t>& frame, const std::array<uint8_t, 4>& status) {
            if (!amic_.ethernetReceiveRunning()) return false;
            const unsigned pages = Amic::receivePagesFor(frame.size());
            if (!amic_.receiveRoom(pages)) {
                amic_.receiveOverrun();
                return false;
            }
            std::vector<uint8_t> image(Amic::kReceiveStatusBytes, 0);
            image[0] = status[1];
            image[1] = status[0];
            image[2] = status[3];
            image[3] = status[2];
            image.insert(image.end(), frame.begin(), frame.end());
            const unsigned first = amic_.receiveHead();
            for (unsigned p = 0; p < pages; ++p) {
                const size_t from = size_t(p) * Amic::kReceivePageBytes;
                const size_t n = std::min<size_t>(Amic::kReceivePageBytes, image.size() - from);
                uint8_t* to = dmaBytes(amic_.receivePageAddress(first + p), unsigned(n), "to");
                if (!to) return false;
                std::memcpy(to, image.data() + from, n);
            }
            amic_.receiveEnded(pages);
            return true;
        });
        // the transmit engine feeds mace's fifo from the set under way
        mace_.attachTransmit([this](uint8_t& v, bool& endOfFrame) {
            if (!amic_.ethernetTransmitReady()) return false;
            const uint8_t* p = dmaBytes(amic_.ethernetTransmitAddress(), 1, "from");
            if (!p) return false;
            v = *p;
            endOfFrame = amic_.ethernetTransmitLeft() == 1;
            amic_.advanceEthernetTransmit();
            return true;
        });
        amic_.onEthernetTransmitRun([this] { mace_.pullTransmit(); });
        amic_.onCpuInterrupt([this](bool on) { cpu_.setExternalInterrupt(on); });
    }

    void attachProcessor() {
        Ppc601::Bus bus;
        bus.read = [this](uint32_t a, unsigned bytes, uint64_t& v) {
            Termination how = Termination::Dtack;
            v = machine_.read(a, bytes, &how);
            return how != Termination::Berr && how != Termination::TransferError;
        };
        bus.write = [this](uint32_t a, unsigned bytes, uint64_t v) {
            // every write is tag compared before memory takes it (PDM ERS A.1 4.3)
            if (l2_.fitted()) secondLevelWrite(a, bytes, v);
            const Termination how = machine_.write(a, bytes, BusData(v));
            return how != Termination::Berr && how != Termination::TransferError;
        };
        bus.readPage = [this](uint32_t page) { return romReadPage(page, kRomBase); };
        bus.sectorRead = [this](uint32_t base, bool fetch) { return secondLevelRead(base, fetch); };
        bus.snoopMemory = [this](uint32_t a, unsigned n) { return memoryBytes(a, n); };
        bus.generation = &machine_.decoder().generation();
        bus.memoryGeneration = &hmc_.changes();
        bus.begin = [this](Ppc601::Bus::Transfer t, uint32_t a) { timeTransfer(t, a, true); };
        bus.end = [this](Ppc601::Bus::Transfer t, uint32_t a) { timeTransfer(t, a, false); };
        bus.sync = [this] { batchSync(); };
        // an extended transfer times out in TEA after 40 us (PDM ERS 5.0)
        bus.extendedTransfer = [this](uint32_t, uint32_t, unsigned) {
            Scheduler& s = machine_.scheduler();
            s.runUntil(s.now() + unassigned_.limit);
            heldUntil_ = s.now();
            return false;
        };
        cpu_.attachBus(bus);
        chooseTranslation();
    }

    // --- the 601's bus tenures ---
    // memory paced by the hmc; devices see the access between TS and TA (601UM 9.3.3)
    void timeTenure(Transfer t, uint32_t a, bool starting) override {
        Scheduler& s = machine_.scheduler();
        const Tick bus = busTicks();
        if (t == Transfer::AddressOnly) {
            if (starting) s.runUntil(s.now() + Tick(Hmc::kAddressOnlyClocks) * bus);
            return;
        }
        const bool burst = t == Transfer::BurstRead || t == Transfer::BurstWrite;
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        const unsigned laterBeats = burst ? kBurstBeats - 1 : 0;
        // the l2's answer to this burst read: a hit leaves dram alone; a miss waited for the tag
        unsigned lookup = 0;
        if (starting && t == Transfer::BurstRead && l2Tenure_ != L2Tenure::None) {
            const L2Tenure l2 = l2Tenure_;
            l2Tenure_ = L2Tenure::None;
            if (l2 == L2Tenure::Hit) {
                s.runUntil(s.now() + Tick(hmc_.l2FirstClocks() + laterBeats * hmc_.l2BeatClocks()) * bus);
                return;
            }
            lookup = Hmc::kTagLookupClocks;
        }
        unsigned clocks = 0;
        if (a < kRomBase) {
            if (!starting) return;
            if (lookup) s.runUntil(s.now() + Tick(lookup) * bus);
            refreshUntil(s.now(), bus);
            videoRefillAt(s.now(), bus);
            // ras precharge from the bank's last transaction, then the beats
            Tick& ready =a < hmc_.motherboardBankBytes() ? motherboardBankReady_ : simmBankReady_;
            if (s.now() < ready) s.runUntil(ready);
            clocks = write ? hmc_.dramWriteFirstClocks() + laterBeats * hmc_.dramWriteBeatClocks()
                           : hmc_.dramReadFirstClocks() + laterBeats * hmc_.dramReadBeatClocks();
            s.runUntil(s.now() + Tick(clocks) * bus);
            ready = s.now() + Tick(hmc_.rasPrechargeClocks()) * bus;
            return;
        }
        if ((a & 0xF0000000u) == kRomBase || a >= kRomAlias) {
            if (starting && !write) clocks = lookup + hmc_.romFirstClocks() + laterBeats * hmc_.romBeatClocks();
            else if (starting) clocks = kTransferClocks;
        } else if (hpv_ && a >> 24 == (hpv_->slotBase() >> 24)) {
            if (!starting) return;
            clocks = hpv_->firstClocks(a, write) + laterBeats * hpv_->beatClocks(a, write);
        } else {
            clocks = 1;  // transfer start before the device's cycle; acknowledge after
        }
        if (clocks) s.runUntil(s.now() + Tick(clocks) * bus);
    }
    static constexpr unsigned kBurstBeats = 4, kTransferClocks = 2;

public:
    // --- the l2 cache on the bus (PDM ERS A.1 4.3-4.5) ---
    // a burst read the l2 tests: allocated on a miss; a stale hit's bytes are the cache's
    const uint8_t* secondLevelRead(uint32_t base, bool fetch) {
        l2Tenure_ = L2Tenure::None;
        if (!l2_.fitted() || !hmc_.l2Enabled() || !L2Cache::cacheable(base)) return nullptr;
        // an instruction-only l2 skips the tag for data (A.1 2.2)
        if (hmc_.l2InstructionsOnly() && !fetch) return nullptr;
        if (l2_.holds(base)) {
            l2Tenure_ = L2Tenure::Hit;
            l2_.countHit();
            return l2_.staleBytes(base);
        }
        l2Tenure_ = L2Tenure::Miss;
        l2_.allocate(base);
        return nullptr;
    }
    void secondLevelWrite(uint32_t a, unsigned n, uint64_t v) {
        if (!L2Cache::cacheable(a)) return;
        uint8_t bytes[8];
        for (unsigned i = 0; i < n && i < 8; ++i) bytes[i] = uint8_t(v >> (8 * (n - 1 - i)));
        const bool rom = a >= kRomBase;
        l2_.write(a, n, bytes, rom, hmc_.l2RomWrites(), [this](uint32_t x) { return storageByte(x); });
    }
    // where an address's byte lives, so its aliases share it
    const uint8_t* storageByte(uint32_t a) {
        if (a < Hmc::kDramDecodeBytes) return memoryBytes(a, 1);
        if ((a & 0xF0000000u) == kRomBase || a >= kRomAlias) return rom_.bytes().data() + (a & (kRomBytes - 1));
        return nullptr;
    }

private:
    Tick motherboardBankReady_ = 0, simmBankReady_ = 0;
    Tick nextRefresh_ = 0;

    // refreshes due before a dram transaction (PDM ERS A.1 3.3)
    void refreshUntil(Tick now, Tick bus) {
        const Tick period = Tick(hmc_.refreshPeriodClocks()) * bus;
        if (nextRefresh_ + period < now) nextRefresh_ += (now - nextRefresh_) / period * period;
        while (nextRefresh_ <= now) {
            const Tick start = std::max(nextRefresh_, std::max(motherboardBankReady_, simmBankReady_));
            const Tick end = start + Tick(hmc_.refreshClocks() + hmc_.rasPrechargeClocks()) * bus;
            motherboardBankReady_ = std::max(motherboardBankReady_, end);
            simmBankReady_ = std::max(simmBankReady_, end);
            nextRefresh_ += period;
        }
    }

    // the video refill's 64-byte bursts share the dram (PDM ERS 2.5.2, A.1 3.4)
    static constexpr unsigned kVideoBurstBytes = 64, kVideoBurstBeats = 8;
    void videoRefillAt(Tick now, Tick bus) {
        const Amic::VideoTiming* t = amic_.monitorTiming();
        const unsigned depthCode = amic_.videoDepth();
        const Tick origin = amic_.videoStartedAt();
        if (!t || depthCode >= std::size(kDepthBits) || now < origin) return;
        const uint64_t lineBytes = uint64_t(t->imageDots) * kDepthBits[depthCode] / 8;
        const uint64_t bursts = (lineBytes + kVideoBurstBytes - 1) / kVideoBurstBytes;
        const uint64_t spacing = bursts ? t->imageDots / bursts : 0;  // dots between bursts
        if (!spacing) return;
        const Tick rate = machine_.clock().masterRate(), elapsed = now - origin;
        const uint64_t dots = elapsed / rate * t->dotClock + elapsed % rate * t->dotClock / rate;
        const uint64_t line = dots / t->lineDots % t->frameLines, inLine = dots % t->lineDots;
        if (line >= t->imageLines || inLine >= spacing * bursts) return;
        const uint64_t burstDot = dots - inLine % spacing;
        const Tick start = origin + Tick(burstDot / t->dotClock * rate + burstDot % t->dotClock * rate / t->dotClock);
        const Tick end = start + Tick(hmc_.dramReadFirstClocks() + (kVideoBurstBeats - 1) * hmc_.dramReadBeatClocks()) * bus;
        motherboardBankReady_ = std::max(motherboardBankReady_, end + Tick(hmc_.rasPrechargeClocks()) * bus);
        simmBankReady_ = std::max(simmBankReady_, end);
    }

    // CA1's 60.15 Hz: 704 x 370 clocks of C16M
    static constexpr Hertz kSixtyHertzClock = kIoClock / 2;
    static constexpr unsigned kSixtyHertzPulseCycles = 704;
    static constexpr unsigned kSixtyHertzPulsesPerPeriod = 370;
    void tickSixtyHertz() {
        const Tick pulse = machine_.clock().ticksPerCycle(kSixtyHertzClock) * kSixtyHertzPulseCycles;
        sixtyHertzLine_.drive(sixtyHertzDriver_, false);
        machine_.scheduler().scheduleAfter(pulse, [this] { sixtyHertzLine_.drive(sixtyHertzDriver_, true); },
                                           "60.15 Hz end");
        machine_.scheduler().scheduleAfter(pulse * kSixtyHertzPulsesPerPeriod, [this] { tickSixtyHertz(); },
                                           "60.15 Hz");
    }

    // the hmc's dram decode: soldered bank, then simms at SIZE's boundary; on the
    // 7100 and 8100 MEMFIX steers the hmc's RASA/RASB to one socket pair by
    // CPUAddr<26> and <28> (051-0333 sheet 8; which bit is which pair is taken)
    struct Dram : Device {
        PowerMacintosh6100& mac;
        std::string name_ = "RAM";
        explicit Dram(PowerMacintosh6100& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        // the bank and offset that hold physical address a, or nullptr for an empty bank
        Ram* bankFor(uint32_t a, uint32_t& offset) const {
            if (a < mac.hmc_.motherboardBankBytes()) {
                offset = a;
                return &mac.ram_;
            }
            const unsigned pair = mac.model_.pairSelect ? ((a >> 26) & 1u) | (((a >> 28) & 1u) << 1) : 0u;
            if (pair >= kMaxSimmPairs) return nullptr;
            Ram* bank = mac.simmBank_[2 * pair + mac.hmc_.simmBankFor(a)].get();
            if (bank) offset = uint32_t(a % bank->size());
            return bank;
        }
        bool isMemory() const override { return true; }  // Device::isMemory
        bool holdsMemory(Address a, unsigned size) const override {
            uint32_t offset = 0;
            const Ram* bank = bankFor(uint32_t(a), offset);
            return bank && offset + size <= bank->size();
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            uint32_t offset = 0;
            if (Ram* bank = bankFor(uint32_t(a), offset)) bank->access(c, offset);
            else c.termination = Termination::Dtack;
        }
    };

    // a long of memory as a dma engine reads it: no processor wait states
    uint32_t dmaRead(uint32_t a) {
        const uint8_t* p = dmaBytes(a, 4, "from");
        if (!p) return 0;
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
    // dma's memory, snooped by the 601 first (PDM ERS 4.4.5)
    uint8_t* dmaBytes(uint32_t a, unsigned n, const char* way) {
        uint8_t* p = memoryBytes(a, n);
        if (!p) {
            char what[64];
            std::snprintf(what, sizeof what, "DMA %s $%08X, outside RAM", way, unsigned(a));
            stop(what);
            return nullptr;
        }
        cpu_.snoop(a, n, way[0] == 't');  // "to" memory is a write
        // a write by the amic is tag compared too: lines of its aliases keep the old bytes
        if (way[0] == 't' && l2_.fitted())
            for (uint32_t x = a; x < a + n; x = (x | L2Cache::kLineMask) + 1)
                l2_.write(x, 0, nullptr, false, false, [this](uint32_t y) { return storageByte(y); });
        return p;
    }
    // n bytes of memory at a physical address, or nullptr outside ram
    uint8_t* memoryBytes(uint32_t a, unsigned n) {
        if (a >= Hmc::kDramDecodeBytes) return nullptr;
        uint32_t offset = 0;
        Ram* bank = dram_.bankFor(a, offset);
        return bank && offset + n <= bank->size() ? bank->data() + offset : nullptr;
    }

    // the amic's scsi channel: a word per 53C96 request
    bool scsiPumping_ = false, scsiPumpScheduled_ = false;
    // the engine answers DREQ as its own event, never inside the bus's settling
    void schedulePumpScsiDma() {
        if (scsiPumpScheduled_) return;
        scsiPumpScheduled_ = true;
        machine_.scheduler().scheduleAfter(0, [this] {
            scsiPumpScheduled_ = false;
            pumpScsiDma(false);
            if (model_.fastScsi) pumpScsiDma(true);
        }, "AMIC SCSI DMA");
    }
    // channel a with curio's chip, or channel b with the 8100's 53CF96
    void pumpScsiDma(bool channelB) {
        if (scsiPumping_) return;
        scsiPumping_ = true;
        Ncr53c96& chip = channelB ? scsiB_ : scsi_;
        auto running = [&] { return channelB ? amic_.scsiBDmaRunning() : amic_.scsiDmaRunning(); };
        while (running() && chip.dmaRequest() && stopReason_.empty()) {
            const uint32_t a = channelB ? amic_.scsiBDmaAddress() : amic_.scsiDmaAddress();
            const bool sends = channelB ? amic_.scsiBDmaSends() : amic_.scsiDmaSends();
            unsigned n = 0;
            if (sends) {
                n = chip.transferCount() == 1 ? 1u : 2u;
                const uint8_t* p = dmaBytes(a, n, "from");
                if (!p) break;
                if (n == 2) chip.dmaWriteWord(uint16_t(p[0] << 8 | p[1]));
                else chip.dmaWrite(p[0]);
            } else {
                n = chip.fifoCount() >= 2 ? 2u : 1u;
                uint8_t* p = dmaBytes(a, n, "to");
                if (!p) break;
                if (n == 2) {
                    const uint16_t w = chip.dmaReadWord();
                    p[0] = uint8_t(w >> 8);
                    p[1] = uint8_t(w);
                } else {
                    p[0] = chip.dmaRead();
                }
            }
            if (channelB) amic_.advanceScsiBDma(n);
            else amic_.advanceScsiDma(n);
        }
        scsiPumping_ = false;
    }

    // the amic's scc channels: a byte each time curio's request pin for it is low,
    // REQA#/REQB# for transmit, W/REQA#/W/REQB# for receive
    bool sccPumpScheduled_ = false;
    void schedulePumpScc() {
        if (sccPumpScheduled_) return;
        sccPumpScheduled_ = true;
        machine_.scheduler().scheduleAfter(0, [this] {
            sccPumpScheduled_ = false;
            for (unsigned s = 0; s < Amic::kSccChannels; ++s) {
                const bool transmit = Amic::sccTransmits(s);
                const uint32_t data = s < 2 ? kSccAData : kSccBData;
                while (amic_.sccRunning(s) && !sccRequest_[s]->level() && stopReason_.empty()) {
                    uint8_t* p = dmaBytes(amic_.sccAddress(s), 1, transmit ? "from" : "to");
                    if (!p) break;
                    BusCycle c;
                    c.address = kSccBase + data;
                    c.size = 1;
                    c.kind = transmit ? AccessKind::Write : AccessKind::Read;
                    if (transmit) c.data = *p;
                    scc_.access(c, data);
                    if (!transmit) *p = uint8_t(c.data);
                    amic_.advanceScc(s);
                }
            }
        }, "AMIC SCC DMA");
    }

    void fitSimms(const Simms& s) {
        if (!s.simmBytes) return;
        const size_t bankBytes = 2 * (s.twoBanks ? s.simmBytes / 2 : s.simmBytes);  // two simms wide
        const unsigned pairs = std::min(s.pairs, model_.simmPairs);
        for (unsigned p = 0; p < pairs; ++p)
            for (unsigned b = 0; b < (s.twoBanks ? 2u : 1u); ++b) {
                const std::string name = pairs == 1 ? (b ? "RAM (SIMM bank 1)" : "RAM (SIMM bank 0)")
                                                    : "RAM (SIMM pair " + std::to_string(p + 1) + (b ? ", back)" : ", front)");
                simmBank_[2 * p + b] = std::make_unique<Ram>(name, bankBytes);
            }
    }

    const Model& model_;
    Ram ram_{"RAM (logic board)", kSolderedRamBytes};
    // each pair's front and back: RASA and RASB through MEMFIX's RAS1A-RAS4B
    static constexpr unsigned kMaxSimmPairs = 4;
    std::unique_ptr<Ram> simmBank_[2 * kMaxSimmPairs];
    CpuIdRegister cpuId_;
    Amic amic_{[this](const std::string& what) { stop(what); }};
    Hmc hmc_{[this](const std::string& what) { stop(what); }};
    L2Cache l2_;
    // what the l2 made of the burst read now starting
    enum class L2Tenure : uint8_t { None, Hit, Miss };
    L2Tenure l2Tenure_ = L2Tenure::None;
    Dram dram_{*this};
    Scc scc_{"SCC (Curio)", 1u};
    // bCtl 0, aCtl 2, bData 4, aData 6 (HardwareEqu.a)
    ByteRegisterWindow sccWindow_{*this, scc_, "SCC (Curio)", 0xA, 0x2};
    // 32 registers 16 bytes apart (PDMMaceEqu.a)
    Mace mace_{"MACE (Curio)"};
    ByteRegisterWindow maceWindow_{*this, mace_, "MACE (Curio)", 0x1F0, 0x10};
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    ScsiBus scsiBus_;
    // registers 16 bytes apart (SCSIEqu53c96.a); CLK is 20MhzClk
    Ncr53c96 scsi_{"SCSI (Curio)", scsiBus_, kEthernetClock, 4};
    ByteRegisterWindow scsiRegisters_{*this, scsi_, "SCSI (Curio)", 0xF0, 0x10};
    // +$100 is the 53C96's dma port (SCSIEqu53c96.a rDMA)
    static constexpr Address kScsiDmaPort = 0x100;
    // +$1000 selects a 53CF94 the 6100 lacks (051-0333 sheet 26)
    static constexpr Address kScsi96Offset = 0x1000;
    EmptyByteSelect scsi96Select_{"SCSI 53CF94 select (no chip on the 6100)"};
    // the 8100's internal bus: a 53CF96 on CK 40MHzClk, registers on BufAddr<4-7> (sheet 14)
    static constexpr Hertz kFastScsiClock = 40'000'000;
    static constexpr uint8_t kFastScsiChipId = 0xA2;  // DoWeHaveFastSCSI (HALc96HWInit.a)
    ScsiBus scsiBusB_;
    Ncr53c96 scsiB_{"SCSI (53CF96)", scsiBusB_, kFastScsiClock, 4};
    ByteRegisterWindow scsiBRegisters_{*this, scsiB_, "SCSI (53CF96)", 0xF0, 0x10};
    Signal& scsiBInterrupt_ = machine_.addSignal("Scsi96Int*", Combine::WiredOr);
    Signal& scsiBDmaRequest_ = machine_.addSignal("F96DReq", Combine::Exclusive, false);
    struct CurioScsi : Device {
        PowerMacintosh6100& mac;
        std::string name_ = "SCSI (Curio)";
        explicit CurioScsi(PowerMacintosh6100& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const bool second = a >= kScsi96Offset;
            if (second && !mac.model_.fastScsi) {
                mac.scsi96Select_.access(c, a - kScsi96Offset);
                return;
            }
            if (second) a -= kScsi96Offset;
            if (a != kScsiDmaPort) {
                (second ? mac.scsiBRegisters_ : mac.scsiRegisters_).access(c, a);
                return;
            }
            Ncr53c96& chip = second ? mac.scsiB_ : mac.scsi_;
            const bool write = c.kind == AccessKind::Write;
            // what curio does with a dma cycle the chip cannot take is not described
            if (chip.dmaAwaitingTarget() || c.size > 2) {
                char what[96];
                std::snprintf(what, sizeof what, "SCSI (Curio) DMA port, a %s of %u bytes %s",
                              write ? "write" : "read", c.size,
                              c.size > 2 ? "" : "with the target behind");
                mac.stop(what);
                if (write) c.completeWrite();
                else c.completeRead(0);
                return;
            }
            if (write) {
                if (c.size == 2) chip.dmaWriteWord(uint16_t(c.data));
                else chip.dmaWrite(uint8_t(c.data));
                c.completeWrite();
                return;
            }
            c.completeRead(static_cast<BusData>(c.size == 2 ? chip.dmaReadWord() : chip.dmaRead()));
        }
    } scsiWindow_{*this};
    Signal& scsiInterrupt_ = machine_.addSignal("SCSI interrupt", Combine::WiredOr);
    Signal& scsiDmaRequest_ = machine_.addSignal("SCSI DREQ", Combine::Exclusive, false);
    Signal& sccTransmitRequest_ = machine_.addSignal("SCC REQB*", Combine::Exclusive, true);
    Signal& sccTransmitRequestA_ = machine_.addSignal("SCC REQA*", Combine::Exclusive, true);
    Signal& sccReceiveRequestA_ = machine_.addSignal("SCC W/REQA*", Combine::WiredAnd, true);
    Signal& sccReceiveRequestB_ = machine_.addSignal("SCC W/REQB*", Combine::WiredAnd, true);
    // in the amic's channel order: transmit a, receive a, transmit b, receive b
    Signal* sccRequest_[Amic::kSccChannels] = {&sccTransmitRequestA_, &sccReceiveRequestA_, &sccTransmitRequest_,
                                               &sccReceiveRequestB_};
    // one manual-inject superdrive with one /ENBL (DN table 3-7); enable2 reaches nothing
    FloppyDrive floppy_{"internal floppy drive", true, true, true};
    FloppyDrive noSecondFloppy_{"no second floppy drive", false, true};
    // sixteen registers $200 apart ("register spacing $200", SonySWIM3.a)
    Swim3 swim3Chip_{"SWIM III", machine_, kSwim3RegisterShift, floppy_, noSecondFloppy_,
                     [this](const std::string& what) { stop(what); }};
    ByteRegisterWindow swim3_{*this, swim3Chip_, "SWIM III", Address(Swim3::kInterruptMask) << kSwim3RegisterShift,
                              Address(1) << kSwim3RegisterShift};
    Signal& floppyInterrupt_ = machine_.addSignal("SWIM III interrupt", Combine::WiredOr);
    Ariel ariel_{"Ariel II", [this](const std::string& what) { stop(what); }};
    // four byte registers (HardwarePrivateEqu.a)
    ByteRegisterWindow vdac_{*this, ariel_, "Ariel II", Ariel::kKey, 1};
    NotBuilt io_{*this, "an I/O address the decoder table does not name"};
    AddressErrorTimeout unassigned_{machine_, 0, "unassigned space (AMIC timeout)"};  // its limit set with the clocks
    size_t unassignedRule_ = 0;
    std::unique_ptr<HpvCard> hpv_;
    // the nubus adapter card: bart, and slot $E's /NMRQ on the pds connector's PdsIrq*
    Bart bart_{[this](const std::string& what) { stop(what); }};
    NuBusCardSet cards_;
    bool adapterFitted_ = false;
    Signal& pdsIrqLine_ = machine_.addSignal("PdsIrq*", Combine::WiredAnd, true);
    bool slotsFitted_ = false;
    // slots $B-$D's /NMRQ: NuBusIrq<0>-<2>* (051-0333 sheet 22)
    Signal* nuBusIrqLine_[kBoardSlots] = {&machine_.addSignal("NuBusIrqA*", Combine::WiredAnd, true),
                                          &machine_.addSignal("NuBusIrq<0>*", Combine::WiredAnd, true),
                                          &machine_.addSignal("NuBusIrq<1>*", Combine::WiredAnd, true),
                                          &machine_.addSignal("NuBusIrq<2>*", Combine::WiredAnd, true)};
    Signal& portALinesReleased_ = machine_.addSignal("VIA1 port A (released)", Combine::WiredAnd, true);
    Signal& sixtyHertzLine_ = machine_.addSignal("60.15 Hz", Combine::Exclusive, true);
    int sixtyHertzDriver_ = sixtyHertzLine_.addDriver();
};

}  // namespace happymac
