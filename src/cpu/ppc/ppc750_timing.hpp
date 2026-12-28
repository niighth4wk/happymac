// ppc750_timing.hpp - the powerpc 750's own timing and branch prediction over the shared core
// references: MPC750 RISC Microprocessor Family User's Manual, rev. 1 (MPC750UM/D, "750UM"), ch. 6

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

namespace {
// timing's units (750UM figure 6-4)
constexpr unsigned kIu1 = 0, kIu2 = 1, kLsu = 2, kFpu = 3, kSru = 4;
constexpr unsigned kFetchWide = 4, kWide = 2;  // fetched; dispatched and completed a cycle
}  // namespace

// --- each instruction's unit and clocks (750UM tables 6-4 to 6-8) ---

template <class Model>
void Ppc60x<Model>::retime(Op& op, uint32_t w) {
    const unsigned major = opcode(w), xo = xo10(w), arithmetic = xo9(w);
    auto takes = [&](Unit unit, unsigned latency, unsigned throughput, unsigned flags = 0) {
        op.unit = unit;
        op.latency = uint8_t(latency);
        op.throughput = uint8_t(throughput);
        op.flags = uint8_t(flags);
    };
    if (op.unit == Unit::Branch) return;
    if (op.unit == Unit::Float) {
        const unsigned form = (w >> 1) & 31;
        const bool single = major == 59, moves = major == 63 && (xo == 38 || xo == 70 || xo == 134 || xo == 583 || xo == 711);
        if (form == 18) return takes(Unit::Float, single ? 17 : 31, single ? 17 : 31, kAlone);
        if (form == 24 && single) return takes(Unit::Float, 10, 10, kAlone);
        if (moves) return takes(Unit::Float, 3, 3, kAlone);
        if (major == 63 && xo == 64) return takes(Unit::Float, 3, 1, kAlone | kSerial);
        // a double's multiply takes the first stage twice
        const bool twice = !single && (form == 25 || (form >= 28 && form <= 31));
        return takes(Unit::Float, twice ? 4 : 3, twice ? 2 : 1, kAlone);
    }
    if (op.unit == Unit::Load) {
        const bool stores = op.flags & kAlone;
        if (major == 46 || major == 47) {
            const unsigned n = 32 - rD(w);
            return takes(Unit::Load, n + 2, n + 2, kSerial | (major == 47 ? kAlone : kDispatchSerial));
        }
        if (major == 31) {
            switch (xo) {
            case 597: case 725: {  // lswi, stswi
                const unsigned n = ((rB(w) ? rB(w) : 32) + 3) / 4;
                return takes(Unit::Load, n + 2, n + 2, kSerial | (xo == 725 ? kAlone : kDispatchSerial));
            }
            case 533: case 661: op.flags = uint8_t(kSerial | (xo == 661 ? kAlone : kDispatchSerial)); return;  // by xer
            case 20: return takes(Unit::Load, 3, 1, kSerial);
            case 150: return takes(Unit::Load, 8, 8, kSerial | kAlone);
            case 86: case 54: return takes(Unit::Load, 3, 5, kSerial | kAlone);  // dcbf, dcbst
            case 470: return takes(Unit::Load, 3, 3, kSerial | kAlone);          // dcbi
            case 1014: return takes(Unit::Load, 3, 6, kSerial | kAlone);         // dcbz
            case 982: return takes(Unit::Load, 3, 4, kSerial | kAlone);          // icbi
            default: break;
            }
        }
        return takes(Unit::Load, 2, 1, stores ? kAlone : 0);
    }
    if (op.unit == Unit::System) {
        if (major == 17 || (major == 19 && (xo == 50 || xo == 150))) return takes(Unit::System, 2, 2, kAlone | kSerial | kRefetch);
        if (major == 19) return takes(Unit::System, 1, 1, kAlone | kSerial);
        switch (xo) {
        case 598: return takes(Unit::System, 3, 3, kAlone);
        case 854: case 83: case 371: return takes(Unit::System, 1, 1, kAlone);
        case 595: case 659: return takes(Unit::System, 3, 3, kAlone | (xo == 659 ? kSerial : 0));
        case 210: case 242: return takes(Unit::System, 2, 2, kAlone | kSerial);
        case 467: return takes(Unit::System, 2, 2, kAlone | kSerial);
        case 339: {
            const unsigned n = sprField(w);
            const bool bats = n >= kSprIbat0u && n < kSprDbat0u + 8;
            return takes(Unit::System, bats ? 3 : 1, bats ? 3 : 1, kAlone | kSerial);
        }
        default: return takes(Unit::System, 1, 1, kAlone | kSerial);  // mfcr, mtcrf, mcrxr, mtmsr
        }
    }
    // --- integer: the first unit alone multiplies and divides ---
    if (op.flags & kMultiply) return;
    if (major == 31 && (arithmetic == 459 || arithmetic == 491)) return takes(Unit::Integer, 19, 19);
    if (major == 3 || (major == 31 && xo == 4)) return takes(Unit::Integer, 2, 2, kEither);
    const bool carriesIn = major == 31 && (arithmetic == 138 || arithmetic == 234 || arithmetic == 202 || arithmetic == 136 ||
                                           arithmetic == 232 || arithmetic == 200);
    if (op.latency) takes(Unit::Integer, 1, 1, kEither | (carriesIn ? kSerial : 0));
}

template <class Model>
unsigned Ppc60x<Model>::multiplyClocks(uint32_t w) const { return multiplyCycles(r_[rB(w)], xo9(w) != 11); }

// --- branch prediction: a history of two bits, and the targets' first words (750UM 6.4.1.3) ---

// taken, a target held, a guess gone wrong
template <class Model>
unsigned Ppc60x<Model>::branchKey(uint32_t w, bool taken) {
    constexpr unsigned kIgnoreCondition = 0x10;
    auto& p = predictor_;
    const unsigned bo = rD(w);
    const bool onCondition = opcode(w) != 18 && !(bo & kIgnoreCondition);
    bool guess = taken;
    if (onCondition) {
        uint8_t& h = p.history[(pc_ >> 2) & (p.kHistory - 1)];
        const bool backward = opcode(w) == 16 && (w & 0x8000u);
        guess = (hid0_ & kHid0History) ? h >= 2 : backward != ((bo & 1u) != 0);
        const uint8_t now = uint8_t(taken ? std::min(h + 1, 3) : std::max(h - 1, 0));
        if (now != h) h = now, ++contents_;
        if (guess != taken) ++notes_.mispredicted;
    }
    bool held = false;
    if (taken && (hid0_ & kHid0Btic)) {
        const unsigned entry = p.find(pc_);
        held = entry != p.kNoEntry && p.to[entry] == nextPc_;
        if (held) ++notes_.targetHits;
        else p.keep(pc_, nextPc_), ++contents_;
    }
    return unsigned(taken) | unsigned(held) << 1 | unsigned(guess != taken) << 2;
}

// --- the pipeline ---

// t_ as offsets from its clock. states that no later word can tell apart are made one:
// each time is raised to the first cycle at which it could still hold a word back
template <class Model>
typename Ppc60x<Model>::Pipe Ppc60x<Model>::pipeOf(const Timing& t) {
    Pipe p;
    unsigned n = 0;
    auto late = [&](uint64_t c, uint64_t low) { p.v[n++] = int16_t(int64_t(std::max(c, low) - t.clock)); };
    // the next dispatch, and how many its cycle has had; a full cycle is the next one, empty
    uint64_t at = std::max(t.fetched + 1, t.dispatched);
    unsigned used = at == t.dispatched ? t.inDispatch : 0;
    if (used >= kWide) ++at, used = 0;
    const auto dispatch = [&](unsigned i) { return at + (used + i) / kWide; };  // the i-th word's, at the soonest
    // a word retires two cycles after its dispatch at the soonest, a branch one
    const bool retires = t.retired > at;
    late(t.fetched, 0);
    late(at, 0);
    late(t.retired, at);
    p.v[n++] = t.inFetch;
    p.v[n++] = int16_t(used);
    p.v[n++] = retires ? t.inRetire : 0;
    for (uint64_t c : t.unit) late(c, at + 1);
    for (const auto& s : t.single) late(s.free(), at);
    for (unsigned i = 0; i < t.loads.at.size(); ++i) late(t.loads.free(i), dispatch(i));
    for (unsigned i = 0; i < t.queue.at.size(); ++i) late(t.queue.free(i), t.fetched + (t.inFetch + i) / kFetchWide);
    std::array<uint64_t, Model::kRenames> completes;
    static_assert(Model::kRenames <= Model::kCompletion);
    for (unsigned i = 0; i < t.completion.at.size(); ++i) {
        const uint64_t c = std::max(t.completion.free(i), dispatch(i));
        if (i < completes.size()) completes[i] = c;
        late(c, 0);
    }
    // a word takes a completion entry with its renames, two of the integer ones at most
    for (unsigned i = 0; i < t.gprs.at.size(); ++i) late(t.gprs.free(i), completes[i / 2]);
    for (unsigned i = 0; i < t.fprs.at.size(); ++i) late(t.fprs.free(i), completes[i]);
    // a branch asks for cr, lr and ctr as it is fetched, a word for the rest as it begins
    const auto branches = [](unsigned r) { return r == kNone || r == kCr || r == kLr || r == kCtr; };
    for (unsigned r = 0; r < t.ready.size(); ++r) late(t.ready[r], branches(r) ? t.fetched + 1 : at + 1);
    return p;
}

template <class Model>
void Ppc60x<Model>::loadTiming() {
    if (!timingStale_) return;
    const Pipe& p = pipes_[pipe_ - pipeBase_];
    Timing& t = t_;
    unsigned n = 0;
    auto next = [&] { return t.clock + uint64_t(int64_t(p.v[n++])); };
    auto ring = [&](auto& r) {
        r.next = 0;
        for (uint64_t& c : r.at) c = next();
    };
    t.fetched = next();
    t.dispatched = next();
    t.retired = next();
    t.inFetch = uint8_t(p.v[n++]);
    t.inDispatch = uint8_t(p.v[n++]);
    t.inRetire = uint8_t(p.v[n++]);
    for (uint64_t& c : t.unit) c = next();
    for (auto& s : t.single) ring(s);
    ring(t.loads);
    ring(t.queue);
    ring(t.completion);
    ring(t.gprs);
    ring(t.fprs);
    for (uint64_t& c : t.ready) c = next();
    timingStale_ = false;
}

template <class Model>
void Ppc60x<Model>::timeOp(const Op& op, uint32_t w) {
    Timing& t = t_;
    // --- fetch: four a cycle, while the six-entry queue has room ---
    if (t.queue.free() > t.fetched) {
        t.fetched = t.queue.free();
        t.inFetch = 0;
    }
    const uint64_t fetchedAt = t.fetched;
    if (++t.inFetch == kFetchWide) {
        t.inFetch = 0;
        ++t.fetched;
    }
    // --- dispatch: two a cycle, with a completion entry, renames and a station (750UM 6.6.1.2) ---
    unsigned gprs = 0, fprs = 0;
    for (uint8_t r : op.to) {
        gprs += r < kNone;
        fprs += r >= kFpr;
    }
    const uint64_t before = t.dispatched;
    uint64_t least = std::max({fetchedAt + 1, before, t.completion.free()});
    if (gprs) least = std::max(least, t.gprs.free(gprs - 1));
    if (fprs) least = std::max(least, t.fprs.free(fprs - 1));
    if (least == before && t.inDispatch >= kWide) ++least;
    unsigned unit = kSru;
    auto from = [&](unsigned u) { return std::max(least, t.stationFree(u)); };
    switch (op.unit) {
    case Unit::Integer: {
        auto begins = [&](unsigned u) { return std::max(from(u) + 1, t.unit[u]); };
        unit = (op.flags & kEither) && begins(kIu2) <= begins(kIu1) ? kIu2 : kIu1;
        break;
    }
    case Unit::Load: unit = kLsu; break;
    case Unit::Float: unit = kFpu; break;
    default: break;
    }
    unitUsed_ = unit;
    const uint64_t at = from(unit);
    t.inDispatch = uint8_t(at != before ? 1 : t.inDispatch + 1);
    t.dispatched = at;
    t.queue.take(at);
    // --- execute, once the operands are in ---
    uint64_t begin = std::max(at + 1, t.unit[unit]);
    for (uint8_t r : op.from) begin = std::max(begin, t.ready[r]);
    if (op.flags & kSerial) begin = std::max(begin, t.retired + 1);
    unsigned latency = op.latency, throughput = op.throughput;
    if (op.flags & kMultiply) {
        latency = throughput = multiplyClocks(w);
    } else if (!latency) {
        latency = throughput = 2 + ((xer_ & 0x7Fu) + 3) / 4;  // lswx and stswx: the count is in xer
    }
    const uint64_t done = begin + latency;
    t.unit[unit] = begin + throughput;
    t.takeStation(unit, begin);
    for (uint8_t r : op.to) t.ready[r] = done;
    t.ready[kNone] = 0;
    // --- complete: two a cycle in order, all but integer words and loads from the last entry ---
    uint64_t out = std::max(done, t.retired);
    if (out == t.retired && (t.inRetire >= kWide || ((op.flags & kAlone) && t.inRetire))) ++out;
    if (out != t.retired) {
        t.retired = out;
        t.inRetire = 0;
    }
    ++t.inRetire;
    t.completion.take(out + 1);
    for (unsigned i = 0; i < gprs; ++i) t.gprs.take(out + 1);
    for (unsigned i = 0; i < fprs; ++i) t.fprs.take(out + 1);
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

// folded out of the queue unless it writes lr or ctr (750UM 6.4.1.1, 6.4.1.2)
template <class Model>
void Ppc60x<Model>::timeBranch(const Op& op, uint32_t w, unsigned key) {
    const bool taken = key & 1u, held = key & 2u, wrong = key & 4u;
    Timing& t = t_;
    if (t.queue.free() > t.fetched) {
        t.fetched = t.queue.free();
        t.inFetch = 0;
    }
    const uint64_t at = t.fetched;
    if (++t.inFetch == kFetchWide) {
        t.inFetch = 0;
        ++t.fetched;
    }
    uint64_t known = 0;
    for (uint8_t r : op.from) known = std::max(known, t.ready[r]);
    bool writes = false;
    for (uint8_t r : op.to) writes |= r != kNone;
    if (writes) {
        // a place in the completion queue, and one of the cycle's two dispatches
        uint64_t slot = std::max({at + 1, t.dispatched, t.completion.free()});
        if (slot == t.dispatched && t.inDispatch >= kWide) ++slot;
        t.inDispatch = uint8_t(slot != t.dispatched ? 1 : t.inDispatch + 1);
        t.dispatched = slot;
        t.queue.take(slot);
        uint64_t out = std::max(slot + 1, t.retired);
        if (out == t.retired && t.inRetire >= kWide) ++out;
        if (out != t.retired) t.retired = out, t.inRetire = 0;
        ++t.inRetire;
        t.completion.take(out + 1);
        if (out > t.clock) t.clock = out;
    }
    // the target's words: the next cycle from the target cache, one later from the instruction cache
    uint64_t target = at + (held ? 1 : 2);
    if (known > at + 1) {
        // an unknown register is waited for; an unknown condition only when the guess was wrong
        const bool waits = opcode(w) == 19 && !(rD(w) & 0x10u ? false : !wrong);
        if (wrong || waits) target = known + 1;
    }
    if (taken || target > at + 2) {
        t.fetched = std::max(t.fetched, target);
        t.inFetch = 0;
    }
    for (uint8_t r : op.to) t.ready[r] = at + 1;
    t.ready[kNone] = 0;
    // all before it has retired by then: the clock follows the fetcher
    if (t.fetched > t.clock) t.clock = t.fetched;
}

}  // namespace happymac
