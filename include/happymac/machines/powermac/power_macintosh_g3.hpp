// power_macintosh_g3.hpp - the first power macintosh g3: a 750 with its backside cache, grackle, heathrow and ati's 3D RAGE
// references: Power Macintosh G3 Computers Developer Note ("DN") and the All-in-one's (4/1/98); Gossamer HW ERS 0.1 and SW ERS 0.3;
//             Gossamer schematic, GOSSAMER_DVT_5 (12 June 1997, "sheet n"); Heathrow ERS 0.3; ROM 79D68D63 (its cold start)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "happymac/cpu/ppc/ppc750.hpp"
#include "happymac/devices/sound/tda7433.hpp"
#include "happymac/devices/controllers/grackle.hpp"
#include "happymac/devices/controllers/heathrow.hpp"
#include "happymac/devices/ide/atapi_cdrom.hpp"
#include "happymac/devices/ide/ohare_ide.hpp"
#include "happymac/devices/network/bmac.hpp"
#include "happymac/devices/scsi/mesh.hpp"
#include "happymac/devices/system/iic_eeprom.hpp"
#include "happymac/devices/video/wings_card.hpp"
#include "happymac/devices/video/athens.hpp"
#include "happymac/machines/powermac/pci_cards.hpp"
#include "happymac/machines/powermac/pci_io_board.hpp"

namespace happymac {

class PowerMacintoshG3 : public PciIoBoard<Ppc750, Heathrow, Grackle> {
    using Board = PciIoBoard<Ppc750, Heathrow, Grackle>;

public:
    struct Model {
        const char* name;
        Hertz cpuClock;
        unsigned pll;         // hid1's PLL_CFG0-3 (sheet 5's table)
        unsigned halfClocks;  // processor clocks in two bus clocks
        size_t backsideCache;
        unsigned module;      // the processor module's PID0-2: its cache's size and ratio (the rom's table, $FFF0_4E84)
        bool allInOne;        // the all-in-one's strap on the board register
    };
    // the rom's clock table: 66.82 MHz for the board's strap, 110
    static constexpr Hertz kBusClock = 66'820'000;
    static constexpr double kG3PciClockHz = double(kBusClock) / 2;
    // the cache at half the processor's clock (DN ch. 1): modules 1 and 2 are 512 KB and 1 MB so
    static constexpr size_t kCache512 = 512u << 10, kCache1M = 1u << 20;
    static constexpr Model kAt233{"Power Macintosh G3/233", kBusClock * 7 / 2, 14, 7, kCache512, 1, false};
    static constexpr Model kAt266{"Power Macintosh G3/266", kBusClock * 4, 10, 8, kCache512, 1, false};
    static constexpr Model kAt300{"Power Macintosh G3/300", kBusClock * 9 / 2, 7, 9, kCache1M, 2, false};
    static constexpr Model kAllInOneAt233{"Power Macintosh G3 All-in-one/233", kBusClock * 7 / 2, 14, 7, kCache512, 1, true};
    static constexpr Model kAllInOneAt266{"Power Macintosh G3 All-in-one/266", kBusClock * 4, 10, 8, kCache512, 1, true};
    static constexpr Model kAt333{"Power Macintosh G3/333", kBusClock * 5, 11, 10, kCache1M, 2, false};

    static constexpr Hertz kMeshClock = 45'000'000;
    static constexpr unsigned kDimmSockets = 3, kPciSlots = 3;
    static constexpr size_t kGraphicsBytes = 2u << 20;  // sgram on the board (DN ch. 1)

    PowerMacintoshG3(RomImage rom, std::vector<uint8_t> cudaRom, size_t ramBytes, size_t graphicsBytes = kGraphicsBytes,
                     const Model& model = kAt233)
        : Board(model.name, std::move(rom), std::move(cudaRom), model.cpuClock, "unassigned space (Grackle's timeout)"),
          model_(model),
          boardRegister_(*this) {
        fitRam(ramBytes);
        clocksPerTimeBase_ = 2 * model.halfClocks;  // four bus clocks
        cpu_.setClockConfiguration(model.pll);
        cpu_.fitBacksideCache(model.backsideCache);
        configureClocks(kTimeoutClocks, {kBusClock});
        scsiBus_.useScheduler(machine_.scheduler(), 0);  // mesh times the bus itself
        followClock();
        addRule("RAM (Grackle)", 0xC0000000, 0, Grackle::kRamSpace - 1, bandit_.dram());
        addRule("ROM", 0xFF800000, 0xFF800000, kRomBytes - 1, romDevice_);  // 8 MB of select, repeated
        addRule("board register", 0xFF800000, 0xFF000000, 0x7FFFFF, boardRegister_);
        addRule("PCI", 0, 0, 0xFFFFFFFF, elsewhere_);
        configureWiring();
        fitRage(graphicsBytes);
        if (model.allInOne) rage_->connectMonitor(kMonitorG3AllInOne);
        awacs_.setScreamer(true);  // on the personality card (DN ch. 2)
        // the front outputs are the internal speaker, as the rom and Mac OS set them
        awacs_.attachToneControl([this](Awacs::Analog in) -> Awacs::Analog {
            const Tick frame = grandCentral_.frameTicks();
            const Tda7433::Stereo out = toneControl_.filter(
                {in.left, in.right}, frame ? double(machine_.clock().masterRate()) / double(frame) : 0);
            return {out.left * toneControl_.gain(kCodecInput, Tda7433::kLeftFront),
                    out.right * toneControl_.gain(kCodecInput, Tda7433::kRightFront)};
        });
        attachProcessor();
    }

    const Model& model() const { return model_; }
    Grackle& grackle() { return bandit_; }
    Heathrow& heathrow() { return grandCentral_; }
    Mesh& mesh() { return mesh_; }
    Mach64& rage() { return *rage_; }
    OHareIde& ide(unsigned n) { return ide_[n]; }
    std::array<uint8_t, kNvramBytes>& nvram() { return nvram_.bytes; }
    // the all-in-one's port only mirrors its own display (its DN ch. 1)
    void connectMonitor(const Monitor& m) {
        if (!model_.allInOne) rage_->connectMonitor(m);
    }
    bool screen(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        return rage_->screen(rgb, width, height);
    }

    // --- the personality card: "Whisper", audio only, or "Wings" with video in (fitted before power-on) ---
    void fitAvCard() {
        if (avCard_) return;
        avCard_ = std::make_unique<WingsCard>(iicDataLine_, iicClockLine_);
        cardIdentity_.load(IicEeprom::cardIdentity({"Wings", 1, "awacs"}));
        rage_->attachVideoPort(avCard_.get());
    }
    WingsCard* avCard() { return avCard_.get(); }

    // --- the ide channels: the hard disk on the first, the cd-rom drive on the second (DN ch. 3) ---
    // quantum's prodrive lps 270AT, as the quadra 630's; multi-word dma mode 1 (its manual)
    static AtaDisk::Identity driveIdentity(size_t blocks) {
        constexpr uint16_t kHeads = 14, kSectors = 40;
        AtaDisk::Identity id;
        id.model = "QUANTUM LPS270A";
        id.configuration = 0x0040;
        id.heads = kHeads;
        id.sectorsPerTrack = kSectors;
        id.cylinders = uint16_t(std::min<size_t>(blocks / (size_t(kHeads) * kSectors), 0xFFFF));
        id.lba = true;
        id.multiwordDma = 0b011;
        return id;
    }
    void fitIdeDisk(std::vector<uint8_t> blocks) {
        const size_t n = blocks.size() / AtaDisk::kSectorBytes;
        ideDisk_ = std::make_unique<AtaDisk>("IDE disk", std::move(blocks), driveIdentity(n));
        ideDisk_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        ide_[0].attachDrive(ideDisk_.get());
        ideDisk_->onInterrupt([this](bool on) { grandCentral_.setSource(OHare::kIde0Interrupt, on); });
        ideDisk_->onDmaRequest([this] { scheduleIdePump(0); });
        followFeatures(grandCentral_.featureControl());
    }
    AtaDisk* ideDisk() { return ideDisk_.get(); }
    // the cd-rom drive, alone on the second ide channel
    void attachCdRom(AtapiCdRom& drive) {
        cdRom_ = &drive;
        drive.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        drive.onInterrupt([this](bool on) { grandCentral_.setSource(OHare::kIde1Interrupt, on); });
        ide_[1].attachDrive(cdRom_);
        followFeatures(grandCentral_.featureControl());
    }
    Bmac& ethernet() { return ethernet_; }

    // --- the pci slots: AD13 to 15, external interrupts 3 to 5 (sheets 13, 19) ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) {
        return cards_.fit(fits, machine_, grandCentral_, [this](const std::string& what) { stop(what); }, bandit_.bus(),
                          nullptr, kPciSlots, kSlotLines);
    }
    PciCards& pciCards() { return cards_; }

private:
    static constexpr unsigned kTimeoutClocks = 1024;
    static constexpr std::array<unsigned, kPciSlots> kSlotLines = {3, 4, 5};
    static constexpr unsigned kRageIdsel = 18, kRageLine = 2;

    // --- sdram: the largest dimms first, each with its presence eeprom (DN table 4-1) ---
    struct Dimm {
        size_t bytes;
        unsigned rows, columns, deviceBanks, dimmBanks;
    };
    static constexpr size_t kMb = 1u << 20;
    static constexpr Dimm kDimms[] = {{256 * kMb, 12, 10, 4, 2}, {128 * kMb, 12, 9, 4, 2}, {64 * kMb, 12, 9, 4, 1},
                                      {32 * kMb, 12, 8, 4, 1},   {16 * kMb, 11, 9, 2, 1},  {8 * kMb, 11, 8, 2, 1}};
    static constexpr uint8_t kPresenceAddress = 0xAE >> 1;  // the first socket's, then down (the rom's table, $FFF0_5260)
    void fitRam(size_t total) {
        for (unsigned socket = 0; socket < kDimmSockets && total; ++socket)
            for (const Dimm& d : kDimms) {
                if (d.bytes > total) continue;
                const size_t bank = d.bytes / d.dimmBanks;
                for (unsigned i = 0; i < d.dimmBanks; ++i) bandit_.fitBank(2 * socket + i, bank);
                presence_[socket] = std::make_unique<IicEeprom>(
                    iicDataLine_, iicClockLine_, uint8_t(kPresenceAddress - socket),
                    IicEeprom::sdramPresence(d.rows, d.columns, d.deviceBanks, d.dimmBanks, bank));
                total -= d.bytes;
                break;
            }
    }

    // --- the register in the rom's second bank: straps and presence pins (sheet 17) ---
    struct BoardRegister : Device {
        static constexpr unsigned kAt = 4;
        static constexpr uint16_t kGcrFloppy = 1u << 15, kBurstRomLow = 1u << 14, kNoAllInOne = 1u << 4,
                                  kNoBose = 1u << 0;
        static constexpr unsigned kPresence = 8, kModule = 5, kBusSpeed = 1;
        static constexpr unsigned k66MHz = 0b110;
        PowerMacintoshG3& mac;
        std::string name_ = "board register";
        explicit BoardRegister(PowerMacintoshG3& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        uint16_t value() const {
            return uint16_t(kGcrFloppy | kBurstRomLow | (mac.model_.allInOne ? 0 : kNoAllInOne) | kNoBose | (mac.cards_.presence(0) & 0x3F) << kPresence |
                            mac.model_.module << kModule | k66MHz << kBusSpeed);
        }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) return c.completeWrite();
            uint64_t v = 0;
            for (unsigned i = 0; i < c.size; ++i) {
                const unsigned lane = (unsigned(a) + i) & 7;
                v = v << 8 | (lane == kAt ? value() >> 8 : lane == kAt + 1 ? value() & 0xFFu : 0xFFu);
            }
            c.completeRead(BusData(v));
            c.steady = true;
        }
    };

    void fitRage(size_t bytes) {
        // the boards of the 4.5 roms and the all-in-one's have the RAGE PRO (each DN's ch. 1)
        const bool pro = model_.halfClocks >= kAt300.halfClocks || model_.allInOne;
        rage_ = std::make_unique<Mach64>(pro ? "3D RAGE PRO" : "3D RAGE II+DVD",
                                         Mach64::Fitting{{}, bytes, pro ? Mach64::Chip::RagePro : Mach64::Chip::RageII});
        rage_->onNotBuilt([this](const std::string& what) { stop(what); });
        rage_->attachClock(machine_);
        rage_->attachMaster(pciClockHz(), [this](uint32_t a, unsigned n, uint8_t* p, bool write) { return masterCycle(a, n, p, write); });
        rage_->onInterrupt([this](bool on) { grandCentral_.setExternal(kRageLine, on); });
        bandit_.bus().attach(*rage_, kRageIdsel);
    }

    Tick busTicks() override { return machine_.clock().ticksPerCycle(kBusClock); }
    double pciClockHz() const override { return kG3PciClockHz; }
    uint8_t* dramBytes(uint32_t a, unsigned n) override { return bandit_.memoryBytes(a, n); }
    uint32_t masterByteFlip() const override { return bandit_.byteFlip(); }
    const uint32_t& dramChanges() override { return bandit_.changes(); }
    // cuda 2.40 senses +5 V on irq (Detect5V); pb0 is the perch's led, and
    // rp78 pulls up WakeUp and OffSense (Gossamer schematic sheet 16)
    uint8_t cudaBoardPins(unsigned port, uint8_t level) const override {
        return port == 1 ? uint8_t(level | 1u << kCudaPowerSense) : level;
    }
    bool cudaIrqLevel() const override { return supply_.on(); }
    void resetDevices() override {
        for (Device* d : {static_cast<Device*>(&mesh_), static_cast<Device*>(&ide_[0]), static_cast<Device*>(&ide_[1])}) {
            d->reset(true);
            d->reset(false);
        }
        ethernet_.reset(true);
        received_.clear();
        cards_.reset();
        rage_->reset();
        if (avCard_) avCard_->reset();
        resetIo();
    }

    void configureWiring() {
        Scheduler& s = machine_.scheduler();
        configureIo();
        using G = GrandCentral;
        grandCentral_.attachWindow(G::kScsi0Window, mesh_, 0x10, 0xF0);
        grandCentral_.attachWindow(OHare::kIde0Window, ide_[0], 0x1000, 0, 0x1000);
        grandCentral_.attachWindow(OHare::kIde1Window, ide_[1], 0x1000, 0, 0x1000);
        // a byte every 16, across 128 KB
        for (unsigned i = 0; i < OHare::kNvramWindows; ++i)
            grandCentral_.attachWindow(OHare::kNvramWindow + i, nvram_, 0x10, 0x1FFF0, 1, i * G::kDeviceStride);
        grandCentral_.onFeatures([this](uint32_t v) { followFeatures(v); });
        grandCentral_.onTransfer(G::kIde0, [this] { scheduleIdePump(0); });
        grandCentral_.onTransfer(G::kIde1, [this] { scheduleIdePump(1); });

        // --- ethernet ---
        grandCentral_.attachWindow(Heathrow::kEthernetWindow, ethernet_, 0x10, 0xFF0, 2);
        ethernet_.attachClock(s, machine_.clock());
        ethernet_.onInterruptChange([this](bool on) { grandCentral_.setSource2(Heathrow::kEthernetDevice, on); });
        ethernet_.onSent([this](bool on) { grandCentral_.channel(G::kEthernetTransmit).setStatusBits(kFrameGone, on); });
        ethernet_.attachTransmit([this](uint8_t& v, bool& endOfFrame) {
            DbdmaChannel& c = grandCentral_.channel(G::kEthernetTransmit);
            if (!c.sends()) return false;
            endOfFrame = c.left() == 1 && c.lastOfRecord();
            return c.take(&v, 1);
        });
        grandCentral_.onTransfer(G::kEthernetTransmit, [this] { ethernet_.pullTransmit(); });
        ethernet_.attachReceive([this](std::vector<uint8_t> frame) {
            if (!received_.empty() || !grandCentral_.channel(G::kEthernetReceive).active()) return false;
            received_ = std::move(frame);
            receivedTaken_ = 0;
            pumpEthernetReceive();
            return true;
        });
        grandCentral_.onTransfer(G::kEthernetReceive, [this] { pumpEthernetReceive(); });

        // --- mesh: its three pins are its channel's s7 to s5 ---
        mesh_.attachClock(s, machine_.clock());
        mesh_.onNotBuilt([this](const std::string& what) { stop(what); });
        mesh_.onLines([this] {
            DbdmaChannel& c = grandCentral_.channel(G::kScsi0);
            c.setStatusField(Mesh::kChannelBits, mesh_.channelStatus());
            grandCentral_.setSource(OHare::kMeshInterrupt, mesh_.interruptRequest());
            if (mesh_.dmaRequest()) schedulePump();
        });
        grandCentral_.onTransfer(G::kScsi0, [this] { schedulePump(); });
    }

    // each channel's enable and reset (Heathrow ERS table 8)
    static constexpr uint32_t kIde1Enable = 1u << 3;
    void followFeatures(uint32_t v) {
        const bool bus = v & OHare::kIoBusEnable;
        ide_[0].enable(bus && (v & OHare::kIde0Enable));
        ide_[1].enable(bus && (v & kIde1Enable));
        if (ideDisk_) ideDisk_->setResetLine(!(v & OHare::kIde0ResetHigh));
        if (cdRom_) cdRom_->setResetLine(!(v & Heathrow::kIde1ResetHigh));
        constexpr uint32_t kEthernetOn = Heathrow::kEthernetEnable | Heathrow::kEthernetTransceiver;
        ethernet_.setLines((v & kEthernetOn) == kEthernetOn, v & Heathrow::kEthernetReset);
    }

    // the ethernet channels' status bits, as Apple's driver selects them (BMacEnetPrivate.cpp)
    static constexpr uint8_t kFrameGone = 1u << 5, kEndOfPacket = 1u << 6;
    std::vector<uint8_t> received_;
    size_t receivedTaken_ = 0;
    // a frame and its status over as many buffers as they take
    void pumpEthernetReceive() {
        DbdmaChannel& c = grandCentral_.channel(GrandCentral::kEthernetReceive);
        if (received_.empty() || !c.receives()) return;
        const size_t left = received_.size() - receivedTaken_;
        const unsigned n = unsigned(std::min<size_t>(left, c.left()));
        const bool last = n == left;
        const uint8_t* from = received_.data() + receivedTaken_;
        receivedTaken_ += n;
        c.setStatusBits(kEndOfPacket, last);
        c.put(from, n);
        if (last) {
            received_.clear();
            c.endTransfer();
        }
    }

    // --- the parts' dma ---
    void pumpParts() override {
        DbdmaChannel& c = grandCentral_.channel(GrandCentral::kScsi0);
        while (!stopped() && (c.sends() || c.receives())) {
            const unsigned n = std::min({mesh_.dmaBytes(), c.left(), 2u});
            if (n == 0) return;
            uint8_t b[2] = {};
            if (c.sends()) {
                if (!c.take(b, n)) return;
                for (unsigned i = 0; i < n; ++i) mesh_.dmaWrite(b[i]);
            } else {
                for (unsigned i = 0; i < n; ++i) b[i] = mesh_.dmaRead();
                if (!c.put(b, n)) return;
            }
        }
    }
    // a line's words at once, then the time the timing register gives them
    static constexpr unsigned kIdeWords = 16;
    void scheduleIdePump(unsigned n) {
        if (idePumping_[n]) return;
        idePumping_[n] = true;
        machine_.scheduler().scheduleAfter(pciTicks(kIdeWords * ide_[n].dmaClocks()), [this, n] {
            idePumping_[n] = false;
            DbdmaChannel& c = grandCentral_.channel(n ? GrandCentral::kIde1 : GrandCentral::kIde0);
            unsigned moved = 0;
            while (moved < kIdeWords && !stopped() && ide_[n].moveWord(c)) ++moved;
            if (moved == kIdeWords) scheduleIdePump(n);
        }, "IDE DMA");
    }
    // a pio cycle holds the bus for the timing register's clocks
    unsigned partWaitStates(const BusCycle& c) override {
        const uint32_t first = grandCentral_.base() + GrandCentral::kDeviceBase + OHare::kIde0Window * GrandCentral::kDeviceStride;
        const uint32_t in = uint32_t(c.address) - first, n = in / GrandCentral::kDeviceStride;
        if (n > 1 || in % GrandCentral::kDeviceStride >= OHareIde::kTiming) return 0;
        const Tick bus = busTicks();
        return unsigned((pciTicks(ide_[n].pioClocks()) * (c.size > 2 ? 2 : 1) + bus - 1) / bus);
    }

    // --- the 750's bus tenures, in 66.82 MHz clocks. grackle's timing registers are not decoded:
    // sdram at cas latency 3, 3 clocks ras to cas and precharge (DN ch. 4), the 64-bit rom's bursts ---
    static constexpr unsigned kAddressOnlyClocks = 2, kRegisterClocks = 6, kLaterBeats = 3;
    static constexpr unsigned kRamPageFirst = 6, kRamActivate = 3, kRamPrecharge = 3, kRamBeat = 1;
    static constexpr unsigned kRomFirst = 10, kRomBeat = 4;
    static constexpr unsigned kPciReadClocks = 6, kPciWriteClocks = 4;
    static constexpr uint32_t kRamRow = 4096;
    void timeTenure(Transfer t, uint32_t a, bool starting) override {
        if (!starting) return;
        const auto clocks = [&](unsigned n) { Board::spend(Tick(n) * busTicks()); };
        if (t == Transfer::AddressOnly) {
            ++steady_.count;
            return clocks(kAddressOnlyClocks);
        }
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        const bool burst = t == Transfer::BurstRead || t == Transfer::BurstWrite;
        const unsigned later = burst ? kLaterBeats : 0;
        const bool ram = a < Grackle::kRamSpace, rom = a >= 0xFF800000;
        steady_.count += burst && (ram || (rom && !write));
        if (ram) {
            const uint32_t row = a / kRamRow;
            const bool hit = row == openRow_;
            openRow_ = row;
            return clocks((hit ? kRamPageFirst : kRamPrecharge + kRamActivate + kRamPageFirst) + later * kRamBeat);
        }
        if (rom) return clocks(kRomFirst + later * kRomBeat);
        if (a >= Grackle::kConfigAddress) return clocks(kRegisterClocks);
        Board::spend(pciTicks(write ? kPciWriteClocks : kPciReadClocks));
    }
    // what a line's time hangs on: the open row
    struct Steady final : PpcProcessor::SteadyTransfers {
        explicit Steady(PowerMacintoshG3& m) : mac(m) {}
        void hold(unsigned slot) override { held[slot] = {mac.openRow_, mac.writesDone()}; }
        // no pass begins behind a posted write, which its first transfer would wait for
        bool same(unsigned slot) const override {
            return held[slot].writesDone && mac.writesDone() && held[slot].openRow == mac.openRow_;
        }
        void measure(unsigned) override {}
        void repeat(unsigned, unsigned long long) override {}
        struct Held {
            uint32_t openRow = 0;
            bool writesDone = false;
        };
        PowerMacintoshG3& mac;
        std::array<Held, kSlots> held;
    } steady_{*this};
    PpcProcessor::SteadyTransfers* steadyTransfers() override { return &steady_; }
    uint32_t openRow_ = ~0u;

    // --- nvram: 8 KB, a register each ---
    struct Nvram : Device {
        std::array<uint8_t, kNvramBytes> bytes{};
        std::string name_ = "NVRAM";
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            uint8_t& b = bytes[(uint32_t(a) >> 4) % kNvramBytes];
            if (c.kind == AccessKind::Write) {
                b = uint8_t(c.data);
                c.completeWrite();
            } else {
                c.completeRead(b);
            }
        }
    };

    const Model& model_;
    BoardRegister boardRegister_;
    std::array<std::unique_ptr<IicEeprom>, kDimmSockets> presence_;
    // the board's clock chip on the same bus (sheet 8), its settings kept; the bus runs at its strap
    Athens clockChip_{iicDataLine_, iicClockLine_};
    // the personality card's, after its codec
    static constexpr uint8_t kCodecInput = 0b001;  // what the rom and Mac OS select
    Tda7433 toneControl_{iicDataLine_, iicClockLine_};
    // its identity, as a real 266 MHz desktop's device tree shows it
    static constexpr uint8_t kCardAddress = 0xA6 >> 1;
    IicEeprom cardIdentity_{iicDataLine_, iicClockLine_, kCardAddress, IicEeprom::cardIdentity({"Whisper", 1, "awacs"})};
    std::unique_ptr<WingsCard> avCard_;
    std::unique_ptr<Mach64> rage_;
    Mesh mesh_{"MESH", scsiBus_, 4, kMeshClock};
    std::array<OHareIde, 2> ide_{OHareIde{"IDE 0 (Heathrow)"}, OHareIde{"IDE 1 (Heathrow)"}};
    std::unique_ptr<AtaDisk> ideDisk_;
    AtapiCdRom* cdRom_ = nullptr;
    Bmac ethernet_{"BMac"};
    bool idePumping_[2] = {};
    Nvram nvram_;
    PciCards cards_;
};

}  // namespace happymac
