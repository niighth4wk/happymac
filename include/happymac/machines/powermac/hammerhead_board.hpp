// hammerhead_board.hpp - what the hammerhead power macintoshes share: its memory and cache, and mesh
// references: TNT Hammerhead ASIC ERS 1.1; Power Macintosh 9500 and 7500/8500 developer notes;
//             Power Macintosh 8500/7500 ERS 062-1457 ("TNT ERS"); Grand Central ERS 1.02

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "happymac/devices/controllers/brick.hpp"
#include "happymac/devices/controllers/hammerhead.hpp"
#include "happymac/devices/scsi/mesh.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/machines/powermac/grand_central_board.hpp"
#include "happymac/machines/powermac/pci_cards.hpp"

namespace happymac {

// a processor on hammerhead's bus. a machine adds its bridges, its video and its slots
template <class Cpu>
class HammerheadBoard : public GrandCentralBoard<Cpu> {
    using Board = GrandCentralBoard<Cpu>;

public:
    using Board::stopped;

    // sockets: dimms; halfClocks: processor clocks in two of its bus's clocks, which on a card with an
    // inline cache are twice the system bus's
    HammerheadBoard(const char* name, RomImage rom, std::vector<uint8_t> cudaRom, size_t ramBytes, Hertz cpuClock,
                    unsigned halfClocks, unsigned sockets, Hammerhead::Straps straps, size_t inlineCacheBytes = 0)
        : Board(name, std::move(rom), std::move(cudaRom), cpuClock, "unassigned space (Hammerhead's timeout)"),
          hammerhead_(straps, [this](const std::string& what) { stop(what); }),
          brick_(inlineCacheBytes),
          busClock_(cpuClock * 2 / halfClocks / (inlineCacheBytes ? Brick::kClockRatio : 1)) {
        hammerhead_.fitDram(banksFor(ramBytes, sockets));
        if constexpr (!std::is_same_v<Cpu, Ppc601>) {
            clocksPerTimeBase_ = 2 * halfClocks;  // four bus clocks (604UM 2.1.1)
            cpu_.setClockConfiguration(ratioPins(halfClocks));
            if (inlineCacheBytes) cpu_.setVersion(kPvr604ev);  // the cards that have one
        }
    }
    // PLL_CFG0-3 for the ratio (604eUM table 7-6)
    static constexpr unsigned ratioPins(unsigned halfClocks) {
        switch (halfClocks) {
        case 2: return 0;
        case 3: return 12;
        case 5: return 6;
        case 6: return 8;
        case 7: return 14;
        case 8: return 10;
        default: return 4;
        }
    }
    Hertz busClock() const { return busClock_; }

    // like dimms two by two, so each pair is interleaved, the largest first (9500 DN table 4-1)
    static std::vector<Hammerhead::Geometry> banksFor(size_t ramBytes, unsigned sockets) {
        constexpr size_t kMb = 1u << 20;
        using H = Hammerhead;
        std::vector<H::Geometry> banks(H::kBanks);
        size_t left = ramBytes, dimm = 0;
        for (unsigned socket = 0; socket < sockets && left; ++socket) {
            if (!(socket & 1)) {
                dimm = 8 * kMb;
                for (size_t size : {128 * kMb, 64 * kMb, 32 * kMb, 16 * kMb})
                    if (2 * size <= left) {
                        dimm = size;
                        break;
                    }
            }
            // 16, 64 and 128 MB dimms have two banks
            const H::Geometry g = dimm >= 128 * kMb ? H::k64Mb : dimm >= 32 * kMb ? H::k32Mb : H::k8Mb;
            const unsigned front = 2 + 4 * (socket / 2) + (socket & 1);
            banks[front] = g;
            if (g.bytes() < dimm) banks[front + 2] = g;
            left -= std::min(left, dimm);
        }
        return banks;
    }

    Hammerhead& hammerhead() { return hammerhead_; }
    const Brick& inlineCache() const { return brick_; }
    Mesh& mesh() { return mesh_; }
    ScsiBus& internalScsiBus() { return meshBus_; }
    Ram& ram() { return hammerhead_.ram(); }

protected:
    using Board::machine_; using Board::cpu_; using Board::clocksPerTimeBase_; using Board::romDevice_; using Board::watchdog_;
    using Board::grandCentral_; using Board::elsewhere_; using Board::addRule; using Board::pciTicks;
    using Board::spend; using Board::stop; using Board::configureClocks; using Board::configureIo; using Board::kRomBytes;
    using typename Board::Transfer;

    Tick busTicks() override { return machine_.clock().ticksPerCycle(busClock_); }
    uint8_t* dramBytes(uint32_t a, unsigned n) override { return hammerhead_.memoryBytes(a, n); }
    const uint32_t& dramChanges() override { return hammerhead_.changes(); }
    void otherMaster(uint32_t a, unsigned n, bool write) override {
        hammerhead_.otherMaster(a, write);
        if (write) brick_.drop(a, n);
    }
    PpcProcessor::SteadyTransfers* steadyTransfers() override {
        return brick_.fitted() ? static_cast<PpcProcessor::SteadyTransfers*>(&brickSteady_) : &hammerhead_.steady();
    }
    // nobody's address ends in hammerhead's own timeout
    void followTimeout() { watchdog_.limit = Tick(hammerhead_.timeoutClocks()) * busTicks(); }
    void resetHammerheadBoard() {
        hammerhead_.reset();
        brick_.reset();
        mesh_.reset(true);
        mesh_.reset(false);
        this->resetIo();
    }

    void configureDecoder() {
        addRule("RAM (Hammerhead)", 0x80000000, 0, 0x7FFFFFFF, hammerhead_.dram());
        // the rom fills hammerhead's 16 MB of rom space
        addRule("ROM", 0xFF000000, Hammerhead::kRomSpace, kRomBytes - 1, romDevice_);
        addRule("Hammerhead", 0xFF000000, Hammerhead::kRegisterBase, 0x00FFFFFF, hammerhead_.registers());
        addRule("PCI", 0, 0, 0xFFFFFFFF, elsewhere_);
    }

    void configureWiring() {
        configureIo();
        using G = GrandCentral;
        grandCentral_.attachWindow(G::kScsi1Window, mesh_, 0x10, 0xF0);
        // --- mesh: its three pins are its channel's s7 to s5 ---
        meshBus_.useScheduler(machine_.scheduler(), 0);
        meshBus_.useClock(machine_.clock());
        mesh_.attachClock(machine_.scheduler(), machine_.clock());
        mesh_.onNotBuilt([this](const std::string& what) { stop(what); });
        mesh_.onLines([this] {
            DbdmaChannel& c = grandCentral_.channel(G::kScsi1);
            c.setStatusField(Mesh::kChannelBits, mesh_.channelStatus());
            grandCentral_.setSource(G::kScsi1Interrupt, mesh_.interruptRequest());
            if (mesh_.dmaRequest()) scheduleMeshPump();
        });
        grandCentral_.onTransfer(G::kScsi1, [this] { scheduleMeshPump(); });
    }

    void scheduleMeshPump() {
        if (meshPumpScheduled_) return;
        meshPumpScheduled_ = true;
        machine_.scheduler().scheduleAfter(0, [this] {
            meshPumpScheduled_ = false;
            DbdmaChannel& c = grandCentral_.channel(GrandCentral::kScsi1);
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
        }, "MESH DMA");
    }

    // --- the processor's bus tenures ---
    virtual Tick bridgeTicks(uint32_t, bool write, bool) { return pciTicks(write ? kPciWriteClocks : kPciReadClocks); }
    static constexpr unsigned kAddressOnlyClocks = 2, kRegisterClocks = 2;
    // arbitration, address, turnaround, DEVSEL* and data through a bandit
    static constexpr unsigned kPciReadClocks = 6, kPciWriteClocks = 4;
    void timeTenure(Transfer t, uint32_t a, bool starting) override {
        if (!starting) return;
        Scheduler& s = machine_.scheduler();
        const Tick bus = busTicks();
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        const bool burst = t == Transfer::BurstRead || t == Transfer::BurstWrite;
        if (brick_.fitted()) {
            const Tick own = bus / Brick::kClockRatio;
            if (t == Transfer::BurstRead && (a < Hammerhead::kDramSpace || a >= Hammerhead::kRomSpace)) {
                if (brick_.read(a)) {
                    spend(Tick(Brick::kHitClocks) * own);
                    ++brickSteady_.count;
                    return;
                }
                spend(Tick(Brick::kLookClocks) * own);
            }
            spend(Tick(Brick::kThroughClocks) * own);
        }
        if (t == Transfer::AddressOnly) {
            spend(Tick(kAddressOnlyClocks) * bus);
            ++hammerhead_.steady().count;
            ++brickSteady_.count;
        } else if (a < Hammerhead::kDramSpace || a >= Hammerhead::kRomSpace) {
            const uint64_t now = uint64_t(s.now() / bus);
            const unsigned long long steady = hammerhead_.steady().count;
            spend(Tick(write ? hammerhead_.writeClocks(a, burst, now) : hammerhead_.readClocks(a, burst, now)) * bus);
            brickSteady_.count += hammerhead_.steady().count - steady;
        } else if ((a & 0xFF000000u) == Hammerhead::kRegisterBase) {
            spend(Tick(kRegisterClocks) * bus);
        } else {
            spend(bridgeTicks(a, write, burst));
        }
    }

    Hammerhead hammerhead_;
    Brick brick_;
    Brick::Steady brickSteady_{brick_, hammerhead_.steady()};
    ScsiBus meshBus_;
    Mesh mesh_{"MESH", meshBus_, 4};
    const Hertz busClock_;
    bool meshPumpScheduled_ = false;
};

}  // namespace happymac
