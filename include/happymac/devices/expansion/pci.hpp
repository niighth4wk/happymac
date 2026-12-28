// pci.hpp - a pci bus: its cycles, its targets and their idsel lines
// references: PCI Local Bus Specification 2.0 ch. 3, 6; Bandit ASIC ERS 1.0 ch. 2

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace happymac {

// one data phase, little endian: the byte at the lowest address is bits 0-7
struct PciCycle {
    enum class Space : uint8_t { Memory, Io, Configuration };
    Space space = Space::Memory;
    bool write = false;
    uint32_t address = 0;  // a configuration cycle's: function and register
    unsigned size = 4;     // 1 to 4 bytes, inside one long
    uint32_t data = 0;
    // changed nothing and holds until the next event (an emulator fact)
    bool steady = false;
};

// the pci data structure of an expansion rom: vendor in bits 0-15, device above; 0 where none
inline uint32_t pciRomIdentity(const std::vector<uint8_t>& rom) {
    auto byte = [&](size_t i) { return i < rom.size() ? uint32_t(rom[i]) : 0u; };
    if (byte(0) != 0x55 || byte(1) != 0xAA) return 0;
    const size_t at = byte(0x18) | byte(0x19) << 8;
    if (byte(at) != 'P' || byte(at + 1) != 'C' || byte(at + 2) != 'I' || byte(at + 3) != 'R') return 0;
    return byte(at + 4) | byte(at + 5) << 8 | byte(at + 6) << 16 | byte(at + 7) << 24;
}

class PciTarget {
public:
    virtual ~PciTarget() = default;
    virtual const std::string& pciName() const = 0;
    // DEVSEL*: false when the cycle is not this target's
    virtual bool pciAccess(PciCycle& cycle) = 0;
};

// the 256-byte header most targets have, its writable bits by a mask
class PciConfiguration {
public:
    static constexpr unsigned kLongs = 64;
    void set(unsigned reg, uint32_t value, uint32_t writable = 0, uint32_t clearedByOnes = 0) {
        value_[reg >> 2] = value;
        writable_[reg >> 2] = writable;
        cleared_[reg >> 2] = clearedByOnes;
    }
    uint32_t get(unsigned reg) const { return value_[(reg >> 2) % kLongs]; }
    void raise(unsigned reg, uint32_t bits) { value_[(reg >> 2) % kLongs] |= bits; }

    // unimplemented registers read zero (PCI 2.0 ch. 6)
    void access(PciCycle& c) {
        const unsigned index = (c.address >> 2) % kLongs, shift = 8 * (c.address & 3);
        const uint32_t lanes = (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << shift;
        if (!c.write) {
            c.data = (value_[index] & lanes) >> shift;
            return;
        }
        const uint32_t v = (c.data << shift) & lanes, mask = writable_[index] & lanes;
        value_[index] = ((value_[index] & ~mask) | (v & mask)) & ~(v & cleared_[index]);
    }

private:
    uint32_t value_[kLongs] = {}, writable_[kLongs] = {}, cleared_[kLongs] = {};
};

// the bus: a configuration cycle goes to one idsel, any other to who claims it
class PciBus {
public:
    // idsel: which of AD31-AD11 the target's pin is wired to
    void attach(PciTarget& target, unsigned idsel) { targets_.push_back({&target, idsel}); }
    // false: no target answered, a master abort
    bool run(PciCycle& c) {
        for (const Seat& s : targets_)
            if (s.target->pciAccess(c)) return true;
        return false;
    }
    bool configure(PciCycle& c, uint32_t idselLines) {
        for (const Seat& s : targets_)
            if (idselLines >> s.idsel & 1u) return s.target->pciAccess(c);
        return false;
    }

private:
    struct Seat {
        PciTarget* target;
        unsigned idsel;
    };
    std::vector<Seat> targets_;
};

}  // namespace happymac
