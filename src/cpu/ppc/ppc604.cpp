// ppc604.cpp - the powerpc 604 processor core
// references: PowerPC 604 RISC Microprocessor User's Manual (MPC604UM/AD, "604UM")

#include "happymac/cpu/ppc/ppc604.hpp"

#include "ppc604_timing.hpp"

namespace happymac {

void Ppc604Model::Predictor::drop(unsigned entry) {
    if (!held[entry]) return;
    held[entry] = false;
    uint8_t* link = &first[chainOf(from[entry])];
    while (*link != entry) link = &chain[*link];
    *link = chain[entry];
}

// the entries are replaced in turn: the manual names no order
void Ppc604Model::Predictor::keep(uint32_t pc, uint32_t target) {
    unsigned i = find(pc);
    if (i == kNoEntry) {
        i = next;
        next = uint8_t((next + 1) % kTargets);
        drop(i);
        from[i] = pc;
        held[i] = true;
        chain[i] = first[chainOf(pc)];
        first[chainOf(pc)] = uint8_t(i);
    }
    to[i] = target;
}

bool Ppc604Model::Predictor::same(const Predictor& o) const {
    if (history != o.history) return false;
    for (unsigned k = 0; k < kTargets; ++k) {
        const unsigned i = (next + k) % kTargets, j = (o.next + k) % kTargets;
        if (held[i] != o.held[j] || (held[i] && (from[i] != o.from[j] || to[i] != o.to[j]))) return false;
    }
    return true;
}

template class Ppc60x<Ppc604Model>;

}  // namespace happymac
