// macintosh_powerbook500.hpp - the powerbook 520, 520c, 540, 540c, 190 and 190cs (experimental power manager)
// references: Macintosh PowerBook 520 and 540 Developer Note ("DN"); Macintosh PowerBook 190 Developer Note ("DN190"); Apple's ROM source (UniversalTables.a, HardwarePrivateEqu.a, SizeMem.a, PowerMgrPrimitives.a); the ROMs B6909089 and 4D27039C

#pragma once

#include <array>
#include <cstring>
#include <string>
#include <vector>

#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/machines/ii/macintosh_iici.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/portable/whitney_board.hpp"

namespace happymac {

// an MC68LC040 with pratt, whitney, combo, singer, the csc, sonic (DN)
// experimental: the power manager runs version $06 of a later rom's program
// its mask rom was never dumped, and this rom sends it none
class MacintoshPowerBook500 : public WhitneyBoard {
public:
    // --- the map: PrattTable ---
    static constexpr Address kBlockRom = 0x40000000;
    // 2 MB of rom at $40000000 (DN)
    static constexpr size_t kRomSize = 2u * 1024u * 1024u;
    // the pratt's registers, CSR1-CSR7 at +$07 to +$1F
    static constexpr Address kPrattBase = 0x50080000;
    static constexpr Address kPrattDecoderBase = 0x50F80000;
    // the pratt's chip id, CSR0, beside the cpu id register
    static constexpr Address kPrattChipId = 0x5FFFFFF8;
    static constexpr Address kCpuIdRegister = 0x5FFFFFFC;
    // 4 MB built in, bank A; the card's banks C-F (DN)
    static constexpr size_t kPermanentRam = 4u * 1024u * 1024u;

    static constexpr Hertz kCpuClock520 = 25'000'000;
    static constexpr Hertz kCpuClock540 = 33'000'000;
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

    MacintoshPowerBook500(Board board, RomImage rom, size_t ramBytes)
        : WhitneyBoard(Fit{boardName(board), boardClock(board), boardClock(board), board190(board),
                           ColorScreenController::kVideoRamBytes, false, false, false, 0, 2}),
          board_(board),
          cpuClock_(boardClock(board)),
          rom_(std::move(rom)),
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
        if (board190(board_)) sound_.setBoard(WhitneySound::Board::PowerBook190);
        // the 190cs has a lithium ion pack, the 190 nimh (DN190)
        if (board_ == Board::Pb190cs) battery_.setPack(DuoBattery::k190LithiumPack);
        if (board_ == Board::Pb190) battery_.setPack(DuoBattery::k190NickelPack);
        configureWaitStates();
        configureDecoder();
        configureBoardWiring();
        configurePratt();
    }

    M68000& cpu() { return cpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }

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

    void powerOn() {
        // the pratt's ram decode survives a system reset (derived from the rom)
        // a wake is a reset, and it restores everything but the decode
        ramBanks_.density = RamBanks::kDefaultDensity;
        ramBanks_.config = RamBanks::kDefaultConfig;
        powerOnBoard();
        cpu_.reset();
        cpu_.holdInReset(true);
        updateCpuPower();
    }

private:
    void holdProcessor(bool held) override { cpu_.holdInReset(held); }
    bool processorHeld() const override { return cpu_.heldInReset(); }
    void setInterruptLevel(unsigned level) override {
        cpu_.setInterruptLevel(level);
        if (level && napping_) napWake();
    }
    bool napping() const override { return napping_; }
    bool wakingFromNap() const override { return wakingFromNap_; }
    void endNap() override { napping_ = false; }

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
            if (const unsigned card = cardClocks(cycle)) return kTranslationClocks + card;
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

        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/AVEC)";
        autovectorRule.significant = 0xFFFFFFF0;
        autovectorRule.match = 0xFFFFFFF0;
        autovectorRule.select = 0x0000000E;
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);

        decodeIo();

        DecodeRule prattRule;
        prattRule.name = "Pratt (decoder base)";
        prattRule.significant = kIoSelect;
        prattRule.match = kPrattDecoderBase;
        prattRule.select = 0x1FFF;
        prattRule.modes = MapMode::Any;
        prattRule.device = &pratt_;
        prattRule.termination = Termination::Dtack;
        prattRule.portBytes = 1;
        d.addRule(prattRule);
        prattRule = DecodeRule{};
        prattRule.name = "Pratt";
        prattRule.significant = 0xFFFFE000u;
        prattRule.match = kPrattBase;
        prattRule.select = 0x1FFF;
        prattRule.modes = MapMode::Any;
        prattRule.device = &pratt_;
        prattRule.portBytes = 1;
        d.addRule(prattRule);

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

    void configurePratt() {
        pratt_.hook = [this](Address a, AccessKind k, uint32_t v) {
            if (registerHook_) registerHook_("Pratt", a, k, v);
        };
        pratt_.readBack = [this](Address a, uint8_t stored) { return prattRead(a, stored); };
        pratt_.written = [this](Address a, uint8_t v) {
            if (a == kPrattRamDensity) ramBanks_.density = v;
            if (a == kPrattRamConfig) ramBanks_.config = v;
            if (a == kPrattNapReg && (v & kPrattPowerCycle)) nap();
        };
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
            Address at = 0;
            if (find(a, at)) ram->access(c, at);
            else nothingFitted->access(c, a);
        }
        uint8_t* lineAt(Address a, bool write) override {
            Address at = 0;
            return find(a, at) ? ram->lineAt(at, write) : nullptr;
        }
        // where an address lands in the storage; false in an empty bank
        bool find(Address a, Address& at) const {
            size_t start = 0;
            for (unsigned bank = 0; bank < kBanks; ++bank) {
                const size_t window = decodedSize(bank);
                if (a < start + window) {
                    if (size[bank] == 0) return false;
                    at = Address(storage[bank] + (a - start) % size[bank]);
                    return true;
                }
                start += window;
            }
            return false;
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

private:
    const Board board_;
    const Hertz cpuClock_;
    RomImage rom_;
    Ram ram_;
    Rom romDevice_;
    RamBanks ramBanks_;
    CpuIdRegister cpuIdDevice_;
    RegisterBlock pratt_{"Pratt"};
    VpaResponder autovector_{"autovector"};
    DsackResponder prattAck_{"Pratt /DSACK (no bank)"};
    bool napping_ = false;  // power cycling: the processor off the bus
    bool napWakePending_ = false;
    bool wakingFromNap_ = false;
    uint64_t napGeneration_ = 0;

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
