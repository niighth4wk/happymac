// sram_card.hpp - white electronic designs' SRA01 sram memory card
// references: WEDC "PCMCIA SRAM Memory Card, SRA Series" data sheet rev 6 (February 2002)

#pragma once

#include "happymac/devices/expansion/pc_card.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace happymac {

// battery-backed memory and nothing else: this model has no attribute memory and no write protect switch
class SramCard final : public PcCard {
public:
    // the densities the card is made in, 6 MB aside
    static constexpr std::array<size_t, 6> kSizes = {256u << 10, 512u << 10, 1u << 20, 2u << 20, 4u << 20, 8u << 20};
    static bool isSize(size_t bytes);

    // `memory` is one of kSizes long
    SramCard(std::string name, std::vector<uint8_t> memory);

    // --- the socket's side ---
    const std::string& cardName() const override { return name_; }
    void access(Cycle& c) override;
    bool wordPort(uint32_t) const override { return false; }
    void setPower(bool on) override { powered_ = on; }
    void setReset(bool) override {}  // RST is not used
    // RDY/BSY* is not used; both battery detects are high while the battery is good
    Lines lines() const override { return {}; }

    // --- the window's and the runner's side ---
    const std::vector<uint8_t>& contents() const override { return memory_; }
    unsigned long long writes() const override { return writes_; }
    std::string describe() const override;

private:
    std::string name_;
    std::vector<uint8_t> memory_;
    bool powered_ = false;
    unsigned long long writes_ = 0;
};

}  // namespace happymac
