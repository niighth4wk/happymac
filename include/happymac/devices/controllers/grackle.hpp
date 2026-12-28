// grackle.hpp - grackle (mpc106), the g3 machines' memory controller and pci bridge
// references: MPC106 PCI Bridge/Memory Controller User's Manual (1997, "106UM") ch. 3, 6, 7;
//             app. B (byte ordering); Gossamer SW ERS 0.3; ROM 79D68D63 (its cold start, for the revision)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/devices/expansion/pci.hpp"

namespace happymac {

// address map b: ram from 0, pci memory from $8000 0000, i/o and configuration from $FE00 0000
class Grackle : public Device, public PciTarget {
public:
    // --- map b as the processor sees it (106UM table 3-3) ---
    static constexpr uint32_t kRamSpace = 1u << 30;
    static constexpr uint32_t kPciMemory = 0x80000000, kIsaMemory = 0xFD000000, kIo = 0xFE000000, kIoLowBytes = 0x10000,
                              kIoHigh = 0xFE800000, kConfigAddress = 0xFEC00000, kConfigData = 0xFEE00000,
                              kAcknowledge = 0xFEF00000, kRom = 0xFF000000;

    // --- configuration registers (106UM 3.2, tables 3-4 on) ---
    static constexpr unsigned kIdentityRegister = 0x00, kCommandStatus = 0x04, kClassRevision = 0x08, kHeader = 0x0C,
                              kBusNumbers = 0x40, kPower = 0x70, kStart = 0x80, kExtendedStart = 0x88, kEnd = 0x90,
                              kExtendedEnd = 0x98, kBankEnable = 0xA0, kInterface1 = 0xA8, kInterface2 = 0xAC,
                              kEccCounts = 0xB8, kErrorEnable1 = 0xC0, kErrorEnable2 = 0xC4, kErrorAddress = 0xC8,
                              kEmulation1 = 0xE0, kEmulation2 = 0xE8, kMemory1 = 0xF0, kMemory2 = 0xF4, kMemory3 = 0xF8,
                              kMemory4 = 0xFC;
    static constexpr uint32_t kIdentity = 0x00021057, kClass = 0x06000000;
    // the rom takes $40 and up, release 4.0, for the later clock table with 66.82 MHz in it
    static constexpr uint32_t kRevision = 0x40;
    static constexpr uint32_t kMemoryGo = 1u << 19;
    static constexpr uint32_t kLittleEndian = 1u << 5;  // interface 1's LE_MODE
    static constexpr uint32_t kReceivedMasterAbort = 1u << 29, kStatusClears = 0xF9000000;
    static constexpr uint32_t kDetectedMasterAbort = 1u << 9;  // error detection 1, bit 1
    static constexpr unsigned kBanks = 8;

    explicit Grackle(std::string name = "Grackle") : name_(std::move(name)) { clearRegisters(); }

    const std::string& name() const override { return name_; }
    const std::string& pciName() const override { return name_; }
    bool isIo() const override { return true; }
    PciBus& bus() { return bus_; }
    void onNotBuilt(std::function<void(const std::string&)> f) { notBuilt_ = std::move(f); }

    void clearRegisters() {
        const uint32_t all = ~0u;
        registers_ = {};
        registers_.set(kIdentityRegister, kIdentity);
        registers_.set(kCommandStatus, 0x00800006, 0x0157, kStatusClears);
        registers_.set(kClassRevision, kClass | kRevision);
        registers_.set(kHeader, 0x08, 0xFF00);
        registers_.set(kBusNumbers, 0, 0x00FFFFFF);
        registers_.set(kPower, 0, all);
        for (unsigned r : {kStart, kExtendedStart, kEnd, kExtendedEnd})
            for (unsigned half : {0u, 4u}) registers_.set(r + half, 0, all);
        registers_.set(kBankEnable, 0, 0xFF0000FF);
        registers_.set(kInterface1, 0xFF000010, all);
        registers_.set(kInterface2, 0x000C060C, all);
        registers_.set(kEccCounts, 0, 0x00FF00FF);
        registers_.set(kErrorEnable1, 0x00000001, 0x000000FF, 0x0000FF00);
        registers_.set(kErrorEnable2, 0, 0x000000FF, 0x0000FF00);
        registers_.set(kErrorAddress, 0);
        registers_.set(kEmulation1, 0x0FFF0042, all);
        registers_.set(kEmulation2, 0x00000020, all);
        registers_.set(kMemory1, 0xFF020000, all);
        registers_.set(kMemory2, 0x00000003, all);
        registers_.set(kMemory3, 0, all);
        registers_.set(kMemory4, 0x00100000, all);
        configAddress_ = 0;
        ++changes_;
    }
    uint32_t registerAt(unsigned r) const { return registers_.get(r); }
    // what little-endian mode turns over in a byte's address between pci and memory (106UM B.2)
    uint32_t byteFlip() const { return registers_.get(kInterface1) & kLittleEndian ? 7 : 0; }

    // --- ram: a chip select's bank each, before power-on ---
    void fitBank(unsigned n, size_t bytes) {
        banks_[n] = bytes ? std::make_unique<Ram>("SDRAM bank " + std::to_string(n), bytes) : nullptr;
        ++changes_;
    }
    size_t bankBytes(unsigned n) const { return banks_[n] ? banks_[n]->size() : 0; }
    Ram& ram() { return *banks_[0]; }
    const uint32_t& changes() const { return changes_; }

    // the bytes behind an address, in one piece; null where no enabled bank answers
    uint8_t* memoryBytes(uint32_t a, unsigned n) {
        if (a >= kRamSpace) return nullptr;
        if (mapped_ != changes_) followMap();
        for (const Window& w : windows_) {
            if (a - w.first > w.last - w.first || !w.ram) continue;
            if (n - 1 > w.last - a) return nullptr;
            // a bank smaller than its window repeats in it
            const uint32_t at = a & uint32_t(w.ram->size() - 1);
            return at + n > w.ram->size() ? nullptr : w.ram->data() + at;
        }
        return nullptr;
    }
    Device& dram() { return dram_; }

    // whether a processor address is this chip's to pass on; the rom has its own rule
    bool claims(uint32_t a) const { return a >= kPciMemory && a < kRom; }

    // a processor cycle, split into the pci bus's longs
    void access(BusCycle& c, Address address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const bool write = c.kind == AccessKind::Write;
        // little-endian mode turns the byte lanes over: the last byte becomes the first
        const uint32_t flip = byteFlip();
        const uint32_t a = flip ? (uint32_t(address) + c.size - 1) ^ flip : uint32_t(address);
        const auto ordered = [&](uint32_t v, unsigned n) { return flip ? v : swapped(v, n); };
        uint64_t value = 0;
        bool steady = !write;
        for (unsigned done = 0; done < c.size;) {
            const unsigned n = std::min(c.size - done, 4 - ((a + done) & 3));
            PciCycle p;
            p.write = write;
            p.size = n;
            // a byte keeps its address in big-endian mode (106UM app. B)
            const unsigned below = 8 * (flip ? done : c.size - done - n);
            if (write) p.data = ordered(uint32_t(uint64_t(c.data) >> below) & (~0u >> (32 - 8 * n)), n);
            if (!forward(p, a + done)) {
                // all ones, and the status bit; a machine check only where enabled (7.4.3.2, 9.3.3.3)
                registers_.raise(kCommandStatus, kReceivedMasterAbort);
                registers_.raise(kErrorEnable1, kDetectedMasterAbort);
                p.data = ~0u >> (32 - 8 * n);
                p.steady = false;
            }
            if (!write) value |= uint64_t(ordered(p.data, n)) << below;
            steady = steady && p.steady;
            done += n;
        }
        if (write) {
            c.completeWrite();
            return;
        }
        c.completeRead(BusData(value));
        c.steady = steady;
    }

    // the bridge answers its own device number, 0
    bool pciAccess(PciCycle& c) override {
        if (c.space != PciCycle::Space::Configuration) return false;
        registers_.access(c);
        if (c.write) ++changes_;
        return true;
    }

private:
    static uint32_t swapped(uint32_t v, unsigned n) {
        uint32_t r = 0;
        for (unsigned i = 0; i < n; ++i) r = r << 8 | (v >> (8 * i) & 0xFF);
        return r;
    }

    bool forward(PciCycle& p, uint32_t a) {
        if (a < kIsaMemory) {
            p.address = a;
            return bus_.run(p);
        }
        if (a < kIo) {
            p.address = a - kIsaMemory;
            return bus_.run(p);
        }
        if (a < kConfigAddress) {
            // 64 KB at the bottom, then 4 MB from $0080 0000; the rest is reserved
            if (a - kIo >= kIoLowBytes && a < kIoHigh) return false;
            p.space = PciCycle::Space::Io;
            p.address = a - kIo;
            return bus_.run(p);
        }
        if (a < kConfigData) {
            const unsigned shift = 8 * (a & 3);
            const uint32_t lanes = (p.size >= 4 ? ~0u : (1u << (8 * p.size)) - 1) << shift;
            if (p.write) configAddress_ = (configAddress_ & ~lanes) | (p.data << shift & lanes);
            else p.data = (configAddress_ & lanes) >> shift;
            return true;
        }
        if (a >= kAcknowledge) return p.write;  // no 8259 answers an acknowledge
        // CONFIG_DATA with the enable bit clear is an i/o cycle; nothing decodes it here (7.4.5.2)
        if (!(configAddress_ >> 31)) return false;
        p.space = PciCycle::Space::Configuration;
        p.address = (configAddress_ & 0x7FC) | (a & 3);
        const unsigned device = configAddress_ >> 11 & 0x1F;
        if (configAddress_ >> 16 & 0xFF) return false;  // type 1: no bridge is fitted
        if (device == 0) return pciAccess(p);
        // device n's idsel is ADn (106UM table 7-6); 1 to 10 select nothing
        return device >= 11 && bus_.configure(p, 1u << device);
    }

    // --- the memory map: 1 MB units, two bits above in the extended registers (3.2.6.1) ---
    struct Window {
        uint32_t first = 1, last = 0;
        Ram* ram = nullptr;
    };
    uint32_t bankAddress(unsigned low, unsigned extended, unsigned n) const {
        const unsigned half = n & 4, shift = 8 * (n & 3);
        return (registers_.get(low + half) >> shift & 0xFF) << 20 |
               (registers_.get(extended + half) >> shift & 3) << 28;
    }
    void followMap() {
        mapped_ = changes_;
        windows_ = {};
        if (!(registers_.get(kMemory1) & kMemoryGo)) return;
        for (unsigned n = 0; n < kBanks; ++n) {
            if (!(registers_.get(kBankEnable) >> n & 1u) || !banks_[n]) continue;
            const uint32_t first = bankAddress(kStart, kExtendedStart, n), last = bankAddress(kEnd, kExtendedEnd, n) | 0xFFFFF;
            if (last > first) windows_[n] = {first, last, banks_[n].get()};
        }
    }

    struct Dram : Device {
        Grackle& chip;
        std::string name_ = "RAM (Grackle)";
        explicit Dram(Grackle& c) : chip(c) {}
        const std::string& name() const override { return name_; }
        bool isMemory() const override { return true; }  // Device::isMemory
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            uint8_t* m = chip.memoryBytes(uint32_t(a), c.size);
            if (c.kind == AccessKind::Write) {
                if (m) writeBigEndian(m, c.size, c.data);
                c.completeWrite();
            } else {
                // no bank drives the bus: it floats high
                c.completeRead(m ? readBigEndian(m, c.size)
                                 : BusData(~uint64_t(0) >> (64u - 8u * (c.size < 8 ? c.size : 8u))));
            }
        }
    };

    std::string name_;
    PciBus bus_;
    PciConfiguration registers_;
    uint32_t configAddress_ = 0;
    std::array<std::unique_ptr<Ram>, kBanks> banks_;
    std::array<Window, kBanks> windows_{};
    uint32_t changes_ = 1, mapped_ = 0;
    Dram dram_{*this};
    std::function<void(const std::string&)> notBuilt_;
};

}  // namespace happymac
