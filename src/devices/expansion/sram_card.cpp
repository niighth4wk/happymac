// sram_card.cpp - white electronic designs' SRA01 sram memory card
// references: WEDC "PCMCIA SRAM Memory Card, SRA Series" data sheet rev 6 (February 2002)

#include "happymac/devices/expansion/sram_card.hpp"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace happymac {

bool SramCard::isSize(size_t bytes) { return std::find(kSizes.begin(), kSizes.end(), bytes) != kSizes.end(); }

SramCard::SramCard(std::string name, std::vector<uint8_t> memory) : name_(std::move(name)), memory_(std::move(memory)) {
    if (!isSize(memory_.size())) throw std::invalid_argument("not a size this SRAM card is made in");
}

void SramCard::access(Cycle& c) {
    // REG* is "only used with cards built with optional attribute memory": this one answers with its memory
    if (!powered_ || c.space == Space::Io) return;
    // address lines above the density are not connected
    const size_t at = c.address & (memory_.size() - 1);
    if (c.write) {
        memory_[at] = uint8_t(c.data);
        if (c.size == 2) memory_[at ^ 1] = uint8_t(c.data >> 8);
        ++writes_;
    } else {
        c.data = c.size == 2 ? uint16_t(memory_[at] | memory_[at ^ 1] << 8) : uint16_t((c.data & 0xFF00) | memory_[at]);
    }
}

std::string SramCard::describe() const {
    char line[160];
    std::snprintf(line, sizeof line, "%s, %zu KB of SRAM, %s, %llu writes", name_.c_str(), memory_.size() >> 10,
                  powered_ ? "powered" : "on its battery", writes_);
    return line;
}

}  // namespace happymac
