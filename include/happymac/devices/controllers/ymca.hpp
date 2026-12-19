// ymca.hpp - the ymca, the quadra 840av's memory controller
// references: Quadra 840AV and Centris 660AV Developer Note; Apple HardwarePrivateEqu.a, SizeMem.a, Universal.a

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "happymac/core/bus.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// the ymca at $50F3 0400; one bit per register, bit 31
// bank n: boundary A20-A26 at $50 + 40n, then size
// size: 2^(n-1) MB; width registers kept
class Ymca : public Device {
public:
    static constexpr unsigned kBanks = 8;
    static constexpr unsigned kBlockBytes = 0x400;
    static constexpr unsigned kCpuId0 = 0x38;    ///< YMCA_CPUID0 [M14]
    static constexpr unsigned kCpuIdBits = 4;    ///< CPUID0-CPUID3
    static constexpr unsigned kBank0 = 0x50;     ///< YMCA_DRAMBank0_A20 [M20]
    static constexpr unsigned kBankStride = 40;  ///< YMCAMerge: "Adda.l #40,a5"
    static constexpr unsigned kBoundaryBits = 7; ///< "BankBdryRegSize EQU 7"
    static constexpr unsigned kSizeBits = 3;     ///< "BankSizeRegSize EQU 3"
    static constexpr unsigned kMaxSizeCode = 5;  ///< "YMCAMaxSize EQU 5"
    static constexpr size_t kChunk = 1024u * 1024u;
    static constexpr unsigned kUnits = 128;      ///< A26-A20

    Ymca(std::string name, unsigned cpuIdBits) : name_(std::move(name)), cpuId_(cpuIdBits) {}
    const std::string& name() const override { return name_; }

    void reset(bool asserted) override {
        if (!asserted) return;
        bits_.fill(false);
        rebuild();
    }

    // the dram on bank n
    void fitBank(unsigned n, Ram* ram) { dram_[n] = ram; rebuild(); }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(offset) & (kBlockBytes - 1u);
        const unsigned reg = at / 4u;
        // the register's bit 31, or a byte's top bit
        const unsigned lane = at & 3u;
        if (c.kind == AccessKind::Write) {
            if (lane == 0 && reg < bits_.size()) {
                const unsigned top = 8u * c.size - 1u;
                bits_[reg] = ((c.data >> top) & 1u) != 0;
                if (at >= kBank0) rebuild();
            }
            c.completeWrite();
            return;
        }
        uint32_t v = 0;
        if (at >= kCpuId0 && at < kCpuId0 + 4u * kCpuIdBits) {
            // cpu id bit 0 in YMCA_CPUID0
            if ((cpuId_ >> ((at - kCpuId0) / 4u)) & 1u) v = 0x80000000u;
        } else if (reg < bits_.size() && bits_[reg]) {
            // other registers read back their bit
            v = 0x80000000u;
        }
        const unsigned shift = 8u * (4u - lane - (c.size > 4 ? 4u : c.size));
        const uint64_t mask = (uint64_t(1) << (8u * (c.size > 4 ? 4u : c.size))) - 1u;
        c.completeRead(BusData((v >> shift) & mask));
    }

    // the bank for 1 MB unit `u`; A26-A20 compared
    int bankFor(unsigned unit) const { return unitBank_[unit & (kUnits - 1u)]; }
    size_t offsetFor(unsigned unit) const { return unitOffset_[unit & (kUnits - 1u)]; }
    Ram* dram(unsigned n) const { return dram_[n]; }

    // endeavor clock select: set is ntsc
    static constexpr unsigned kClockSelect = 0x48;
    bool clockSelect() const { return bits_[kClockSelect / 4u]; }

    unsigned bankStartUnit(unsigned n) const {
        unsigned u = 0;
        for (unsigned b = 0; b < kBoundaryBits; ++b)
            if (bits_[(kBank0 + kBankStride * n) / 4u + b]) u |= 1u << b;
        return u;
    }
    unsigned bankSizeCode(unsigned n) const {
        unsigned s = 0;
        for (unsigned b = 0; b < kSizeBits; ++b)
            if (bits_[(kBank0 + kBankStride * n) / 4u + kBoundaryBits + b]) s |= 1u << b;
        return s;
    }

private:
    void rebuild() {
        unitBank_.fill(-1);
        for (unsigned n = 0; n < kBanks; ++n) {
            const unsigned code = bankSizeCode(n);
            if (code == 0) continue;
            // codes above 5 taken as 16 MB
            const unsigned units = 1u << ((code > kMaxSizeCode ? kMaxSizeCode : code) - 1u);
            const unsigned start = bankStartUnit(n);
            for (unsigned i = 0; i < units; ++i) {
                const unsigned u = (start + i) & (kUnits - 1u);
                if (unitBank_[u] >= 0) continue;   // the lower bank wins
                unitBank_[u] = int8_t(n);
                unitOffset_[u] = size_t(i) * kChunk;
            }
        }
    }

    std::string name_;
    unsigned cpuId_;
    std::array<bool, kBlockBytes / 4> bits_{};
    std::array<Ram*, kBanks> dram_{};
    std::array<int8_t, kUnits> unitBank_{};
    std::array<size_t, kUnits> unitOffset_{};
};

}  // namespace happymac
