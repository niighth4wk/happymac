// macintosh_quadra630.hpp - the lc 630, quadra 630 and lc 580
// references: Macintosh LC 630 and Macintosh Quadra 630 Developer Note ("DN"); LC 580 Service Source and Technical Information; Apple Technical Q&A HW 29; the machines' ROMs

#pragma once

#include <array>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/machines/quadra/f108_board.hpp"

namespace happymac {

// the lc 630 and quadra 630 (july 1994): the 605's design (DN ch. 2)
class MacintoshQuadra630Family : public F108Board {
public:
    // the boards: the quadra 630 (MC68040), lc 630 (MC68LC040), told by cpu id
    // the lc 580: this family's rom, a second simm, a built-in display, buttons
    enum class Board { Lc630, Quadra630, Lc580 };
    Board board() const { return board_; }
    Hertz cpuClock() const { return kCpuClock; }

    // the cpu id: both 630s are box $5C, gestalt 98 (DN; HW 29)
    // which $5C word is which 630 is not known
    static constexpr uint32_t kCpuIdQuadra630 = 0xA55A2250;
    static constexpr uint32_t kCpuIdLc630 = 0xA55A2252;
    // the lc 580's cpu id: box $5D, gestalt 99 (HW 29); the first word taken
    static constexpr uint32_t kCpuIdLc580 = 0xA55A225A;
    static uint32_t cpuIdFor(Board b) {
        if (b == Board::Lc580) return kCpuIdLc580;
        return b == Board::Lc630 ? kCpuIdLc630 : kCpuIdQuadra630;
    }

    // the bus at 33 MHz, the processor at 66 (DN ch. 2)
    static constexpr Hertz kCpuClock = 33'000'000;
    static constexpr size_t kRomSize = 1024u * 1024u;
    // 4 MB built in, one 72-pin simm to 36 MB (DN ch. 1, 4)
    static constexpr size_t kSolderedRam = 4u * 1024u * 1024u;
    // cudaRom is cuda's firmware; the board has 1 MB of vram only
    MacintoshQuadra630Family(RomImage rom, size_t ramBytes, size_t /*vramBytes*/,
                             std::vector<uint8_t> cudaRom, Board board)
        : F108Board({board == Board::Quadra630 ? "Macintosh Quadra 630"
                     : board == Board::Lc580   ? "Macintosh LC 580"
                                               : "Macintosh LC 630",
                     kCpuClock, kCpuClock, kCpuClock, cpuIdFor(board), board == Board::Lc580},
                    std::move(rom), std::move(cudaRom)),
          board_(board),
          fpu_(Mc68881::Variant::Mc68040),
          cpu_(machine_, M68000::Model::Mc68040) {
        fitRam(ramBytes);
        rebuildRamMap();
        configureWiring();
        // the quadra 630's MC68040 has an fpu; the lc 630's MC68LC040 none
        if (board == Board::Quadra630) cpu_.attachFloatingPoint(fpu_);
        configureRom();
        configureDecoder();
    }

    const MachineProfile& profile() const {
        return profileFor(board_ == Board::Quadra630 ? MachineKind::MacintoshQuadra630
                          : board_ == Board::Lc580   ? MachineKind::MacintoshLC580
                                                     : MachineKind::MacintoshLC630);
    }
    M68000& cpu() { return cpu_; }

    // the lc 630's socket takes an MC68040 (DN ch. 2)
    void fitFpuCard(bool fitted) {
        if (fitted) cpu_.attachFloatingPoint(fpu_);
        else cpu_.detachFloatingPoint();
    }
    bool fpuCardFitted() const { return cpu_.floatingPoint() != nullptr; }

protected:
    void holdProcessor(bool held) override {
        cpu_.holdInReset(held);
        if (held) fpu_.reset();
    }
    bool processorHeld() const override { return cpu_.heldInReset(); }
    void setInterruptLevel(unsigned level) override { cpu_.setInterruptLevel(level); }

private:
    void configureRom() {
        auto& d = machine_.decoder();
        d.leaveOverlayOnAccessWithin(0x40000000, 0x4FFFFFFF);

        DecodeRule overlayRom;
        overlayRom.name = "ROM (power-up map)";
        overlayRom.significant = 0xC0000000;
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

        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/AVEC)";
        autovectorRule.significant = 0xFFFFFFF0;
        autovectorRule.match = 0xFFFFFFF0;
        autovectorRule.select = 0x0000000E;
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);

    }

    // the banks, as the 605's: bank 0 on the board, the simm on banks 1 and 2
    // the lc 580's second socket, one side, is bank 3 (its Service Source)
    static constexpr size_t kMb = 1024u * 1024u;
    static constexpr size_t kOneBankSimms[] = {1 * kMb, 4 * kMb, 16 * kMb};
    static constexpr size_t kAnySimms[] = {1 * kMb, 2 * kMb, 4 * kMb, 8 * kMb, 16 * kMb, 32 * kMb};
    static bool anySimm(size_t bytes) {
        if (bytes == 0) return true;
        for (size_t s : kAnySimms) if (s == bytes) return true;
        return false;
    }
    // the two sockets' simms beyond 4 MB, the first filled first
    static std::pair<size_t, size_t> lc580Sockets(size_t simmBytes) {
        if (anySimm(simmBytes)) return {simmBytes, 0};
        for (size_t i = std::size(kOneBankSimms); i-- > 0;) {
            const size_t second = kOneBankSimms[i];
            if (second <= simmBytes && anySimm(simmBytes - second))
                return {simmBytes - second, second};
        }
        return {simmBytes, 0};
    }
    void fitRam(size_t total) {
        banks_[0] = std::make_unique<Ram>("RAM bank 0 (logic board)", kSolderedRam);
        size_t simm = total > kSolderedRam ? total - kSolderedRam : 0;
        if (board_ == Board::Lc580) {
            const auto [first, second] = lc580Sockets(simm);
            simm = first;
            if (second) banks_[3] = std::make_unique<Ram>("RAM bank 3 (second SIMM)", second);
        }
        if (simm == 0) return;
        const size_t mb = 1024u * 1024u;
        const bool twoSided = simm == 2 * mb || simm == 8 * mb || simm == 32 * mb;
        const size_t side = twoSided ? simm / 2 : simm;
        banks_[1] = std::make_unique<Ram>("RAM bank 1 (SIMM)", side);
        if (twoSided) banks_[2] = std::make_unique<Ram>("RAM bank 2 (SIMM, second side)", side);
    }

    const Board board_;
    VpaResponder autovector_{"autovector"};
    Mc68881 fpu_;
    M68000 cpu_;
};

// the lc 630 (also the performa 630, DN ch. 1)
class MacintoshLC630 : public MacintoshQuadra630Family {
public:
    MacintoshLC630(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                   std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra630Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                   Board::Lc630) {}
};

// the lc 580 (april 1995): no developer note; its rom and service source
// the built-in display has the 13-inch rgb's timing; no external video
class MacintoshLC580 : public MacintoshQuadra630Family {
public:
    MacintoshLC580(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                   std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra630Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                   Board::Lc580) {}

    // the four push buttons: volume down, up, intensity down, up
    static constexpr std::array<const char*, 4> kFrontPanelButtons = {
        "Volume Down", "Volume Up", "Intensity Down", "Intensity Up"};
    void frontPanelButton(unsigned button, bool down) { pressPushButton(button, down); }
};

// the quadra 630
class MacintoshQuadra630 : public MacintoshQuadra630Family {
public:
    MacintoshQuadra630(RomImage rom, size_t ramBytes = kSolderedRam, size_t vramBytes = kVramBytes,
                       std::vector<uint8_t> cudaRom = {})
        : MacintoshQuadra630Family(std::move(rom), ramBytes, vramBytes, std::move(cudaRom),
                                   Board::Quadra630) {}
};

}  // namespace happymac
