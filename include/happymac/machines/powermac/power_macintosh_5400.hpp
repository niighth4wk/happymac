// power_macintosh_5400.hpp - the power macintosh 5400 and 6400: a 603e, psx, o'hare and valkyrie-ar;
//                            the 5500 and 6500: psx+ on a 50 MHz bus, and ati's 3D RAGE II;
//                            the 4400: the board in a pc's form (LPX-40), and ati's 264VT
// references: Power Macintosh 5400 Developer Note ("DN"); Performa 6400 Developer Note ("6400 DN");
//             Power Macintosh 6500 schematic 051-0577 (the same board family); ROM 6F5724C0 (its cold start and Open Firmware);
//             Power Macintosh 4400 Developer Note ("4400 DN") and schematic TANZANIA; ROM 58F03416 (its Open Firmware);
//             Heathrow ERS 0.3; MPC603e & EC603e RISC Microprocessors User's Manual ("603UM")

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/cpu/ppc/ppc603.hpp"
#include "happymac/devices/controllers/l2_cache.hpp"
#include "happymac/devices/controllers/ohare.hpp"
#include "happymac/devices/controllers/psx.hpp"
#include "happymac/devices/ide/atapi_cdrom.hpp"
#include "happymac/devices/ide/ohare_ide.hpp"
#include "happymac/devices/network/ethernet_cs2_card.hpp"
#include "happymac/devices/network/modem_ethernet_card.hpp"
#include "happymac/devices/scsi/mesh.hpp"
#include "happymac/devices/expansion/compact_flash_card.hpp"
#include "happymac/devices/expansion/sram_card.hpp"
#include "happymac/devices/expansion/pci1130.hpp"
#include "happymac/devices/video/ct65550.hpp"
#include "happymac/devices/video/valkyrie.hpp"
#include "happymac/machines/powermac/pci_cards.hpp"
#include "happymac/machines/powermac/pci_io_board.hpp"

namespace happymac {

// a 603e or 603ev on psx's bus, its pci with o'hare, and valkyrie-ar with 1 MB of its own (DN ch. 2)
template <class Core> class PowerMacintosh5400Board : public PciIoBoard<Core, OHare> {
    using Board = PciIoBoard<Core, OHare>;

public:
    struct Model {
        const char* name;
        Hertz cpuClock;
        unsigned pll;         // hid1's PLL_CFG0-3 (603UM table 2-3)
        unsigned halfClocks;  // processor clocks in two bus clocks
        // the box id pins the case grounds, and its pci slots
        uint32_t groundedIds;
        unsigned pciSlots;
        const Monitor* builtIn;  // null for a monitor port
        bool plus = false;       // the later board: psx+, no memory of its own, the RAGE for valkyrie
        bool lpx = false;        // the 4400's: psx, no memory of its own, the 264VT for valkyrie
        // a powerbook: a power management unit for cuda, the 65550 for valkyrie, a media bay
        bool portable = false;
        constexpr bool ati() const { return (plus || lpx) && !portable; }
        // the graphics chip on pci, not valkyrie
        constexpr bool pciVideo() const { return plus || lpx || portable; }
    };
    using Board::stopped; using Board::kNvramBytes; using Board::kNvramParameterRam;
    using Board::kRomBase; using Board::kRomBytes; using Board::kPciClockHz;
    static constexpr Hertz kBusClock = 40'000'000;      // DN ch. 1
    static constexpr Hertz kPlusBusClock = 50'000'000;  // 5500 and 6500 DN ch. 1
    Hertz busClock() const { return model_.plus ? kPlusBusClock : kBusClock; }
    static constexpr Model k5400at100{"Power Macintosh 5400/100", 100'000'000, 6, 5, 0, 1, &kMonitorMultipleScan15};
    static constexpr Model k5400at120{"Power Macintosh 5400/120", 120'000'000, 8, 6, 0, 1, &kMonitorMultipleScan15};
    // the 6400: a tower on the same board, two slots and a monitor port (6400 DN ch. 1, 3, 4).
    // its case grounds BOXID0: the rom takes that, or all three grounded, for a 6400
    static constexpr uint32_t kTowerIds = 1u << 4;
    // 4.5 and 5 times the bus: the settings are the rom's table's, at $FFF0_34B0
    static constexpr Model k6400at180{"Power Macintosh 6400/180", 180'000'000, 7, 9, kTowerIds, 2, nullptr};
    static constexpr Model k6400at200{"Power Macintosh 6400/200", 200'000'000, 11, 10, kTowerIds, 2, nullptr};
    // the 5500 and 6500: 4.5 to 6 times 50 MHz (603UM table 2-3)
    static constexpr Model k5500at225{"Power Macintosh 5500/225", 225'000'000, 7, 9, 0, 1, &kMonitorMultipleScan15, true};
    static constexpr Model k5500at250{"Power Macintosh 5500/250", 250'000'000, 11, 10, 0, 1, &kMonitorMultipleScan15, true};
    static constexpr Model k6500at225{"Power Macintosh 6500/225", 225'000'000, 7, 9, kTowerIds, 2, nullptr, true};
    static constexpr Model k6500at250{"Power Macintosh 6500/250", 250'000'000, 11, 10, kTowerIds, 2, nullptr, true};
    static constexpr Model k6500at275{"Power Macintosh 6500/275", 275'000'000, 9, 11, kTowerIds, 2, nullptr, true};
    static constexpr Model k6500at300{"Power Macintosh 6500/300", 300'000'000, 13, 12, kTowerIds, 2, nullptr, true};

    // the powerbook 3400: 4.5, 5 and 6 times 40 MHz (its DN ch. 1, 2)
    // CPUID1 low is the 3400 (gestalt 306), high the 2400 (307), with CPUID2 or 3 low: the rom's $FFC0F478
    // the panel's sense lines are the last field's: code 1, toshiba's 12.1" tft (the rom's "chips65550" table)
    static constexpr uint32_t kPortableIds = 3u << 5 | 6u << 28;
    static constexpr Model k3400at180{"Macintosh PowerBook 3400c/180", 180'000'000, 7, 9, kPortableIds, 0, nullptr, false, false, true};
    static constexpr Model k3400at200{"Macintosh PowerBook 3400c/200", 200'000'000, 11, 10, kPortableIds, 0, nullptr, false, false, true};
    static constexpr Model k3400at240{"Macintosh PowerBook 3400c/240", 240'000'000, 13, 12, kPortableIds, 0, nullptr, false, false, true};

    // the first powerbook g3: 5 times 50 MHz (its DN ch. 1); the rom's $FFC0F4F8 takes CPUID 6 for it
    static constexpr uint32_t kPortableG3Ids = 1u << 5 | 6u << 28;
    static constexpr Model kPowerBookG3{"Macintosh PowerBook G3", 250'000'000, 11, 10, kPortableG3Ids, 0, nullptr, true, false, true};

    // the 4400: 5 times 40 MHz; CPUID3-1 grounded (schematic TANZANIA sheet 26)
    static constexpr uint32_t kLpxIds = 7u << 5;
    static constexpr Model k4400at200{"Power Macintosh 4400/200", 200'000'000, 11, 10, kLpxIds, 2, nullptr, false, true};

    static constexpr Hertz kMeshClock = 45'000'000;  // DN ch. 2, "O'Hare IC"
    static constexpr size_t kSolderedRam = 8u << 20, kVramBytes = 1u << 20;
    static constexpr unsigned kDimmSockets = 2;
    // the board's id in psx's first register: 0 is "AAPL,e407" (the rom's Open Firmware)
    static constexpr uint32_t kBoardId = 0, kLpxBoardId = 2u << 16,  // 2 is "AAPL,e826"
                              kPortableBoardId = 1u << 16;            // "AAPL,3400/2400"

    // --- valkyrie-ar's 16 MB on the processor bus (the rom's "valkyrie" node) ---
    static constexpr uint32_t kVideoBase = 0xF1000000, kClutBase = 0xF1304000, kVideoRegisters = 0xF130A000;
    static constexpr unsigned kVideoStride = 8;

    // the two pairs of push buttons (DN ch. 1), in the register's order
    static constexpr std::array<const char*, OHare::kButtons> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Intensity Down", "Intensity Up"};
    void frontPanelButton(unsigned n, bool down) { grandCentral_.pressButton(n, down); }

    PowerMacintosh5400Board(RomImage rom, std::vector<uint8_t> cudaRom, size_t ramBytes, const Model& model = k5400at100,
                            size_t videoRamBytes = 0)
        : Board(model.name, std::move(rom), std::move(cudaRom), model.cpuClock, "unassigned space (PSX's timeout)",
                "PSX", kBridge),
          model_(model),
          psx_(model.portable ? kPortableBoardId : model.lpx ? kLpxBoardId : kBoardId,
               model.portable && model.plus ? Psx::k50MHzBackside : model.plus ? Psx::k50MHz : Psx::k40MHz) {
        fitRam(ramBytes);
        clocksPerTimeBase_ = 2 * model.halfClocks;  // four bus clocks (603UM 2.1.1)
        cpu_.setClockConfiguration(model.pll);
        configureClocks(kTimeoutClocks, {busClock()});
        // mesh times the bus itself
        scsiBus_.useScheduler(machine_.scheduler(), 0);
        followClock();
        configureDecoder();
        if (model.portable) this->fitPowerManager();
        configureWiring();
        attachProcessor();
        grandCentral_.groundIds(model.groundedIds);
        if (model.ati()) fitAti(videoRamBytes);
        if (model.portable) fitPanelVideo();
        if (model.portable) fitPcCards();
        if (model.portable) fitBay();
        if (model.portable) bayChanged();
        if (model.portable) fitCache(true);
        // 512 KB behind the 750 (powerbook g3 DN ch. 1)
        if constexpr (requires { cpu_.fitBacksideCache(size_t{}); }) cpu_.fitBacksideCache(kBacksideBytes);
        if (model.portable) grandCentral_.attachLinkMode();
        if (model.builtIn) showOn(*model.builtIn);
    }
    // the 6400's port, and the 4400's; a powerbook's beside its panel
    void connectMonitor(const Monitor& m) {
        if (panel_) external_ = &m;
        else if (!model_.builtIn) showOn(m);
    }
    bool externalMonitorConnected() const { return panel_ && external_->width; }
    bool externalScreen(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        if (!externalMonitorConnected() || !panel_->crtScreen(rgb, width, height)) return false;
        for (uint32_t& p : rgb) p = external_->shown(p);
        return true;
    }
    const Model& model() const { return model_; }

    Psx& psx() { return psx_; }
    const L2Cache& l2Cache() const { return cache_; }
    Mesh& mesh() { return mesh_; }
    Valkyrie& valkyrie() { return valkyrie_; }
    // the 4400's, 5500's and 6500's graphics chip; null on the others
    Mach64* rage() { return rage_.get(); }
    // the pci powerbooks'; null on the others
    Ct65550* panel() { return panel_.get(); }
    Pci1130* pcCards() { return pcCards_.get(); }
    unsigned long long frames() const { return panel_ ? panel_->frames() : rage_ ? rage_->frames() : valkyrie_.verticalInterrupts(); }
    OHareIde& ide() { return ide_[0]; }
    Ram& ram() { return psx_.ram(); }
    std::array<uint8_t, kNvramBytes>& nvram() { return nvram_.bytes; }

    // a powerbook's hdi-30 disk adapter: the rom looks at power-on (3400 DN ch. 5, "SCSI Disk Mode")
    void connectScsiDiskAdapter(bool connected) { grandCentral_.setLinkMode(!connected); }

    // the cache dimm, before power-on (DN ch. 4)
    static constexpr uint32_t kCacheBytes = 256u << 10;
    static constexpr size_t kBacksideBytes = 512u << 10;
    void fitCache(bool fitted) {
        // the 3400's 256 KB are soldered (its DN ch. 2); the g3 has none on the bus
        if (model_.portable) fitted = !model_.plus;
        psx_.fitCache(fitted);
        cache_.fit(fitted ? kCacheBytes : 0);
    }

    // --- the internal ide drive, before power-on ---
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
        ideDisk_->onDmaRequest([this] { scheduleIdePump(); });
        followFeatures(grandCentral_.featureControl());
    }
    AtaDisk* ideDisk() { return ideDisk_.get(); }
    // the 4400's cd-rom drive, alone on the second channel (schematic TANZANIA sheet 17)
    bool attachCdRom(AtapiCdRom& drive) {
        if (!model_.lpx) return false;
        cdRom_ = &drive;
        drive.attachClock(machine_.scheduler(), machine_.clock().masterRate());
        drive.onInterrupt([this](bool on) { grandCentral_.setSource(OHare::kIde1Interrupt, on); });
        ide_[1].attachDrive(cdRom_);
        followFeatures(grandCentral_.featureControl());
        return true;
    }

    // --- the powerbooks' expansion bay: one module, swapped while running (3400 DN ch. 4) ---
    enum class BayModule { Empty, Floppy, Ide, CdRom };
    BayModule bayModule() const { return bayModule_; }
    void setBayModule(BayModule m) {
        if (!model_.portable || m == bayModule_) return;
        // one module comes out before another goes in
        if (bayModule_ != BayModule::Empty && m != BayModule::Empty) setBayModule(BayModule::Empty);
        bayModule_ = m;
        if (m == BayModule::Empty)
            grandCentral_.clearFeatures(OHare::kBayPciEnable | OHare::kIde1Enable | OHare::kBayFloppyEnable |
                                        OHare::kBayResetHigh);
        bayChanged();
    }
    void fitBayIdeDisk(std::vector<uint8_t> blocks) {
        if (!model_.portable) return;
        const size_t n = blocks.size() / AtaDisk::kSectorBytes;
        bayDisk_ = std::make_unique<AtaDisk>("bay IDE disk", std::move(blocks), driveIdentity(n));
        bayDisk_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        bayDisk_->onInterrupt([this](bool on) { bayAsks(BayModule::Ide, on); });
        bayDisk_->onDmaRequest([this] { scheduleIdePump(1); });
        bayChanged();
    }
    AtaDisk* bayIdeDisk() { return bayDisk_.get(); }
    AtapiCdRom* bayCdRom() { return bayCdRom_.get(); }

    // --- the powerbooks' two pc card sockets, 0 the first the rom names; a card goes in and out while running ---
    bool insertPcCard(unsigned socket, std::vector<uint8_t> image, PcCardKind kind = PcCardKind::CompactFlash) {
        if (!pcCards_ || socket >= Pci1130::kSockets) return false;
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
        pcCards_->setCard(socket, card.get());
        this->powerBookPower()->setCardIn(socket, true);
        return true;
    }
    void removePcCard(unsigned socket) {
        if (!pcCards_ || socket >= Pci1130::kSockets) return;
        pullPcCard(socket);
        pcCard_[socket].reset();
    }
    // the machine's ejector pushed one out: it stays to be read until removed
    void onPcCardEjected(std::function<void(unsigned)> f) { pcCardEjected_ = std::move(f); }
    bool pcCardIn(unsigned socket) const { return pcCards_ && socket < Pci1130::kSockets && pcCards_->card(socket); }
    PcCard* pcCard(unsigned socket) { return socket < Pci1130::kSockets ? pcCard_[socket].get() : nullptr; }

    // --- the pci slot (DN ch. 4), or the 6400's two: AD13 and 14, INT_3 and INT_5 ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) {
        return cards_.fit(fits, machine_, grandCentral_, [this](const std::string& what) { stop(what); }, bandit_.bus(),
                          nullptr, model_.pciSlots, model_.lpx ? kLpxSlotLines : kSlotLines);
    }
    PciCards& pciCards() { return cards_; }

    // --- the communications slot's ethernet card, before power-on (DN ch. 4) ---
    // on a powerbook the ethernet-only card in its pci expansion slot (3400 DN ch. 3)
    void fitEthernet(bool fitted) {
        if (!fitted || ethernet_) return;
        ethernet_ = std::make_unique<EthernetCs2Card>();
        Dec21041& chip = ethernet_->controller();
        chip.attach(machine_.scheduler(), machine_.clock().masterRate(), kPciClockHz,
                    [this](uint32_t a, unsigned n, uint8_t* p, bool write) { return masterCycle(a, n, p, write); });
        chip.onNotBuilt([this](const std::string& what) { stop(what); });
        const unsigned line = model_.portable ? kExpansionLine : model_.lpx ? kLpxCommunicationsLine : kCommunicationsLine;
        chip.onInterrupt([this, line](bool on) { grandCentral_.setExternal(line, on); });
        bandit_.bus().attach(chip, model_.portable ? kExpansionIdsel
                                   : model_.lpx    ? kLpxCommunicationsIdsel
                                                   : kCommunicationsIdsel);
    }
    EthernetCs2Card* ethernetCard() { return ethernet_.get(); }

    // the powerbooks' ethernet and modem card in its place, before power-on (3400 DN ch. 3)
    void fitModemEthernet(bool fitted) {
        if (!fitted || modemCard_ || ethernet_ || !model_.portable) return;
        modemCard_ = std::make_unique<ModemEthernetCard>(
            machine_,
            ModemEthernetCard::Clocks{this->pciTicks(this->kDmaCommandPciClocks), machine_.clock().ticksPerCycle(this->kAudioClock),
                                      double(kPciClockHz), double(this->kSccClock), double(this->kSccRtxcClock)},
            [this](uint32_t a, unsigned n, uint8_t* p, bool write) { return masterCycle(a, n, p, write); },
            [this](const std::string& what) { stop(what); });
        modemCard_->ohare().onCpuInterrupt([this](bool on) { grandCentral_.setExternal(kExpansionLine, on); });
        bandit_.bus().attach(modemCard_->ethernet(), kModemCardEthernetIdsel);
        bandit_.bus().attach(modemCard_->ohare(), kExpansionIdsel);
    }
    ModemEthernetCard* modemCard() { return modemCard_.get(); }

    // --- the picture ---
    bool screen(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        if (rage_) return rage_->screen(rgb, width, height);
        if (panel_) {
            if (panel_->panelDrives()) return panel_->screen(rgb, width, height);
            // the crt engine alone runs: the panel is dark
            width = kPanelWidth, height = kPanelHeight;
            rgb.assign(size_t(width) * height, 0);
            return true;
        }
        if (!valkyrie_.running()) return false;
        width = valkyrie_.width();
        height = valkyrie_.height();
        const unsigned row = valkyrie_.rowBytes(), bits = valkyrie_.bitsPerPixel();
        const Monitor& monitor = valkyrie_.monitor();
        const uint8_t* fb = vram_.data() + Valkyrie::kScreenOffset;
        const size_t end = vram_.size() - Valkyrie::kScreenOffset;
        std::array<uint32_t, 256> palette;
        for (unsigned i = 0; i < palette.size(); ++i) palette[i] = monitor.shown(valkyrie_.clutEntry(i));
        rgb.assign(size_t(width) * height, 0);
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                const size_t at = size_t(y) * row + size_t(x) * bits / 8;
                if (at + (bits + 7) / 8 > end) return true;
                rgb[size_t(y) * width + x] =
                    bits == 16 ? monitor.shown(valkyrie_.directColour(uint16_t(fb[at] << 8 | fb[at + 1])))
                               : palette[fb[at] >> (8 - bits - x * bits % 8) & ((1u << bits) - 1)];
            }
        return true;
    }

private:
    using Board::machine_; using Board::cpu_; using Board::bandit_; using Board::grandCentral_; using Board::scsiBus_;
    using Board::clocksPerTimeBase_; using Board::iicDataLine_; using Board::iicClockLine_; using Board::elsewhere_;
    using Board::stop; using Board::configureClocks; using Board::followClock; using Board::attachProcessor;
    using Board::addRule; using Board::addRomRule; using Board::configureIo; using Board::resetIo; using Board::pciTicks;
    using Board::masterCycle; using Board::schedulePump; using Board::writesDone;
    using typename Board::Transfer;

    // bandit's identity and registers, and a second mask at $60 (the rom at $FFF0_3144);
    // Open Firmware reads empty slots with machine checks off and looks for all ones
    static constexpr unsigned kSecondMask = 0x60;
    static constexpr Bandit::Kind kBridge{Bandit::kIdentity, Bandit::kClass, Bandit::kAddressMask, true, kSecondMask};
    // no source gives psx's timeout: grand central boards' memory controllers use this
    static constexpr unsigned kTimeoutClocks = 1024;

    // the slots' external interrupts (the rom's slot table; schematic 051-0577 sheets 6, 7)
    static constexpr std::array<unsigned, 2> kSlotLines = {3, 5};
    // the 4400's: AD13 and 14, INT_3 and INT_4 (the rom's slot table for "AAPL,e826")
    static constexpr std::array<unsigned, 2> kLpxSlotLines = {3, 4};

    // 8 MB on the board, then the largest dimms: one bank up to 32 MB, two at 64 (DN table 4-1)
    void fitRam(size_t total) {
        constexpr size_t kMb = 1u << 20;
        // the later board's two sockets are all it has (5500 and 6500 DN ch. 2, "System RAM")
        const size_t soldered = model_.ati() ? 0 : kSolderedRam;
        if (model_.lpx) return fitLpxRam(total);
        if (model_.portable) return fitPortableRam(total);
        const unsigned first = model_.plus ? 0 : 1;
        if (soldered) psx_.fitBank(0, soldered);
        size_t left = total > soldered ? total - soldered : 0;
        for (unsigned socket = 0; socket < kDimmSockets && left; ++socket) {
            for (size_t dimm : {64 * kMb, 32 * kMb, 16 * kMb, 8 * kMb, 4 * kMb}) {
                if (dimm > left) continue;
                const unsigned bank = first + 2 * socket;
                psx_.fitBank(bank, std::min(dimm, 32 * kMb));
                if (dimm > 32 * kMb) psx_.fitBank(bank + 1, dimm - 32 * kMb);
                left -= dimm;
                break;
            }
        }
    }

    // the 4400's three sockets: the first has one bank (4400 DN ch. 4; schematic TANZANIA sheet 5)
    void fitLpxRam(size_t left) {
        constexpr size_t kMb = 1u << 20;
        for (unsigned socket = 0; socket < 3 && left; ++socket)
            for (size_t dimm : {64 * kMb, 32 * kMb, 16 * kMb, 8 * kMb}) {
                if (dimm > left || (socket == 0 && dimm > 32 * kMb)) continue;
                const unsigned bank = socket ? 2 * socket - 1 : 0;
                psx_.fitBank(bank, std::min(dimm, 32 * kMb));
                if (dimm > 32 * kMb) psx_.fitBank(bank + 1, dimm - 32 * kMb);
                left -= dimm;
                break;
            }
    }

    // 16 MB on the board, then the card's four banks of 4 to 32 MB (3400 DN ch. 4, "RAM Banks")
    void fitPortableRam(size_t total) {
        constexpr size_t kMb = 1u << 20;
        const size_t kBoard = (model_.plus ? 32 : 16) * kMb;
        psx_.fitBank(0, kBoard);
        size_t left = total > kBoard ? total - kBoard : 0;
        for (unsigned bank = 1; bank < Psx::kBanks && left; ++bank)
            for (size_t size : {32 * kMb, 16 * kMb, 8 * kMb, 4 * kMb}) {
                if (size > left) continue;
                psx_.fitBank(bank, size);
                left -= size;
                break;
            }
    }

    // --- the RAGE: pci device 18, o'hare's external interrupt 4 (the rom's slot table for "AAPL,e411") ---
    static constexpr unsigned kRageIdsel = 18, kRageLine = 4;
    static constexpr size_t kRageVram = 2u << 20;  // sgram (5500 and 6500 DN ch. 1)
    // the 264VT: device 17 on external interrupt 2 (schematic TANZANIA sheets 12, 15); its memory is a
    // dimm, edo dram up to 2 MB and synchronous at 4 (4400 DN ch. 2)
    static constexpr unsigned kVtIdsel = 17, kVtLine = 2;
    static constexpr size_t kMostEdo = 2u << 20;
    void fitAti(size_t videoRam) {
        if (model_.lpx) {
            const size_t bytes = videoRam ? videoRam : kMostEdo;
            rage_ = std::make_unique<Mach64>("ATI-264VT", Mach64::Fitting{{}, bytes, Mach64::Chip::Vt, bytes <= kMostEdo});
        } else {
            rage_ = std::make_unique<Mach64>("3D RAGE II", Mach64::Fitting{{}, kRageVram, Mach64::Chip::RageII});
        }
        rage_->onNotBuilt([this](const std::string& what) { stop(what); });
        rage_->attachClock(machine_);
        rage_->attachMaster(this->pciClockHz(), [this](uint32_t a, unsigned n, uint8_t* p, bool write) { return masterCycle(a, n, p, write); });
        const unsigned line = model_.lpx ? kVtLine : kRageLine;
        rage_->onInterrupt([this, line](bool on) { grandCentral_.setExternal(line, on); });
        bandit_.bus().attach(*rage_, model_.lpx ? kVtIdsel : kRageIdsel);
    }
    // the 65550: device 17, a megabyte, no interrupt pin (3400 DN ch. 2; its rom's slot table)
    static constexpr unsigned kPanelIdsel = 17;
    static constexpr size_t kPanelVram = 1u << 20, kPanelG3Vram = 2u << 20;  // powerbook g3 DN ch. 1
    static constexpr unsigned kPanelWidth = 800, kPanelHeight = 600;
    // the connector's pin 11 is general purpose pin 1: an apple cable's adapter ties it to vertical sync,
    // a vga cable grounds it, and it floats high alone (3400 DN ch. 3, "Monitor Sense Codes")
    // the powerbook g3's is pin 0: its driver reads that one on a 65554 ($91D8)
    static constexpr uint8_t kVgaIdPin = 1u << 1, kG3VgaIdPin = 1u << 0;
    uint8_t panelPins(uint8_t driven, uint8_t drives) const {
        uint8_t pins = uint8_t(driven | uint8_t(~drives));
        const uint8_t id = model_.plus ? kG3VgaIdPin : kVgaIdPin;
        if (drives & id || !external_->width) return pins;
        const bool vga = external_ == &kMonitorVga;
        if (vga || !panel_->verticalSync()) pins = uint8_t(pins & ~id);
        return pins;
    }
    void fitPanelVideo() {
        panel_ = model_.plus ? std::make_unique<Ct65550>("65554", kPanelG3Vram, Ct65550::k65554)
                             : std::make_unique<Ct65550>("65550", kPanelVram);
        panel_->attachClock(machine_);
        bandit_.bus().attach(*panel_, kPanelIdsel);
        panel_->setPins([this](uint8_t driven, uint8_t drives) { return panelPins(driven, drives); });
        grandCentral_.attachMonitorSense([this](uint8_t released) { return external_->levels(released); });
    }
    // the pc card bridge: device 19, a socket on each of external interrupts 2 and 3 (the 3400 rom's slot table)
    static constexpr unsigned kPcCardIdsel = 19, kPcCardLine = 2;
    void pullPcCard(unsigned socket) {
        pcCards_->setCard(socket, nullptr);
        this->powerBookPower()->setCardIn(socket, false);
    }
    void fitPcCards() {
        this->powerBookPower()->onCardEjected([this](unsigned socket) {
            pullPcCard(socket);
            if (pcCardEjected_) pcCardEjected_(socket);
        });
        pcCards_ = std::make_unique<Pci1130>("PCI1130");
        pcCards_->onInterrupt([this](unsigned socket, bool on) { grandCentral_.setExternal(kPcCardLine + socket, on); });
        bandit_.bus().attach(*pcCards_, kPcCardIdsel);
    }
    void showOn(const Monitor& m) {
        if (rage_) rage_->connectMonitor(m);
        else valkyrie_.connectMonitor(m);
    }

    Tick busTicks() override { return machine_.clock().ticksPerCycle(busClock()); }
    uint8_t* dramBytes(uint32_t a, unsigned n) override { return psx_.memoryBytes(a, n); }
    const uint32_t& dramChanges() override { return psx_.changes(); }
    void resetDevices() override {
        psx_.reset();
        cache_.invalidate();
        for (Device* d : {static_cast<Device*>(&valkyrie_), static_cast<Device*>(&mesh_),
                          static_cast<Device*>(&ide_[0]), static_cast<Device*>(&ide_[1])}) {
            d->reset(true);
            d->reset(false);
        }
        cards_.reset();
        if (rage_) rage_->reset();
        if (panel_) panel_->reset();
        if (pcCards_) pcCards_->reset();
        resetIo();
        if (model_.portable) bayChanged();
        if (ethernet_) ethernet_->controller().reset();
        if (modemCard_) modemCard_->reset();
    }

    void configureDecoder() {
        addRule("RAM (PSX)", 0x80000000, 0, 0x7FFFFFFF, psx_.dram());
        addRomRule();
        if (!model_.pciVideo()) {
            addRule("VRAM (Valkyrie)", ~Address(kVramBytes - 1) & 0xFFFFFFFF, kVideoBase, kVramBytes - 1, vram_);
            addRule("Valkyrie CLUT", 0xFFFFF000, kClutBase, 0xFFF, valkyrie_.clut());
            addRule("Valkyrie", 0xFFFFF000, kVideoRegisters, 0xFFF, valkyrie_);
        }
        addRule("PSX", 0xFFFFFF00, Psx::kRegisterBase, 0xFF, psx_.registers());
        addRule("PCI", 0, 0, 0xFFFFFFFF, elsewhere_);
    }

    void configureWiring() {
        Scheduler& s = machine_.scheduler();
        const auto unbuilt = [this](const std::string& what) { stop(what); };
        configureIo();
        using G = GrandCentral;
        grandCentral_.attachWindow(G::kScsi0Window, mesh_, 0x10, 0xF0);
        grandCentral_.attachWindow(OHare::kIde0Window, ide_[0], 0x1000, 0, 0x1000);
        if (model_.portable) {
            grandCentral_.attachWindow(OHare::kIde1Window, ide_[1], 0x1000, 0, 0x1000);
            grandCentral_.onTransfer(G::kIde1, [this] { scheduleIdePump(1); });
        }
        if (model_.lpx) {
            grandCentral_.attachWindow(OHare::kIde1Window, ide_[1], 0x1000, 0, 0x1000);
            grandCentral_.attachWindow(G::kDevice1, configuration_, 0x1000, 0, 2);
        }
        // a byte every 16, across 128 KB (the rom's nvram node)
        for (unsigned i = 0; i < OHare::kNvramWindows; ++i)
            grandCentral_.attachWindow(OHare::kNvramWindow + i, nvram_, 0x10, 0x1FFF0, 1, i * G::kDeviceStride);
        grandCentral_.onFeatures([this](uint32_t v) { followFeatures(v); });
        grandCentral_.onTransfer(G::kIde0, [this] { scheduleIdePump(); });

        // --- mesh: its three pins are its channel's s7 to s5 ---
        mesh_.attachClock(s, machine_.clock());
        mesh_.onNotBuilt(unbuilt);
        mesh_.onLines([this] {
            DbdmaChannel& c = grandCentral_.channel(G::kScsi0);
            c.setStatusField(Mesh::kChannelBits, mesh_.channelStatus());
            grandCentral_.setSource(OHare::kMeshInterrupt, mesh_.interruptRequest());
            if (mesh_.dmaRequest()) schedulePump();
        });
        grandCentral_.onTransfer(G::kScsi0, [this] { schedulePump(); });

        // --- video ---
        if (model_.pciVideo()) return;
        clockChip_.emplace(iicDataLine_, iicClockLine_, 0x28);
        valkyrie_.attachClock(s, machine_.clock());
        valkyrie_.attachInterrupt(videoInterrupt_);
        videoInterrupt_.observe([this](bool high) { grandCentral_.setExternal(kValkyrieLine, !high); });
    }
    // o'hare's external interrupt (the "valkyrie" node's, 24)
    static constexpr unsigned kValkyrieLine = 4;

    // the communications slot: the rom's slot table, device $11 on interrupt 22; AD17 and
    // INT_2 on the 6500, the same family (schematic 051-0577 sheets 6, 7)
    static constexpr unsigned kCommunicationsLine = 2, kCommunicationsIdsel = 17;
    // the 4400's is on its riser's third connector: AD15 and INT_5, the slot table's third
    static constexpr unsigned kLpxCommunicationsLine = 5, kLpxCommunicationsIdsel = 15;
    // the pci powerbooks' expansion slot, with one IDSEL and one interrupt (3400 DN table 4-1): AD14 and 28,
    // where a powerbook g3's device tree has its ethernet and a 3400's boot log the modem card's o'hare
    static constexpr unsigned kExpansionLine = 8, kExpansionIdsel = 14;
    // the modem card's ethernet beside its o'hare (the same boot log)
    static constexpr unsigned kModemCardEthernetIdsel = 13;

    // the bay's device-in line, external interrupt 29 (the rom's media-bay node)
    static constexpr unsigned kBayLine = 9;
    void fitBay() {
        bayCdRom_ = std::make_unique<AtapiCdRom>("bay CD-ROM");
        bayCdRom_->attachClock(machine_.scheduler(), machine_.clock().masterRate());
        bayCdRom_->onInterrupt([this](bool on) { bayAsks(BayModule::CdRom, on); });
        // MB_SND_L and MB_SND_R (DN table 4-6)
        this->attachCdAudio([this](Tick from, Tick to) {
            if (bayModule_ != BayModule::CdRom || !bayPowered()) return Awacs::Analog{};
            const ScsiCdRom::AudioFrame f = bayCdRom_->audioOutput(from, to);
            return Awacs::Analog{f.left, f.right};
        });
    }
    bool bayPowered() const { return !(grandCentral_.featureControl() & OHare::kBayPowerOff); }
    void bayAsks(BayModule from, bool on) {
        if (from == bayModule_) grandCentral_.setSource(OHare::kIde1Interrupt, on);
    }
    void bayChanged() {
        // DEV_ID(2-0), open lines high: 0 a floppy drive, 3 an ata device, 7 none (DN table 4-3)
        const uint32_t id = bayModule_ == BayModule::Empty ? 7 : bayModule_ == BayModule::Floppy ? 0 : 3;
        grandCentral_.groundIds(model_.groundedIds | (~id & 7) << OHare::kBayIdShift);
        grandCentral_.setExternal(kBayLine, bayModule_ != BayModule::Empty);
        if (bayModule_ == BayModule::Ide) ide_[1].attachDrive(bayDisk_.get());
        else if (bayModule_ == BayModule::CdRom) ide_[1].attachDrive(static_cast<AtaDevice*>(bayCdRom_.get()));
        else {
            ide_[1].attachDrive(static_cast<AtaDevice*>(nullptr));
            grandCentral_.setSource(OHare::kIde1Interrupt, false);
        }
        followFeatures(grandCentral_.featureControl());
    }

    void followFeatures(uint32_t v) {
        if (model_.portable) {
            const bool power = !(v & OHare::kBayPowerOff), reset = !power || !(v & OHare::kBayResetHigh);
            this->floppyDrive().setConnected(bayModule_ == BayModule::Floppy && power && (v & OHare::kBayFloppyEnable));
            if (bayCdRom_) bayCdRom_->setResetLine(reset || bayModule_ != BayModule::CdRom);
            if (bayDisk_) bayDisk_->setResetLine(reset || bayModule_ != BayModule::Ide);
        }
        ide_[0].enable((v & OHare::kIde0Enable) && (v & OHare::kIoBusEnable));
        ide_[1].enable((v & OHare::kIde1Enable) && (v & OHare::kIoBusEnable));
        // one reset line for both channels (schematic TANZANIA sheet 17)
        if (cdRom_) cdRom_->setResetLine(!(v & OHare::kIde0ResetHigh));
        if (ideDisk_) ideDisk_->setResetLine(!(v & OHare::kIde0ResetHigh));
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
    void scheduleIdePump(unsigned n = 0) {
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
    // a pio cycle holds the bus for the timing register's clocks, a pc card's for its window's
    unsigned partWaitStates(const BusCycle& c) override {
        if (pcCard_[0] || pcCard_[1]) {
            const uint32_t a = uint32_t(c.address), port = a - bandit_.base();
            const bool io = port < Bandit::kIoBytes;
            if (const unsigned clocks = pcCards_->cardClocks(io ? PciCycle::Space::Io : PciCycle::Space::Memory, io ? port : a, c.size)) {
                const Tick bus = busTicks();
                return unsigned((pciTicks(clocks) + bus - 1) / bus);
            }
        }
        const uint32_t ide = grandCentral_.base() + GrandCentral::kDeviceBase + OHare::kIde0Window * GrandCentral::kDeviceStride;
        const uint32_t in = uint32_t(c.address) - ide, n = in / GrandCentral::kDeviceStride;
        if (n > (model_.lpx || model_.portable ? 1u : 0u) || in % GrandCentral::kDeviceStride >= OHareIde::kTiming) return 0;
        const Tick bus = busTicks();
        return unsigned((pciTicks(ide_[n].pioClocks()) * (c.size > 2 ? 2 : 1) + bus - 1) / bus);
    }

    // --- the 603e's bus tenures, in 40 MHz clocks. psx's timing registers are not decoded:
    // 70 ns fast page dram (DN ch. 4) at its own pace, rom and the cache at the bus's fastest ---
    static constexpr unsigned kAddressOnlyClocks = 2, kRegisterClocks = 3, kLaterBeats = 3;
    static constexpr unsigned kDramFirst = 5, kDramPageFirst = 3, kDramBeat = 2, kDramPrecharge = 2;
    static constexpr unsigned kRomFirst = 5, kRomBeat = 2, kCacheFirst = 3, kCacheBeat = 1;
    static constexpr unsigned kPciReadClocks = 6, kPciWriteClocks = 4;
    static constexpr uint32_t kDramRow = 8192, kVideoRow = 4096;
    void timeTenure(Transfer t, uint32_t a, bool starting) override {
        if (!starting) return;
        const Tick bus = busTicks();
        const auto spend = [&](unsigned clocks) { Board::spend(Tick(clocks) * bus); };
        if (t == Transfer::AddressOnly) {
            ++steady_.count;
            return spend(kAddressOnlyClocks);
        }
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        const bool burst = t == Transfer::BurstRead || t == Transfer::BurstWrite;
        const unsigned later = burst ? kLaterBeats : 0;
        // psx runs a memory cycle, which the cache keeps, for all below pci, a bank there or not:
        // the 3400 rom's cache test times bursts at $1000 0000 ($FFF0 4F3C)
        const bool dram = a < 0x80000000u, rom = a >= kRomBase, video = !model_.pciVideo() && (a & 0xFF000000u) == kVideoBase;
        steady_.count += burst && (dram || (rom && !write));
        if ((dram || rom) && t == Transfer::BurstRead && psx_.cacheEnabled()) {
            if (cache_.holds(a)) {
                cache_.countHit();
                return spend(kCacheFirst + later * kCacheBeat);
            }
            cache_.allocate(a);
        }
        if (dram || (video && a - kVideoBase < kVramBytes)) {
            uint32_t& open = dram ? dramRow_ : videoRow_;
            const uint32_t row = a / (dram ? kDramRow : kVideoRow);
            const bool hit = open == row;
            open = row;
            return spend((hit ? kDramPageFirst : kDramPrecharge + kDramFirst) + later * kDramBeat);
        }
        if (rom) return spend(kRomFirst + later * kRomBeat);
        if (video || (a & 0xFF000000u) == Psx::kRegisterBase) return spend(kRegisterClocks);
        Board::spend(pciTicks(write ? kPciWriteClocks : kPciReadClocks));
    }
    // what a line's time hangs on: the open rows and the cache's lines
    struct Steady final : PpcProcessor::SteadyTransfers {
        explicit Steady(PowerMacintosh5400Board& m) : mac(m) {}
        void hold(unsigned slot) override {
            held[slot] = {mac.cache_.tags(), mac.dramRow_, mac.videoRow_, mac.psx_.cacheEnabled(), mac.writesDone(),
                          mac.cache_.hits(), mac.cache_.allocations()};
        }
        // no pass begins behind a posted write, which its first transfer would wait for
        bool same(unsigned slot) const override {
            const Held& h = held[slot];
            return h.writesDone && mac.writesDone() && h.dramRow == mac.dramRow_ && h.videoRow == mac.videoRow_ &&
                   h.enabled == mac.psx_.cacheEnabled() && h.tags == mac.cache_.tags();
        }
        void measure(unsigned slot) override {
            held[slot].hits = mac.cache_.hits() - held[slot].hits;
            held[slot].allocations = mac.cache_.allocations() - held[slot].allocations;
        }
        void repeat(unsigned slot, unsigned long long passes) override {
            mac.cache_.countAgain(passes * held[slot].hits, passes * held[slot].allocations);
        }
        struct Held {
            std::vector<uint32_t> tags;
            uint32_t dramRow = 0, videoRow = 0;
            bool enabled = false, writesDone = false;
            unsigned long long hits = 0, allocations = 0;  // as held, then a pass's
        };
        PowerMacintosh5400Board& mac;
        std::array<Held, kSlots> held;
    } steady_{*this};
    PpcProcessor::SteadyTransfers* steadyTransfers() override { return &steady_; }
    uint32_t dramRow_ = ~0u, videoRow_ = ~0u;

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

    // --- the 4400's configuration register, read only (schematic TANZANIA sheet 26) ---
    // the slots' present pins; bit 11 low for soft power, 12 high for an ejecting floppy drive,
    // 14 high for a gcr one on swim iii, 15 (burn-in) tied low, 13 pulled up; 10 low, by which the
    // rom knows apple's own machine (gestalt 515, 4400 DN) from a clone maker's
    struct ConfigurationRegister : Device {
        explicit ConfigurationRegister(PowerMacintosh5400Board& m) : mac(m) {}
        static constexpr uint16_t kStraps = 0x7000, kSlotPins = 0x03FF;
        std::string name_ = "configuration register";
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::Write) return c.completeWrite();
            const uint16_t v = kStraps | (mac.cards_.presence(0) & kSlotPins);
            // D7-D0 at the even byte, as for an ide disk's data on the same lines
            c.completeRead(c.size == 1 ? (a & 1 ? v >> 8 : v & 0xFF) : v);
        }
        PowerMacintosh5400Board& mac;
    } configuration_{*this};

    const Model& model_;
    Psx psx_;
    L2Cache cache_;
    Ram vram_{"VRAM (Valkyrie)", kVramBytes};
    Valkyrie valkyrie_{"Valkyrie-AR", kVideoStride};
    std::unique_ptr<Mach64> rage_;
    std::unique_ptr<Ct65550> panel_;
    const Monitor* external_ = &kMonitorNone;
    std::unique_ptr<Pci1130> pcCards_;
    std::array<std::unique_ptr<PcCard>, Pci1130::kSockets> pcCard_;
    std::function<void(unsigned)> pcCardEjected_;
    Signal& videoInterrupt_ = machine_.addSignal("Valkyrie interrupt*", Combine::Exclusive, true);
    // the dot clock generator on cuda's iic bus, address $28
    std::optional<ValkyrieClock> clockChip_;  // valkyrie's, on cuda's iic bus
    Mesh mesh_{"MESH", scsiBus_, 4, kMeshClock};
    OHareIde ide_[2] = {OHareIde{"IDE (O'Hare)"}, OHareIde{"IDE 1 (O'Hare)"}};
    std::unique_ptr<AtaDisk> ideDisk_;
    AtapiCdRom* cdRom_ = nullptr;
    bool idePumping_[2] = {};
    BayModule bayModule_ = BayModule::Floppy;  // sold with the floppy drive in it
    std::unique_ptr<AtaDisk> bayDisk_;
    std::unique_ptr<AtapiCdRom> bayCdRom_;
    Nvram nvram_;
    PciCards cards_;
    std::unique_ptr<EthernetCs2Card> ethernet_;
    std::unique_ptr<ModemEthernetCard> modemCard_;
};

using PowerMacintosh5400 = PowerMacintosh5400Board<Ppc603e>;
using PowerMacintosh6400 = PowerMacintosh5400Board<Ppc603ev>;

}  // namespace happymac
