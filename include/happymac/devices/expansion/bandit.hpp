// bandit.hpp - bandit, the powerpc bus to pci bridge
// references: TNT Bandit ASIC ERS 1.0 (10 January 1995) ch. 2, 3; Power Macintosh 7200 schematic 820-0583 sheet 6

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/devices/expansion/pci.hpp"

namespace happymac {

// the processor's side is given whole physical addresses
class Bandit : public Device, public PciTarget {
public:
    // --- a bridge's 32 MB, from $F000_0000 + number * $0200_0000 (3.4) ---
    static constexpr uint32_t kSpace = 0xF0000000, kWindowBytes = 0x02000000;
    static constexpr uint32_t kIoBytes = 0x00800000;  // 23 bits of i/o space
    static constexpr uint32_t kConfigAddress = 0x00800000, kConfigData = 0x00C00000;
    static constexpr uint32_t kSpecialCycle = 0x00E00000;  // and interrupt acknowledge (2.2.3)
    static constexpr uint32_t kPassThrough = 0x01000000;
    // the bridge answers its own configuration cycles on AD11 (2.2.5)
    static constexpr unsigned kIdsel = 11;

    // --- configuration registers (table 12) ---
    static constexpr unsigned kVendorDevice = 0x00, kCommandStatus = 0x04, kClassRevision = 0x08, kHeader = 0x0C,
                              kConfigAddressRegister = 0x40, kAddressMask = 0x48, kModeSelect = 0x50, kHoldOff = 0x58;
    static constexpr uint32_t kIdentity = 0x0001106B;      // figure 22
    static constexpr uint32_t kCommand = 0x0016, kStatus = 0x0280;  // figure 23
    static constexpr uint32_t kSignalledTargetAbort = 1u << 27, kReceivedTargetAbort = 1u << 28,
                              kReceivedMasterAbort = 1u << 29;
    static constexpr uint32_t kClass = 0x06000003;  // a host bridge, revision 3
    static constexpr uint32_t kCacheLine = 0x08, kLatencyBits = 0x0000FF00;
    static constexpr uint32_t kInterruptEnable = 1u << 7, kModeWritable = 0xE1;
    static constexpr uint32_t kPassAtomic = 1u << 1, kByteSwap = 1u << 0;
    static constexpr unsigned kBusNumberShift = 2;
    static constexpr uint32_t kHoldOffDefault = 8, kHoldOffBits = 0x1F;

    // what a bridge patterned after bandit has of its own
    struct Kind {
        uint32_t identity = kIdentity, classRevision = kClass;
        unsigned maskRegister = kAddressMask;
        // a configuration read nothing answers: all ones and TA*, not TEA*
        bool configurationOnes = false;
        unsigned scratchRegister = 0;  // a writable long bandit has not, 0 for none
    };
    // number: 1 when BanRDDA* is pulled up and BanSAck* down (sheet 6)
    Bandit(std::string name, unsigned number) : Bandit(std::move(name), number, Kind{}) {}
    Bandit(std::string name, unsigned number, const Kind& kind)
        : name_(std::move(name)), number_(number), kind_(kind) {
        bus_.attach(*this, kIdsel);
        clearRegisters();
    }

    const std::string& name() const override { return name_; }
    const std::string& pciName() const override { return name_; }
    bool isIo() const override { return true; }
    PciBus& bus() { return bus_; }
    uint32_t base() const { return kSpace + number_ * kWindowBytes; }

    virtual void clearRegisters() {
        registers_ = {};
        registers_.set(kVendorDevice, kind_.identity);
        registers_.set(kCommandStatus, kStatus << 16 | kCommand, 0,
                       kSignalledTargetAbort | kReceivedTargetAbort | kReceivedMasterAbort);
        registers_.set(kClassRevision, kind_.classRevision);
        registers_.set(kHeader, kCacheLine, kLatencyBits);
        registers_.set(kind_.maskRegister, 0, ~0u);
        if (kind_.scratchRegister) registers_.set(kind_.scratchRegister, 0, ~0u);
        registers_.set(kModeSelect, number_ << kBusNumberShift | kPassAtomic | kByteSwap, kModeWritable);
        registers_.set(kHoldOff, kHoldOffDefault, kHoldOffBits);
        configAddress_ = 0;
        setInterrupt(false);
    }

    // INT*, to grand central
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    void onNotBuilt(std::function<void(const std::string&)> f) { notBuilt_ = std::move(f); }

    // whether a processor address goes to this bridge (3.6.7)
    bool claims(uint32_t a) const {
        if (a - base() < kWindowBytes) return true;  // its own 16 MB regions cannot be cleared
        const uint32_t mask = addressMask();
        const unsigned coarse = a >> 28;
        return coarse == 0xF ? mask >> (a >> 24 & 0xF) & 1u : mask >> (16 + coarse) & 1u;
    }

    // a processor cycle, split into the pci bus's longs
    void access(BusCycle& c, Address address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const bool write = c.kind == AccessKind::Write;
        const uint32_t a = uint32_t(address);
        uint64_t value = 0;
        bool steady = !write;
        for (unsigned done = 0; done < c.size;) {
            const unsigned n = std::min(c.size - done, 4 - ((a + done) & 3));
            PciCycle p;
            p.write = write;
            p.size = n;
            // the byte lanes cross over, so a byte keeps its address (2.3)
            const unsigned below = 8 * (c.size - done - n);
            if (write) p.data = swapped(uint32_t(uint64_t(c.data) >> below), n);
            if (!forward(p, a + done)) {
                // a write is dropped; a read ends in TEA* (2.5)
                raise(kReceivedMasterAbort);
                if (write) c.completeWrite();
                else if (kind_.configurationOnes && p.space == PciCycle::Space::Configuration)
                    c.completeRead(BusData(~uint64_t(0) >> (64 - 8 * std::min(c.size, 8u))));
                else c.termination = Termination::TransferError;
                return;
            }
            if (!write) value |= uint64_t(swapped(p.data, n)) << below;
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

    // the bridge as a target: its own configuration registers
    bool pciAccess(PciCycle& c) override {
        if (c.space != PciCycle::Space::Configuration) return false;
        if ((c.address & 0xFC) == kConfigAddressRegister) {
            longRegister(configAddress_, c);
            return true;
        }
        registers_.access(c);
        if (c.write) configured();
        return true;
    }

    // an error on a cycle bandit made or passed on
    void raise(uint32_t statusBit) {
        registers_.raise(kCommandStatus, statusBit);
        if (registers_.get(kModeSelect) & kInterruptEnable) setInterrupt(true);
    }
    uint32_t configAddress() const { return configAddress_; }
    uint32_t addressMask() const { return registers_.get(kind_.maskRegister); }

protected:
    // a configuration register was written
    virtual void configured() {}
    PciConfiguration registers_;

private:
    static uint32_t swapped(uint32_t v, unsigned n) {
        uint32_t r = 0;
        for (unsigned i = 0; i < n; ++i) r = r << 8 | (v >> (8 * i) & 0xFF);
        return r;
    }
    static void longRegister(uint32_t& reg, PciCycle& c) {
        const unsigned shift = 8 * (c.address & 3);
        const uint32_t lanes = (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << shift;
        if (c.write) reg = (reg & ~lanes) | (c.data << shift & lanes);
        else c.data = (reg & lanes) >> shift;
    }

    bool forward(PciCycle& p, uint32_t a) {
        if (!(registers_.get(kModeSelect) & kByteSwap) && notBuilt_) notBuilt_("Bandit's little endian mode");
        const uint32_t offset = a - base();
        p.address = a;
        if (offset >= kPassThrough) return bus_.run(p);  // memory space, the address as it is
        if (offset < kIoBytes) {
            p.space = PciCycle::Space::Io;
            p.address = offset;
            return bus_.run(p);
        }
        if (offset < kConfigData) {
            p.address = a & 3;
            longRegister(configAddress_, p);
            return true;
        }
        if (offset < kSpecialCycle) {
            p.space = PciCycle::Space::Configuration;
            p.address = (configAddress_ & 0x7FC) | (a & 3);
            // type 1 is for a bus behind another bridge (2.2.2): none is fitted
            if (configAddress_ & 1) return false;
            return bus_.configure(p, configAddress_ & ~0x7FFu);
        }
        return p.write;  // a special cycle needs no answer; no 8259 answers an acknowledge
    }

    void setInterrupt(bool on) {
        if (interrupt_ && on != interruptOn_) interrupt_(on);
        interruptOn_ = on;
    }

    std::string name_;
    unsigned number_;
    Kind kind_;
    PciBus bus_;
    uint32_t configAddress_ = 0;
    bool interruptOn_ = false;
    std::function<void(bool)> interrupt_;
    std::function<void(const std::string&)> notBuilt_;
};

}  // namespace happymac
