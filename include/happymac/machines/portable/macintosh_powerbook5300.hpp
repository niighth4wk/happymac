// macintosh_powerbook5300.hpp - the macintosh powerbook 5300 series, the powerbook 1400 and the powerbook duo 2300c
// references: Macintosh PowerBook 5300 Computer Developer Note ("DN");
// Macintosh PowerBook Duo 2300c Computer Developer Note ("DN2300");
// PowerBook 1400 Computer Developer Note ("DN1400"); PowerBook 1400/166 Developer Note ("DN1400/166");
// MPC603e & EC603e RISC Microprocessors User's Manual ("603UM"); the machines' ROMs 83C54F75 and 83A21950

#pragma once

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/developer.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/cpu/ppc/ppc603.hpp"
#include "happymac/devices/controllers/l2_cache.hpp"
#include "happymac/devices/controllers/pbx.hpp"
#include "happymac/devices/system/dsack_responder.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/portable/whitney_board.hpp"
#include "happymac/machines/powermac/unseen_events.hpp"

namespace happymac {

// a powerpc 603e behind pbx on the powerbook 190's board (DN ch. 2)
// experimental only for its power manager's mask rom: this rom downloads the program
template <class Cpu>
class MacintoshPowerBook5300Board : public WhitneyBoard {
public:
    // gray and colour dual scan, colour active matrix, and the 117 MHz one's
    // 800 by 600 (DN table 1-1); the duo, on the same chips (DN2300 ch. 2); and the 1400,
    // dual scan and active matrix, 800 by 600 (DN1400 table 1-1; DN1400/166 table 1-1)
    enum class Model { Pb5300, Pb5300cs, Pb5300c, Pb5300ce, Duo2300c, Pb1400cs, Pb1400c, Pb1400cs133, Pb1400c133,
                       Pb1400cs166, Pb1400c166 };
    Model model() const { return model_; }
    static constexpr bool isDuo(Model m) { return m == Model::Duo2300c; }
    static constexpr bool isDualScan1400(Model m) { return m == Model::Pb1400cs || m == Model::Pb1400cs133 || m == Model::Pb1400cs166; }
    static constexpr bool is133MHz(Model m) { return m == Model::Pb1400cs133 || m == Model::Pb1400c133; }
    static constexpr bool is166MHz(Model m) { return m == Model::Pb1400cs166 || m == Model::Pb1400c166; }
    static constexpr bool is1400(Model m) { return m == Model::Pb1400c || isDualScan1400(m) || is133MHz(m) || is166MHz(m); }

    // 3, 3.5, 4 or 5 times the memory bus's 33.33 MHz (DN ch. 2); pins are PLL_CFG0-3, as the rom reads hid1
    struct Clocking {
        Hertz base;           // a whole number of these make half a processor clock
        unsigned halfClock;
        unsigned halfRatio;   // half clocks a bus clock
        unsigned pins;
    };
    static constexpr Clocking k100MHz{200'000'000, 1, 6, 0x8};
    static constexpr Clocking k117MHz{700'000'000, 3, 7, 0xE};
    static constexpr Clocking k133MHz{800'000'000, 3, 8, 0xA};
    static constexpr Clocking k166MHz{1'000'000'000, 3, 10, 0xB};
    static constexpr Clocking clockingOf(Model m) {
        return is166MHz(m) ? k166MHz : is133MHz(m) ? k133MHz : m == Model::Pb5300ce || is1400(m) ? k117MHz : k100MHz;
    }
    static constexpr Hertz kIoBusClock = 25'000'000, kDuoIoBusClock = 22'000'000, k1400IoBusClock = 25'175'000;
    static constexpr Hertz ioBusClock(Model m) {
        return isDuo(m) ? kDuoIoBusClock : is1400(m) ? k1400IoBusClock : kIoBusClock;
    }
    // the 133 and 166 MHz models' look-aside, write-through cache (DN1400/166 ch. 1)
    static constexpr uint32_t kCacheBytes = 128u * 1024;
    // 6x at first, 8x in the later models (DN1400 table 1-1; DN1400/166 ch. 1), 12x in the last (Apple's specifications)
    static constexpr unsigned cdSpeed(Model m) {
        return m == Model::Pb1400cs166 ? 12 : is133MHz(m) || is166MHz(m) ? 8 : 6;
    }
    static constexpr size_t kRomSize = 4096u * 1024u;
    static constexpr size_t kMb = 1024u * 1024u;
    static constexpr size_t kStandardRam = 8u * kMb;

    // the 5300's record in the rom, with pbx's chip id beside it
    static constexpr uint32_t kCpuId = 0xA55A180Au;
    static constexpr uint32_t kChipId = 0x5AA50006u;
    // the duo's, of the pairs the rom takes
    static constexpr uint32_t kDuoCpuId = 0xA55A1809u, kDuoChipId = 0x5AA50004u;
    // the 1400's: gestalt 310; the rom's other record, 311, has no 800 by 600 dual scan panel
    static constexpr uint32_t k1400ChipId = 0x5AA50007u;

    static constexpr Address kRomBase = 0x30000000;   // to $3FFF FFFF (DN ch. 2)
    static constexpr Address kRomHigh = 0x40000000;   // where its own code runs
    static constexpr Address kRomImage = 0xFFC00000;  // the reset vector's
    static constexpr Address kPbxBase = 0x50F80000;
    static constexpr Address kPbxInterruptBase = 0x50F2A000;
    static constexpr Address kIdentity = 0x5FFFFFF8;

    MacintoshPowerBook5300Board(RomImage rom, size_t ramBytes, Model model)
        : WhitneyBoard({modelName(model), clockingOf(model).base, ioBusClock(model), model != Model::Duo2300c,
                        // awake again, apple's code rewrites the vias, sound and baboon but only +$04 here
                        model == Model::Duo2300c ? ColorScreenController::kVideoRamBytes
                                                 : ColorScreenController::kEnhancedVideoRamBytes,
                        true, model == Model::Duo2300c,
                        // with the 5300's $12 there the rom takes the 5300's record, first in its table
                        is1400(model), uint8_t(is1400(model) ? 2 : 0)}),
          model_(model),
          clocking_(clockingOf(model)),
          rom_(std::move(rom)),
          ram_("RAM", std::max(ramBytes, boardRam(model, ramBytes))),
          romDevice_("ROM", rom_.bytes()) {
        const bool duo = isDuo(model);
        identity_.high = duo ? kDuoChipId : is1400(model) ? k1400ChipId : kChipId;
        identity_.low = duo ? kDuoCpuId : kCpuId;
        // rows of the csc driver's panel table (rom $2FB3E8; the 1400's $2FB2A8)
        const bool large = model == Model::Pb5300ce || is1400(model);
        const uint8_t panel = isDualScan1400(model)      ? k1400DualScanPanel
                              : is1400(model)            ? kActiveMatrixPanel
                              : model == Model::Pb5300   ? kGrayPanel
                              : model == Model::Pb5300cs ? kColourDualScanPanel
                              : large                    ? kLargePanel
                                                         : kActiveMatrixPanel;
        csc_.setPanel(panel, large ? 600u : 480u, model != Model::Pb5300, large ? 800u : 640u);
        if (!duo) csc_.setChipId(kEcscChipId);
        sound_.setBoard(WhitneySound::Board::PowerBook190);
        // the 1400's pack is nickel metal hydride (its developer note, "Battery")
        if (is1400(model)) battery_.setPack(DuoBattery::k190NickelPack);
        else if (!duo) battery_.setPack(DuoBattery::k190LithiumPack);
        if (is133MHz(model) || is166MHz(model)) cache_.fit(kCacheBytes);
        if (is1400(model)) fitBayCdRom(cdSpeed(model));
        fitRam();
        configureDecoder();
        configureBoardWiring();
        // a factory fixture grounds this for the rom's serial tests; none is fitted
        via1_.attachPortB(kTestFixtureBit, testFixtureLine_);
        configureWaitStates();
        attachProcessor();
        followClock();
        idleTicks_ = machine_.clock().masterRate() / 10'000;
    }

    static const char* modelName(Model m) {
        switch (m) {
        case Model::Pb5300cs: return "Macintosh PowerBook 5300cs";
        case Model::Pb5300c: return "Macintosh PowerBook 5300c";
        case Model::Pb5300ce: return "Macintosh PowerBook 5300ce";
        case Model::Duo2300c: return "Macintosh PowerBook Duo 2300c";
        case Model::Pb1400cs: return "Macintosh PowerBook 1400cs/117";
        case Model::Pb1400c: return "Macintosh PowerBook 1400c/117";
        case Model::Pb1400cs133: return "Macintosh PowerBook 1400cs/133";
        case Model::Pb1400c133: return "Macintosh PowerBook 1400c/133";
        case Model::Pb1400cs166: return "Macintosh PowerBook 1400cs/166";
        case Model::Pb1400c166: return "Macintosh PowerBook 1400c/166";
        default: return "Macintosh PowerBook 5300";
        }
    }
    const MachineProfile& profile() const {
        switch (model_) {
        case Model::Pb5300cs: return profileFor(MachineKind::MacintoshPowerBook5300cs);
        case Model::Pb5300c: return profileFor(MachineKind::MacintoshPowerBook5300c);
        case Model::Pb5300ce: return profileFor(MachineKind::MacintoshPowerBook5300ce);
        case Model::Duo2300c: return profileFor(MachineKind::MacintoshPowerBookDuo2300c);
        case Model::Pb1400cs: return profileFor(MachineKind::MacintoshPowerBook1400cs_117);
        case Model::Pb1400c: return profileFor(MachineKind::MacintoshPowerBook1400c_117);
        case Model::Pb1400cs133: return profileFor(MachineKind::MacintoshPowerBook1400cs_133);
        case Model::Pb1400c133: return profileFor(MachineKind::MacintoshPowerBook1400c_133);
        case Model::Pb1400cs166: return profileFor(MachineKind::MacintoshPowerBook1400cs_166);
        case Model::Pb1400c166: return profileFor(MachineKind::MacintoshPowerBook1400c_166);
        default: return profileFor(MachineKind::MacintoshPowerBook5300);
        }
    }
    Hertz cpuClock() const { return clocking_.base / (2 * clocking_.halfClock); }
    Cpu& cpu() { return cpu_; }
    Pbx& pbx() { return pbx_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }

    void powerOn() {
        pbx_.powerOn();
        heldInReset_ = true;
        powerOnBoard();
        updateCpuPower();
    }

    bool processorHalted() const { return cpu_.state() != PpcProcessor::State::Running; }
    std::string stopReason() const {
        switch (cpu_.state()) {
        case PpcProcessor::State::Checkstop: return "the processor's checkstop";
        case PpcProcessor::State::NotBuilt: return cpu_.stopReason();
        case PpcProcessor::State::DebugStop: return "a stop the processor's debug mode asked for";
        default: return {};
        }
    }

    // --- running ---
    // up to `instructions`, or idle time while reset is held
    uint64_t run(uint64_t instructions) {
        Scheduler& s = machine_.scheduler();
        uint64_t ran = 0;
        while (ran < instructions) {
            if (heldInReset_) {
                s.runUntil(s.now() + idleTicks_);
                if (runEnds_ && runEnds_(runEndsContext_)) break;
                if (s.now() >= idleBudgetEnd_) break;
                continue;
            }
            if (cpu_.state() != PpcProcessor::State::Running) break;
            // a batch runs to the next event; the processor may trail a posted write
            batchStart_ = s.now() == schedulerAtFinish_ ? cpuAt_ : s.now();
            batchCycles_ = cpu_.cycles();
            machine_.setProcessorActive(true);
            ran += cpu_.run(instructions - ran, batches_ ? batchLimit() : batchCycles_);
            machine_.setProcessorActive(false);
            cpuAt_ = finishInstruction();
            s.runUntil(cpuAt_);
            schedulerAtFinish_ = s.now();
            if (runEnds_ && runEnds_(runEndsContext_)) break;
            if (s.now() >= idleBudgetEnd_) break;
        }
        return ran;
    }
    // how long run() may wait for the power manager to release reset
    void setIdleBudget(Tick until) { idleBudgetEnd_ = until; }
    // asked after each batch's events: true ends run(), as at the end of a frame
    void endRunWhen(bool (*ends)(void*), void* context) {
        runEnds_ = ends;
        runEndsContext_ = context;
    }
    // the experimental estimated timing, on a core that has it
    void setEstimatedTiming(bool on) { cpu_.setEstimated(on); }
    // the processor's blocks as host code (they change no result)
    void setTranslatedBlocks(bool on) {
        const char* jit = developerSetting("HAPPYMAC_PPC_JIT");
        cpu_.setTranslated(jit ? jit[0] == '1' : on);
    }
    void setInstructionBatches(bool on) {
        batches_ = on;
        setMicrocontrollerRunAhead(on);
        cpu_.setIdlePasses(on);
        cpu_.setBlocks(on);
    }
    // the experimental faster processor: a clock an instruction, that clock
    // 1/multiplier of the 603e's own; 1 is the 603e as it is
    void setFasterProcessor(unsigned multiplier) {
        const unsigned m = std::max(1u, multiplier);
        if (m == fasterMultiplier_) return;
        fasterMultiplier_ = m;
        cpu_.setFaster(m > 1);
        cpu_.setClocksPerTimeBase(clocksPerTimeBase() * m);
        followClock();
    }

private:
    // --- the processor's side ---
    void holdProcessor(bool held) override {
        heldInReset_ = held;
        if (held) return;
        // awake again, the 603e and pbx have kept their state and it gets a soft reset: the
        // rom's vector goes on only with srr1[ri] and hid0[nhr] still set
        if (wokeFromSleep()) {
            cpu_.softReset();
            return;
        }
        pbxInterrupt_.reset(true);
        cache_.invalidate();
        cpu_.hardReset();
        cpu_.setClockConfiguration(clocking_.pins);
        cpu_.setClocksPerTimeBase(clocksPerTimeBase() * fasterMultiplier_);
    }
    bool processorHeld() const override { return heldInReset_; }
    void setInterruptLevel(unsigned level) override { pbxInterrupt_.setLevel(level); }

    // the time base steps every four bus clocks (603UM 2.1.1)
    uint32_t clocksPerTimeBase() const { return 2 * clocking_.halfRatio; }
    // the driver looks at bits 7-4 alone: set, the enhanced csc
    static constexpr uint8_t kEcscChipId = 0x11;
    static constexpr uint8_t kActiveMatrixPanel = 0, kColourDualScanPanel = 2, kGrayPanel = 3, kLargePanel = 6;
    // of the 1400's rows with dual scan timing, the one like the 5300cs's
    static constexpr uint8_t k1400DualScanPanel = 5;

    // --- the map ---
    // the two longs beside each other, read only
    struct Identity : Device {
        std::string name_ = "PBX chip ID / CPU ID";
        uint32_t high = 0, low = 0;
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (c.kind == AccessKind::Write) { c.completeWrite(); return; }
            const uint64_t both = uint64_t(high) << 32 | low;
            const unsigned size = std::min(c.size, 4u);
            const uint64_t mask = (uint64_t(1) << (8u * size)) - 1u;
            c.completeRead(BusData((both >> (8u * (8u - (unsigned(a) & 7u) - size))) & mask));
        }
    };
    // ram as pbx's map places it; an empty page is acknowledged
    struct MappedRam : Device {
        explicit MappedRam(MacintoshPowerBook5300Board& m) : mac(m) {}
        MacintoshPowerBook5300Board& mac;
        std::string name_ = "RAM";
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            const int64_t at = mac.ramOffset(uint32_t(a));
            if (at < 0) c.termination = Termination::Dtack;
            else mac.ram_.access(c, Address(at));
        }
    };

    void configureDecoder() {
        auto& d = machine_.decoder();
        auto rule = [&](const char* name, Address significant, Address match, Address select, Device* device) {
            DecodeRule r;
            r.name = name;
            r.significant = significant;
            r.match = match;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            d.addRule(r);
        };
        rule("RAM", 0xF0000000, 0x00000000, 0x0FFFFFFF, &mappedRam_);
        rule("ROM", 0xF0000000, kRomBase, Address(kRomSize - 1), &romDevice_);
        rule("ROM (high)", 0xF0000000, kRomHigh, Address(kRomSize - 1), &romDevice_);
        rule("ROM image", 0xFFC00000, kRomImage, Address(kRomSize - 1), &romDevice_);
        decodeIo();
        rule("PBX", 0xFFFFE000, kPbxBase, Pbx::kSpan - 1u, &pbx_);
        rule("PBX interrupt", 0xFFFFE000, kPbxInterruptBase, 3u, &pbxInterrupt_);
        rule("PBX chip ID / CPU ID", 0xFFFFFFF8, kIdentity, 7u, &identity_);
        pbx_.setStraps(Pbx::BusSpeed::Mhz33, false);
        pbx_.onRamMap([this] { rebuildRamMap(); });
        pbxInterrupt_.onInterrupt([this](bool on) { cpu_.setExternalInterrupt(on); });
    }

    // the board's 8, 16 or 32 MB on banks 0 and 1, the card's equal banks on 2 to 7 (DN ch. 2, 4)
    static constexpr size_t boardRam(Model m, size_t total) {
        if (m == Model::Pb5300ce) return 32 * kMb;
        if (m == Model::Duo2300c) return kStandardRam;
        // 8 MB, and a factory card of 4 or 8 on bank 1 (DN1400 table 4-12)
        if (is1400(m)) return total % (8 * kMb) ? 12 * kMb : 16 * kMb;
        return total == 16 * kMb || total >= 64 * kMb ? 16 * kMb : kStandardRam;
    }
    void fitRam() {
        const size_t total = ram_.size(), board = boardRam(model_, total);
        bankBytes_[0] = is1400(model_) ? kStandardRam : board == 8 * kMb ? board : board / 2;
        bankBytes_[1] = board - bankBytes_[0];
        size_t card = total - board;
        for (unsigned b = 2; b < Pbx::kBanks && card >= 8 * kMb; ++b, card -= 8 * kMb) bankBytes_[b] = 8 * kMb;
        for (unsigned b = 1; b < Pbx::kBanks; ++b) bankStart_[b] = bankStart_[b - 1] + bankBytes_[b - 1];
    }
    void rebuildRamMap() {
        for (unsigned page = 0; page < Pbx::kPages; ++page) {
            const int bank = pbx_.bankOf(page);
            if (bank < 0 || bankBytes_[unsigned(bank)] == 0) {
                pageStart_[page] = -1;
                continue;
            }
            const size_t at = size_t(page) * Pbx::kPageBytes % bankBytes_[unsigned(bank)];
            pageStart_[page] = int64_t(bankStart_[unsigned(bank)] + at);
        }
        ++memoryChanges_;
    }
    int64_t ramOffset(uint32_t a) const {
        const unsigned page = a / Pbx::kPageBytes;
        if (page >= Pbx::kPages || pageStart_[page] < 0) return -1;
        return pageStart_[page] + int64_t(a % Pbx::kPageBytes);
    }

    // --- the 603e on its bus ---
    static bool isRom(uint32_t a) {
        return (a >> 28) == (kRomBase >> 28) || (a >> 28) == (kRomHigh >> 28) || a >= kRomImage;
    }
    static bool isRam(uint32_t a) { return a < 0x10000000u; }
    static bool good(Termination t) { return t != Termination::Berr && t != Termination::TransferError; }

    // pbx makes 68030 cycles of at most a long from the 603e's (DN ch. 2)
    template <class F> static bool eachCycle(uint32_t a, unsigned bytes, F one) {
        while (bytes) {
            unsigned n = std::min(4u, bytes);
            while (n & (n - 1u)) --n;
            while (a & (n - 1u)) n >>= 1;
            bytes -= n;
            if (!one(a, n, bytes)) return false;
            a += n;
        }
        return true;
    }
    void attachProcessor() {
        PpcProcessor::Bus bus;
        bus.read = [this](uint32_t a, unsigned bytes, uint64_t& v) {
            v = 0;
            return eachCycle(a, bytes, [&](uint32_t at, unsigned n, unsigned) {
                Termination how = Termination::Dtack;
                v = v << (8u * n) | uint64_t(machine_.read(at, n, &how));
                return good(how);
            });
        };
        bus.write = [this](uint32_t a, unsigned bytes, uint64_t v) {
            return eachCycle(a, bytes, [&](uint32_t at, unsigned n, unsigned left) {
                const uint64_t mask = (uint64_t(1) << (8u * n)) - 1u;
                return good(machine_.write(at, n, BusData((v >> (8u * left)) & mask)));
            });
        };
        bus.readPage = [this](uint32_t page) -> const uint8_t* {
            if (machine_.observed()) return nullptr;
            if (isRom(page)) return romDevice_.data() + (page & (kRomSize - 1));
            return isRam(page) ? memoryBytes(page, 4096) : nullptr;
        };
        bus.snoopMemory = [this](uint32_t a, unsigned n) { return memoryBytes(a, n); };
        bus.generation = &machine_.decoder().generation();
        bus.memoryGeneration = &memoryChanges_;
        bus.begin = [this](Transfer t, uint32_t a) { timeTransfer(t, a, true); };
        bus.end = [this](Transfer t, uint32_t a) { timeTransfer(t, a, false); };
        bus.sync = [this] { batchSync(); };
        bus.steady = &steady_;
        bus.nextUnseen = [this] { return machine_.scheduler().nextUnseen(); };
        bus.runUnseen = [this](uint64_t until, uint64_t pass) {
            return unseen_.run(machine_.scheduler(), batch(), until, pass);
        };
        cpu_.attachBus(std::move(bus));
    }
    uint8_t* memoryBytes(uint32_t a, unsigned bytes) {
        if (!isRam(a)) return nullptr;
        const int64_t at = ramOffset(a);
        return at >= 0 && size_t(at) + bytes <= ram_.size() ? ram_.data() + at : nullptr;
    }

    // --- bus tenures, in memory bus clocks; no source gives pbx's own ---
    // the paths to ram and rom are 32 bits (DN ch. 2, table 4-9): eight beats a burst,
    // 70 ns dram's row access then a page cycle of two clocks
    static constexpr unsigned kAddressClocks = 1, kFirstBeatClocks = 4, kNextBeatClocks = 2, kBeats = 8;
    // a 68030 asynchronous cycle's least (MC68030UM 7.3), after a clock to cross to its bus
    static constexpr unsigned kIoCycleClocks = 3, kCrossingClocks = 1;
    using Transfer = PpcProcessor::Bus::Transfer;
    // the look-aside cache's hit: the 603e's fastest burst, a clock a beat (603UM ch. 8)
    static constexpr unsigned kCacheFirstClocks = 1;
    Tick tenure(Transfer t, uint32_t a) {
        if (t == Transfer::AddressOnly) return Tick(kAddressClocks + 1) * busTicks_;
        const bool burst = t == Transfer::BurstRead || t == Transfer::BurstWrite;
        if (t == Transfer::BurstRead && cache_.fitted() && (isRam(a) || isRom(a))) {
            if (cache_.holds(a)) return Tick(kAddressClocks + kCacheFirstClocks + kBeats - 1) * busTicks_;
            cache_.allocate(a);
        }
        if (isRam(a) || isRom(a))
            return Tick(kAddressClocks + kFirstBeatClocks + (burst ? (kBeats - 1) * kNextBeatClocks : 0u)) * busTicks_;
        return Tick(kAddressClocks) * busTicks_ +
               Tick(kCrossingClocks + (burst ? kBeats : 1u) * kIoCycleClocks) * ioTicks_;
    }
    void configureWaitStates() {
        const Hertz ioClock = ioBusClock(model_);
        ioTicks_ = machine_.clock().ticksPerCycle(ioClock);
        machine_.setWaitStates([this, ioClock](const BusCycle& cycle) -> unsigned {
            const Address io = cycle.address & kIoSelect;
            if (io == kVia1Base || io == kVia2Base) return unsigned(ioClock / kViaAccessRate) - 2u;
            if (io == kSccBase) return sccRecovery_.holdOff(machine_, ioClock, kIoCycleClocks);
            const unsigned card = cardClocks(cycle);
            return card > kIoCycleClocks ? card - kIoCycleClocks : 0u;
        });
        machine_.setWaitStatesWhereTheyFall(true);
    }
    void timeTransfer(Transfer t, uint32_t a, bool starting) {
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        Scheduler& s = machine_.scheduler();
        if (starting) {
            // one bus: a transaction waits for the write posted before it
            const Tick at = std::max(instructionStart(), heldUntil_);
            if (busFreeAt_ > at) heldUntil_ = busFreeAt_;
            // a line of plain memory, or the 68k's interrupt mask, which 8.1's nanokernel writes in
            // every idle pass: the same time whenever it comes
            const bool line = t == Transfer::BurstRead || t == Transfer::BurstWrite;
            if (t == Transfer::AddressOnly ||
                (!machine_.observed() && (line ? isRam(a) || (!write && isRom(a)) : (a & ~3u) == kPbxInterruptBase)))
                ++steady_.count;
            tenureEnd_ = std::max(at, busFreeAt_) + tenure(t, a);
            s.runUntil(tenureEnd_);
            return;
        }
        const Tick done = unseen_.ahead(s) ? tenureEnd_ : s.now();
        busFreeAt_ = done;
        if (!write) heldUntil_ = done;
    }

    // --- the processor's time against the machine's ---
    void followClock() {
        const Tick half = machine_.clock().ticksPerCycle(clocking_.base) * clocking_.halfClock;
        busTicks_ = half * clocking_.halfRatio;
        instructionTicks_ = std::max<Tick>(1, half * 2 / fasterMultiplier_);
    }
    UnseenEvents::Batch batch() const { return {batchStart_, batchCycles_, instructionTicks_, idleBudgetEnd_}; }
    // the processor clock where the batch must stop: at least one instruction on
    uint64_t batchLimit() {
        const Tick horizon = std::min(machine_.scheduler().nextEventTime(), idleBudgetEnd_);
        return batchCycles_ + UnseenEvents::clocksTo(batch(), horizon);
    }
    // an instruction in a batch reached the board: time brought to its start
    void batchSync() {
        if (cpu_.stepsThisRun() == 0) return;  // the first is already current
        machine_.scheduler().runUntil(instructionStart());
    }
    Tick instructionStart() const {
        return batchStart_ + Tick(cpu_.stepCycles() - batchCycles_) * instructionTicks_;
    }
    // the just-run instruction's end, stalled for the tenures it waited on
    Tick finishInstruction() {
        const Tick start = instructionStart();
        if (heldUntil_ > start) {
            const uint64_t ticks = uint64_t(heldUntil_ - start), clock = uint64_t(instructionTicks_);
            cpu_.stall((ticks + clock - 1) / clock);
        }
        heldUntil_ = 0;
        return start + Tick(cpu_.cycles() - cpu_.stepCycles()) * instructionTicks_;
    }

    // VIA1 PB1, read by the rom's start: low sends it to its serial test monitor
    static constexpr unsigned kTestFixtureBit = 1;
    Signal& testFixtureLine_ = machine_.addSignal("/test fixture", Combine::WiredAnd, true);

    const Model model_;
    const Clocking clocking_;
    RomImage rom_;
    Ram ram_;
    Rom romDevice_;
    Pbx pbx_;
    PbxInterrupt pbxInterrupt_;
    Identity identity_;
    MappedRam mappedRam_{*this};
    std::array<size_t, Pbx::kBanks> bankBytes_{}, bankStart_{};
    std::array<int64_t, Pbx::kPages> pageStart_{};
    // what an idle pass's transfers hang on: pbx's interrupt register, and a posted write's end
    struct Steady final : PpcProcessor::SteadyTransfers {
        explicit Steady(MacintoshPowerBook5300Board& m) : mac(m) {}
        void hold(unsigned slot) override {
            held[slot] = {mac.pbxInterrupt_.value(), mac.postedLeft(), mac.processorTime(), mac.cache_.tags()};
        }
        bool same(unsigned slot) const override {
            return held[slot].interrupt == mac.pbxInterrupt_.value() && held[slot].posted == mac.postedLeft() &&
                   held[slot].tags == mac.cache_.tags();
        }
        void measure(unsigned slot) override { held[slot].time = mac.processorTime() - held[slot].time; }
        void repeat(unsigned slot, unsigned long long passes) override {
            if (held[slot].posted) mac.busFreeAt_ += held[slot].time * passes;
        }
        struct Held {
            uint32_t interrupt = 0;
            Tick posted = 0, time = 0;  // when held, then a pass's length
            std::vector<uint32_t> tags;
        };
        MacintoshPowerBook5300Board& mac;
        std::array<Held, kSlots> held;
    } steady_{*this};
    // the time of the instruction about to run, and what a posted write has left to go
    Tick processorTime() const { return batchStart_ + Tick(cpu_.cycles() - batchCycles_) * instructionTicks_; }
    Tick postedLeft() const { return busFreeAt_ > processorTime() ? busFreeAt_ - processorTime() : Tick(0); }
    L2Cache cache_;
    Cpu cpu_;
    uint32_t memoryChanges_ = 1;
    bool heldInReset_ = true;
    bool batches_ = true;
    unsigned fasterMultiplier_ = 1;
    Tick instructionTicks_ = 1, busTicks_ = 1, ioTicks_ = 1, idleTicks_ = 1;
    Tick batchStart_ = 0, cpuAt_ = 0, schedulerAtFinish_ = 0;
    uint64_t batchCycles_ = 0;
    Tick heldUntil_ = 0;   // the instruction waits on the bus to here
    Tick busFreeAt_ = 0;   // the last posted write's end
    Tick tenureEnd_ = 0;   // the present one's, before any wait of the board's
    UnseenEvents unseen_;
    Tick idleBudgetEnd_ = ~Tick(0);
    bool (*runEnds_)(void*) = nullptr;
    void* runEndsContext_ = nullptr;
};

using MacintoshPowerBook5300 = MacintoshPowerBook5300Board<Ppc603e>;
// the 166 MHz models have a 603ev (DN1400/166 ch. 1)
using MacintoshPowerBook1400_166 = MacintoshPowerBook5300Board<Ppc603ev>;

}  // namespace happymac
