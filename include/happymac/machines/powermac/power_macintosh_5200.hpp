// power_macintosh_5200.hpp - the power macintosh 5200/75, 6200/75, 5260/100 and 5260/120
// references: Power Macintosh 5200 and 6200 Computers Developer Note ("DN");
// Power Macintosh 5260 Computer Developer Note ("5260 DN"); 5260/5280 Series Service Source;
// MPC603e & EC603e RISC Microprocessors User's Manual with the 603 supplement ("603UM");
// MC68040 User's Manual ch. 7; the machines' ROM 63ABFD3F

#pragma once

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/developer.hpp"
#include "happymac/cpu/ppc/ppc603.hpp"
#include "happymac/devices/controllers/capella.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/powermac/unseen_events.hpp"
#include "happymac/machines/quadra/f108_board.hpp"

namespace happymac {

// a powerpc 603 or 603e behind capella on the quadra 630's board (DN ch. 2)
template <class Core> class PowerMacintosh5200Board : public F108Board {
public:
    struct Model {
        const char* name;
        MachineKind kind;
        uint32_t cpuId;
        Hertz processorClock, busClock;
        unsigned halfClocks;  // processor clocks in two bus clocks
        unsigned pll;         // hid1's PLL_CFG0-3, a 603e's (603UM table 2-3)
        const Monitor* builtIn;  // null for a monitor port
    };
    const Model& model() const { return model_; }
    // the 5200's bus, half its processor's 75 MHz; the 53C96's clock is half the bus's (DN ch. 2)
    static constexpr Hertz kBusClock = 37'500'000;
    static constexpr size_t kRomSize = 4096u * 1024u;
    // two simm sockets and no soldered ram (DN ch. 2)
    static constexpr size_t kStandardRam = 8u * 1024u * 1024u;

    // the cpu id: gestalt 41 at 37.5 MHz has $3258 and $325C in the rom's records
    static constexpr uint32_t kCpuId = 0xA55A3258;
    // gestalt 42, the 6200, has $3250 and $3254
    static constexpr uint32_t kCpuId6200 = 0xA55A3250;
    // gestalt 41 at 40 MHz, the 5260 (its DN ch. 5)
    static constexpr uint32_t kCpuId5260 = 0xA55A325D;

    // the 5200 has its display and buttons in the case; the 6200, in the quadra
    // 630's case, has a monitor port instead (DN ch. 1, 3)
    static constexpr Model k5200{"Power Macintosh 5200", MachineKind::PowerMacintosh5200_75, kCpuId,
                                 75'000'000, kBusClock, 4, 0, &kMonitorMultipleScan15};
    static constexpr Model k6200{"Power Macintosh 6200", MachineKind::PowerMacintosh6200_75, kCpuId6200,
                                 75'000'000, kBusClock, 4, 0, nullptr};
    // the 5260: a 40 MHz bus, as its 53C96's 20 MHz has it, and a 640 x 480
    // display with the 13-inch monitor's timing (5260 DN ch. 2, table 3-11)
    static constexpr Model k5260at100{"Power Macintosh 5260/100", MachineKind::PowerMacintosh5260_100, kCpuId5260,
                                      100'000'000, 40'000'000, 5, 6, &kMonitor13InchRgb};
    static constexpr Model k5260at120{"Power Macintosh 5260/120", MachineKind::PowerMacintosh5260_120, kCpuId5260,
                                      120'000'000, 40'000'000, 6, 8, &kMonitor13InchRgb};

    static constexpr Address kRomBase = 0x40000000;       // to $4FFF FFFF (DN fig. 2-2)
    static constexpr Address kRomImage = 0xFF000000;      // the reset vector's
    static constexpr Address kCapellaBase = 0x53000000;
    static constexpr Address kCacheTagBase = 0x52000000;
    static constexpr Address kCacheDataBase = 0x51000000;

    // the two pairs of push buttons (DN ch. 1), in the register's order
    static constexpr std::array<const char*, 4> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Intensity Down", "Intensity Up"};
    void frontPanelButton(unsigned button, bool down) { pressPushButton(button, down); }

    // cudaRom is cuda's firmware; the board has 1 MB of display ram only
    PowerMacintosh5200Board(RomImage rom, size_t ramBytes = kStandardRam, size_t /*vramBytes*/ = kVramBytes,
                            std::vector<uint8_t> cudaRom = {}, const Model& model = k5200)
        : F108Board({model.name, model.processorClock, model.busClock, model.busClock / 2, model.cpuId,
                     model.builtIn != nullptr},
                    std::move(rom), std::move(cudaRom)),
          model_(model) {
        configureWiring();
        fitRam(ramBytes);
        configureCapella();
        configureDecoder();
        rebuildRamMap();
        attachProcessor();
        cpu_.setClocksPerTimeBase(clocksPerTimeBase());
        cpu_.setClockConfiguration(model_.pll);
        followClock();
        idleTicks_ = machine_.clock().masterRate() / 10'000;
        if (model_.builtIn) valkyrie_.connectMonitor(*model_.builtIn);
    }

    const MachineProfile& profile() const { return profileFor(model_.kind); }
    Hertz cpuClock() const { return model_.processorClock; }
    Core& cpu() { return cpu_; }
    Capella& capella() { return capella_; }
    size_t fittedRam() const {
        size_t n = 0;
        for (const auto& bank : banks_) n += bank ? bank->size() : 0;
        return n;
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
    // the 6200's port; the others' mirror connector carries no sense lines (DN tables 3-9, 3-11)
    void connectMonitor(const Monitor& m) {
        if (!model_.builtIn) valkyrie_.connectMonitor(m);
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
            // asleep, only an event or the decrementer ends it
            if (s.now() >= idleBudgetEnd_) break;
        }
        return ran;
    }
    bool heldInReset() const { return heldInReset_; }
    // how long run() may wait for cuda to release reset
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
        cpu_.setIdlePasses(on);
        cpu_.setBlocks(on);
        setMicrocontrollerRunAhead(on);
    }
    // the experimental faster processor: a clock an instruction, that clock
    // 1/multiplier of the 603's own; 1 is the 603 as it is
    void setFasterProcessor(unsigned multiplier) {
        const unsigned m = std::max(1u, multiplier);
        if (m == fasterMultiplier_) return;
        fasterMultiplier_ = m;
        cpu_.setFaster(m > 1);
        cpu_.setClocksPerTimeBase(clocksPerTimeBase() * m);
        followClock();
    }

protected:
    // Reset* is the 603's HRESET
    void holdProcessor(bool held) override {
        heldInReset_ = held;
        capella_.reset(true);
        if (!held) cpu_.hardReset();
    }
    bool processorHeld() const override { return heldInReset_; }
    void setInterruptLevel(unsigned level) override { capella_.setLevel(level); }
    // capella's own registers and cache are on the 603's bus
    bool onIoBus(Address a) const override { return F108Board::onIoBus(a) && a < kCacheDataBase; }
    void ramMapChanged() override { ++memoryChanges_; }

private:
    const Model model_;
    // the time base steps every four bus clocks (603UM 2.1.1)
    uint32_t clocksPerTimeBase() const { return 2 * model_.halfClocks; }

    void configureCapella() {
        capella_.onInterrupt([this](bool on) { cpu_.setExternalInterrupt(on); });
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
        rule("ROM", 0xF0000000, kRomBase, Address(kRomSize - 1), &romDevice_);
        rule("ROM image", 0xFF000000, kRomImage, Address(kRomSize - 1), &romDevice_);
        rule("Capella", 0xFF000000, kCapellaBase, Capella::kSpan - 1u, &capella_);
        rule("L2 data RAM (Capella)", 0xFF000000, kCacheDataBase, Capella::kCacheBytes - 1u, &capella_.dataRam());
        rule("L2 tag RAM (Capella)", 0xFF000000, kCacheTagBase, Capella::kCacheBytes - 1u, &capella_.tagRam());
    }

    // each simm's two sides on two of the f108's banks, as the rom sizes four
    static constexpr size_t kMb = 1024u * 1024u;
    static constexpr size_t kSimms[] = {32 * kMb, 16 * kMb, 8 * kMb, 4 * kMb};  // DN ch. 2
    static std::pair<size_t, size_t> sockets(size_t total) {
        for (size_t first : kSimms) {
            if (first == total) return {first, 0};
            for (size_t second : kSimms)
                if (first + second == total) return {first, second};
        }
        return {total, 0};
    }
    void fitRam(size_t total) {
        const auto [first, second] = sockets(total);
        fitSimm(0, first);
        fitSimm(2, second);
    }
    void fitSimm(unsigned bank, size_t bytes) {
        if (bytes == 0) return;
        const bool twoSided = bytes == 8 * kMb || bytes == 32 * kMb;
        const size_t side = twoSided ? bytes / 2 : bytes;
        banks_[bank] = std::make_unique<Ram>("RAM (SIMM)", side);
        if (twoSided) banks_[bank + 1] = std::make_unique<Ram>("RAM (SIMM, second side)", side);
    }

    // --- the 603 on its bus ---
    static bool isRom(uint32_t a) { return (a >> 28) == (kRomBase >> 28) || a >= kRomImage; }
    static bool isRam(uint32_t a) { return a < 0x40000000u; }
    static bool good(Termination t) { return t != Termination::Berr && t != Termination::TransferError; }

    // capella makes 68040 cycles of at most a long from the 603's (DN ch. 2)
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
            if (isRom(a) && capella_.romCyclesToBus() && machine_.decoder().mode() == MapMode::Overlay) {
                // the f108 sees the first rom cycle and leaves its power-up map
                machine_.decoder().setMode(MapMode::Normal);
                ++memoryChanges_;
            }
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
    // plain ram, where the f108 puts it
    uint8_t* memoryBytes(uint32_t a, unsigned bytes) {
        if (!isRam(a) || machine_.decoder().mode() != MapMode::Normal) return nullptr;
        const unsigned unit = unsigned(a / kBankUnit);
        const int bank = unitBank_[unit];
        if (bank < 0) return nullptr;
        Ram& r = *banks_[unsigned(bank)];
        const size_t at = (unitOffset_[unit] + a % kBankUnit) % r.size();
        return at + bytes <= r.size() ? r.data() + at : nullptr;
    }

    // --- bus tenures, in bus clocks: each bus's own fastest, as no source gives capella's ---
    // the 603's address clock, then its four beats 2-1-1-1 (603UM ch. 8)
    static constexpr unsigned kAddressClocks = 1, kBurstClocks = 5, kSingleClocks = 2;
    // a 68040 long takes two clocks, a line five (MC68040UM ch. 7)
    static constexpr unsigned kLongClocks = 2, kLineClocks = 5, kLinesPerBurst = 2;
    using Transfer = PpcProcessor::Bus::Transfer;
    unsigned tenureClocks(Transfer t, uint32_t a) {
        const bool burst = t == Transfer::BurstRead || t == Transfer::BurstWrite;
        if (t == Transfer::AddressOnly) return kAddressClocks + 1;
        if (t == Transfer::BurstRead && (isRom(a) || isRam(a))) {
            if (capella_.holds(a)) return kAddressClocks + kBurstClocks;
            capella_.allocate(a);
        }
        if (isRom(a)) return kAddressClocks + (burst ? kBurstClocks : kSingleClocks);
        return kAddressClocks + (burst ? kLinesPerBurst * kLineClocks : kLongClocks);
    }
    void timeTransfer(Transfer t, uint32_t a, bool starting) {
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        Scheduler& s = machine_.scheduler();
        if (starting) {
            // one bus: a transaction waits for the write posted before it
            const Tick at = std::max(instructionStart(), heldUntil_);
            if (busFreeAt_ > at) heldUntil_ = busFreeAt_;
            // a line of plain memory: the same time whenever it comes
            if (t == Transfer::AddressOnly || (!machine_.observed() && ((t == Transfer::BurstRead && isRom(a)) ||
                ((t == Transfer::BurstRead || t == Transfer::BurstWrite) && isRam(a)))))
                ++steady_.count;
            tenureEnd_ = std::max(at, busFreeAt_) + Tick(tenureClocks(t, a)) * busTicks_;
            s.runUntil(tenureEnd_);
            return;
        }
        const Tick done = unseen_.ahead(s) ? tenureEnd_ : s.now();
        busFreeAt_ = done;
        if (!write) heldUntil_ = done;
    }

    // --- the processor's time against the machine's ---
    void followClock() {
        busTicks_ = machine_.clock().ticksPerCycle(model_.busClock);
        instructionTicks_ =
            std::max<Tick>(1, machine_.clock().ticksPerCycle(model_.processorClock) / fasterMultiplier_);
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

    Capella capella_;
    // what an idle pass's transfers hang on: capella's, and a posted write's end
    struct Steady final : PpcProcessor::SteadyTransfers {
        explicit Steady(PowerMacintosh5200Board& m) : mac(m) {}
        void hold(unsigned slot) override {
            mac.capella_.steady().hold(slot);
            held[slot] = {mac.postedLeft(), mac.processorTime()};
        }
        bool same(unsigned slot) const override {
            return held[slot].posted == mac.postedLeft() && mac.capella_.steady().same(slot);
        }
        void measure(unsigned slot) override { held[slot].time = mac.processorTime() - held[slot].time; }
        void repeat(unsigned slot, unsigned long long passes) override {
            if (held[slot].posted) mac.busFreeAt_ += held[slot].time * passes;
        }
        struct Held {
            Tick posted = 0, time = 0;  // when held, then a pass's length
        };
        PowerMacintosh5200Board& mac;
        std::array<Held, kSlots> held;
    } steady_{*this};
    // the time of the instruction about to run, and what a posted write has left to go
    Tick processorTime() const { return batchStart_ + Tick(cpu_.cycles() - batchCycles_) * instructionTicks_; }
    Tick postedLeft() const { return busFreeAt_ > processorTime() ? busFreeAt_ - processorTime() : Tick(0); }
    Core cpu_;
    uint32_t memoryChanges_ = 1;
    bool heldInReset_ = true;
    bool batches_ = true;
    unsigned fasterMultiplier_ = 1;
    Tick instructionTicks_ = 1, busTicks_ = 1, idleTicks_ = 1;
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

using PowerMacintosh5200 = PowerMacintosh5200Board<Ppc603>;
using PowerMacintosh5260 = PowerMacintosh5200Board<Ppc603e>;

}  // namespace happymac
