// ppc603_timing.hpp - the powerpc 603 and 603e's own timing over the shared core
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD, "603UM"), 6.3, 6.4,
// tables 6-1 to 6-6, C-5, C-6; PowerPC Microprocessor Family: The Programming Environments (32-bit)

#pragma once

#include <algorithm>

#include "ppc60x_core.hpp"
#include "ppc60x_memory.hpp"
#include "ppc60x_instructions.hpp"
#include "ppc60x_float.hpp"
#include "ppc60x_blocks.hpp"
#include "ppc60x_estimate.hpp"
#include "ppc60x_idle.hpp"

namespace happymac {

using namespace ppc;

// the shared decode carries the 603's clocks
template <class Model>
void Ppc60x<Model>::retime(Op& op, uint32_t w) {
    if constexpr (Model::k603e) {
        const unsigned major = opcode(w), xo = xo10(w);
        // a store a cycle (603UM table 6-6, C.2.2); stmw, the strings and stwcx. keep their own
        const bool indexed = major == 31 && (xo == 151 || xo == 183 || xo == 215 || xo == 247 || xo == 407 || xo == 438 ||
                                             xo == 439 || xo == 662 || xo == 663 || xo == 695 || xo == 727 || xo == 759 ||
                                             xo == 918 || xo == 983);
        if (indexed || (major >= 36 && major <= 39) || major == 44 || major == 45 || (major >= 52 && major <= 55))
            op.throughput = 1;
        // the system register unit adds and compares too (603UM table 6-4)
        if ((major == 10 || major == 11 || major == 14 || major == 15) ||
            (major == 31 && (xo == 0 || xo == 32 || (xo & 0x1FFu) == 266)))
            op.flags |= kEither;
        // the 603ev divides in 20 clocks, not 37 (603UM 1.3.6)
        constexpr unsigned kFastDivide = 20;
        if (Model::k603ev && major == 31 && (xo9(w) == 459 || xo9(w) == 491)) op.latency = op.throughput = kFastDivide;
    } else {
        (void)op, (void)w;
    }
}

template <class Model>
unsigned Ppc60x<Model>::multiplyClocks(uint32_t w) const { return multiplyCycles(r_[rB(w)], xo9(w) != 11); }

template <class Model>
unsigned Ppc60x<Model>::branchKey(uint32_t, bool taken) { return taken; }

// t_ as offsets from its clock; a clock too old to delay anything counts as the oldest that could not
template <class Model>
typename Ppc60x<Model>::Pipe Ppc60x<Model>::pipeOf(const Timing& t) {
    Pipe p;
    unsigned n = 0;
    const uint64_t at = std::max(t.fetched + 1, t.dispatched);  // no dispatch comes sooner
    auto late = [&](uint64_t c, uint64_t low) { p.v[n++] = int16_t(int64_t(std::max(c, low) - t.clock)); };
    for (uint64_t c : {t.fetched, t.dispatched, t.retired}) late(c, 0);
    p.v[n++] = t.inFetch;
    p.v[n++] = t.fetched + 1 > t.dispatched ? 0 : t.inDispatch;
    p.v[n++] = t.inRetire;
    for (uint64_t c : t.unit) late(c, at + 1);
    for (uint64_t c : t.station) late(c, at);
    // a ring: only the order from the next entry on matters
    for (unsigned i = 0; i < t.completion.size(); ++i) late(t.completion[(t.next + i) % t.completion.size()], at);
    const uint64_t low = t.fetched + 1;
    for (unsigned i = 0; i < kTracked; ++i) p.v[n + i] = int16_t(int64_t(std::max(t.ready[i], low) - t.clock));
    return p;
}

// t_ from the state's number
template <class Model>
void Ppc60x<Model>::loadTiming() {
    if (!timingStale_) return;
    const Pipe& p = pipes_[pipe_ - pipeBase_];
    Timing& t = t_;
    unsigned n = 0;
    auto next = [&] { return t.clock + uint64_t(int64_t(p.v[n++])); };
    t.fetched = next();
    t.dispatched = next();
    t.retired = next();
    t.inFetch = uint8_t(p.v[n++]);
    t.inDispatch = uint8_t(p.v[n++]);
    t.inRetire = uint8_t(p.v[n++]);
    for (uint64_t& c : t.unit) c = next();
    for (uint64_t& c : t.station) c = next();
    for (uint64_t& c : t.completion) c = next();
    t.next = 0;
    for (uint64_t& c : t.ready) c = next();
    timingStale_ = false;
}

template <class Model>
void Ppc60x<Model>::timeOp(const Op& op, uint32_t w) {
    Timing& t = t_;
    // two instructions a cycle into the queue, dispatched from the next cycle
    const uint64_t fetchedAt = t.fetched;
    if (++t.inFetch == 2) {
        t.inFetch = 0;
        ++t.fetched;
    }
    // two dispatches a cycle, each needing its unit's station and a completion entry
    unsigned unit = unsigned(op.unit);
    const uint64_t before = t.dispatched;
    uint64_t at = std::max(std::max(fetchedAt + 1, before), t.completion[t.next]);
    if (at == before && t.inDispatch >= 2) ++at;
    if constexpr (Model::k603e) {
        // the integer unit first, the system register unit while that one is taken
        auto begins = [&](unsigned u) { return std::max(std::max(at, t.station[u]) + 1, t.unit[u]); };
        if ((op.flags & kEither) && begins(unsigned(Unit::System)) < begins(unit)) unit = unsigned(Unit::System);
    }
    if (t.station[unit] > at) at = t.station[unit];
    t.dispatched = at;
    t.inDispatch = uint8_t(at != before ? 1 : t.inDispatch + 1);
    // the six-entry queue holds the fetcher to what has been dispatched
    if (t.fetched + 3 < at) t.fetched = at - 3;
    // it executes once its operands are in and the unit is free
    const uint64_t operands = std::max(std::max(t.ready[op.from[0]], t.ready[op.from[1]]),
                                       std::max(t.ready[op.from[2]], t.ready[op.from[3]]));
    uint64_t begin = std::max(std::max(at + 1, t.unit[unit]), operands);
    if (op.flags & kSerial) begin = std::max(begin, t.retired + 1);
    unsigned latency = op.latency, throughput = op.throughput;
    if (op.flags & kMultiply) {
        latency = throughput = multiplyClocks(w);
    } else if (!latency) {
        // lswx and stswx: the count is in xer
        latency = throughput = (xo10(w) == 533 ? 2u : 1u) + ((xer_ & 0x7Fu) + 3) / 4;
    }
    const uint64_t done = begin + latency;
    t.unit[unit] = begin + throughput;
    t.station[unit] = begin;
    t.ready[op.to[0]] = t.ready[op.to[1]] = t.ready[op.to[2]] = done;
    t.ready[kNone] = 0;
    // two retirements a cycle, in order; some only from the last entry
    uint64_t out = std::max(done, t.retired);
    if (out == t.retired && (t.inRetire >= 2 || (op.flags & kAlone))) ++out;
    if (out != t.retired) {
        t.retired = out;
        t.inRetire = 0;
    }
    ++t.inRetire;
    t.completion[t.next] = out;
    t.next = uint8_t(t.next == 4 ? 0 : t.next + 1);
    if (op.flags & kDispatchSerial) {
        t.dispatched = out + 1;
        t.inDispatch = 0;
    }
    if (op.flags & kRefetch) {
        t.fetched = std::max(t.fetched, out + 1);
        t.inFetch = 0;
    }
    if (out > t.clock) t.clock = out;
}

// a branch is folded out of the queue; a wrong guess refetches (603UM 6.3, 6.4.1)
template <class Model>
void Ppc60x<Model>::timeBranch(const Op& op, uint32_t w, unsigned key) {
    const bool taken = key != 0;
    Timing& t = t_;
    uint64_t at = t.fetched;
    if (++t.inFetch == 2) {
        t.inFetch = 0;
        ++t.fetched;
    }
    uint64_t known = 0;
    for (uint8_t r : op.from) known = std::max(known, t.ready[r]);
    uint64_t target = at + 2;  // the target's fetch (figure 6-3)
    if (known > at + 1) {
        bool guessed = true;
        if (opcode(w) == 16) {
            // backward taken, forward not, reversed by bo's y bit (PEM 4.2.4.2)
            const bool backward = (w & 0x8000u) != 0;
            guessed = (backward != ((rD(w) & 1u) != 0)) == taken;
        } else if (opcode(w) == 19) {
            guessed = false;  // the target register is awaited
        }
        if (!guessed) target = known + 1;
    }
    if (taken || target > at + 2) {
        t.fetched = std::max(t.fetched, target);
        t.inFetch = 0;
    }
    for (uint8_t r : op.to) t.ready[r] = at + 1;
    t.ready[kNone] = 0;
    // nothing else retires in a loop of branches: the clock follows the fetcher
    if (t.fetched > t.clock + 4) t.clock = t.fetched - 4;
}

}  // namespace happymac
