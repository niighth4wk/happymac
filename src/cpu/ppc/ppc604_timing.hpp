// ppc604_timing.hpp - the powerpc 604 and 604e's own timing and branch prediction over the shared core
// references: PowerPC 604 RISC Microprocessor User's Manual (MPC604UM/AD, "604UM"), ch. 6; PowerPC 604e
// RISC Microprocessor User's Manual (MPC604EUM/AD, "604eUM"), 1.2, ch. 6 and appendix C

#pragma once

#include "happymac/cpu/ppc/ppc604.hpp"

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
// timing's units: the two single-cycle ones, then these
constexpr unsigned kLsu = 2, kFpu = 3, kMciu = 4, kBpu = 5;
constexpr unsigned kCru = 6;           // the 604e's own for cr logic (604eUM 1.2)
constexpr unsigned kWide = 4;         // fetched, dispatched and completed a cycle (604UM 6.2)
constexpr unsigned kFetchToDispatch = 2;  // decode lies between
// who put the fetcher right (604UM 6.4.4)
constexpr unsigned kByTargetCache = 0, kByDecode = 1, kByDispatch = 2, kByExecute = 3;
constexpr unsigned kByRegister = 4;  // the 604e: by decode, unless a move to lr or ctr is still to come

// the records of logic and rotates, whose cr comes a cycle later (604UM 6.7)
bool isLogic(uint32_t w) {
    const unsigned major = opcode(w);
    if (major >= 20 && major <= 29) return true;
    if (major != 31) return false;
    switch (xo10(w)) {
    case 28: case 60: case 444: case 412: case 316: case 476: case 124: case 284: case 954: case 922: case 26:
    case 24: case 536: case 792: case 824: return true;
    default: return false;
    }
}
}  // namespace

// --- each instruction's unit and clocks (604UM table 6-2) ---

template <class Model>
void Ppc60x<Model>::retime(Op& op, uint32_t w) {
    const unsigned major = opcode(w), xo = xo10(w), arithmetic = xo9(w);
    const auto field = [](unsigned bit) { return uint8_t(kCrField + bit / 4); };
    auto takes = [&](Unit unit, unsigned latency, unsigned throughput, unsigned flags = 0) {
        op.unit = unit;
        op.latency = uint8_t(latency);
        op.throughput = uint8_t(throughput);
        op.flags = uint8_t(flags);
    };
    // the cr field a result goes to
    auto crTo = [&](unsigned f) {
        for (uint8_t& r : op.to)
            if (r == kCr) r = uint8_t(kCrField + f);
    };
    if (op.unit == Unit::Branch) {
        for (uint8_t& r : op.from)
            if (r == kCr) r = field(rA(w));
        return;
    }
    if (op.unit == Unit::Float) {
        const unsigned form = (w >> 1) & 31;
        const bool control = major == 63 && (xo == 583 || xo == 64 || xo == 134 || xo == 711 || xo == 70 || xo == 38);
        unsigned flags = kCrLate;
        if (rc(w) || control) flags |= kRefetch;  // post-dispatch serialized (604UM 6.4.7.3)
        takes(Unit::Float, 3, 1, flags);
        if (form == 18) takes(Unit::Float, major == 59 ? 18 : 32, major == 59 ? 18 : 32, flags | kUnpiped);
        if (form == 24 && major == 59) takes(Unit::Float, 18, 18, flags | kUnpiped);
        const bool compares = major == 63 && (xo == 0 || xo == 32 || xo == 64);
        crTo(compares ? crfD(w) : 1);
        return;
    }
    if (op.unit == Unit::Load) {
        const bool stores = op.flags & kAlone;
        const bool floats = (major >= 48 && major <= 55) || (major == 31 && (xo == 535 || xo == 567 || xo == 599 || xo == 631));
        crTo(0);
        if (major == 46 || major == 47) {  // lmw, stmw: a register a cycle
            const unsigned n = 32 - rD(w);
            takes(Unit::Load, n + 2, n, kSerial | (major == 47 ? kAlone : 0));
        } else if (major == 31 && (xo == 597 || xo == 725)) {  // lswi, stswi
            const unsigned n = ((rB(w) ? rB(w) : 32) + 3) / 4;
            takes(Unit::Load, (xo == 597 ? 2 * n : n) + 2, xo == 597 ? 2 * n : n, kSerial | (xo == 725 ? kAlone : 0));
        } else if (major == 31 && (xo == 533 || xo == 661)) {
            op.flags = uint8_t(kSerial | (xo == 661 ? kAlone : 0));  // their clocks go by xer
        } else if (major == 31 && (xo == 20 || xo == 150)) {
            takes(Unit::Load, 3, 1, kSerial | (xo == 150 ? kAlone : 0));
        } else if (major == 31 && (xo == 54 || xo == 86 || xo == 470 || xo == 982 || xo == 1014 || xo == 246 ||
                                   xo == 278 || xo == 306 || xo == 566)) {
            takes(Unit::Load, 3, 1, xo == 246 || xo == 278 ? 0 : kSerial);
        } else {
            takes(Unit::Load, stores || floats ? 3 : 2, 1, stores ? kAlone : 0);
        }
        return;
    }
    if (op.unit == Unit::System) {
        if (major == 17 || (major == 19 && (xo == 50 || xo == 150))) {  // sc, rfi, isync: completion alone
            takes(Unit::Condition, 1, 1, kSerial | kRefetch);
            return;
        }
        if (major == 19) {  // cr logic and mcrf, in the branch unit or the 604e's cr unit
            takes(Unit::Condition, 1, 1, kSerial);
            if (xo == 0) {
                op.from = {uint8_t(kCrField + crfS(w)), kNone, kNone, kNone};
                crTo(crfD(w));
            } else {
                op.from = {field(rA(w)), field(rB(w)), field(rD(w)), kNone};
                crTo(rD(w) / 4);
            }
            return;
        }
        switch (xo) {
        case 598: takes(Unit::Load, 1, 1, kSerial | kRefetch); return;  // sync
        case 854: takes(Unit::Load, 1, 1, kSerial); return;             // eieio
        case 144: {                                                     // mtcrf
            const unsigned fields = (w >> 12) & 255u;
            if (fields && !(fields & (fields - 1))) {
                takes(Unit::Integer, 1, 1);
                crTo(7 - unsigned(std::countr_zero(fields)));
            } else {
                takes(Unit::System, 1, 1, kSerial | kDispatchSerial);
            }
            return;
        }
        case 512:  // mcrxr
            takes(Unit::System, 3, 1, kSerial | kRefetch);
            crTo(crfD(w));
            return;
        case 467: {  // mtspr
            const unsigned n = sprField(w);
            if (n == kSprLr || n == kSprCtr) takes(Unit::System, 1, 1, kDispatchSerial);
            else if (n == kSprXer || (n >= kSprIbat0u && n < kSprDbat0u)) takes(Unit::System, 1, 1, kSerial | kRefetch);
            else takes(Unit::System, 1, 1, kSerial | kEarly);
            return;
        }
        case 146: case 210: case 242:  // mtmsr, mtsr, mtsrin
            takes(Unit::System, 1, 1, kSerial | kRefetch);
            return;
        default:  // mfspr, mftb, mfmsr, mfcr, mfsr
            takes(Unit::System, 3, 1, kSerial | kEarly);
            return;
        }
    }
    // --- integer ---
    const bool compares = major == 10 || major == 11 || (major == 31 && (xo == 0 || xo == 32));
    crTo(compares ? crfD(w) : 0);
    if (major == 7) {  // mulli
        takes(Unit::System, 3, 1, kEarly);
        return;
    }
    if (major == 31 && (arithmetic == 235 || arithmetic == 75 || arithmetic == 11)) {
        op.unit = Unit::System;
        op.flags = uint8_t(kMultiply | (oe(w) ? 0 : kEarly));
        return;
    }
    if (major == 31 && (arithmetic == 491 || arithmetic == 459)) {
        takes(Unit::System, 20, 19, oe(w) ? 0 : kEarly);
        return;
    }
    // what takes the carry in waits to be the oldest (604UM 6.4.7.2)
    const bool carriesIn = major == 31 && (arithmetic == 138 || arithmetic == 234 || arithmetic == 202 || arithmetic == 136 ||
                                           arithmetic == 232 || arithmetic == 200);
    if (op.latency) takes(Unit::Integer, 1, 1, (carriesIn ? kSerial : 0) | (isLogic(w) ? kCrLate : 0));
}

// a cycle less when rB's top 15 bits say nothing (604UM 6.7)
template <class Model>
unsigned Ppc60x<Model>::multiplyClocks(uint32_t w) const {
    const uint32_t b = r_[rB(w)], top = b >> 17;
    const bool early = top == 0 || (xo9(w) != 11 && top == 0x7FFFu);
    return early ? 3 : 4;
}

// --- branch prediction (604UM 6.4.4) ---

template <class Model>
unsigned Ppc60x<Model>::branchKey(uint32_t w, bool taken) {
    constexpr unsigned kIgnoreCondition = 0x10, kKeepCtr = 0x04;
    auto& p = predictor_;
    const unsigned bo = rD(w);
    const bool bySpr = opcode(w) == 19;  // the target is in lr or ctr
    const bool always = opcode(w) == 18 || ((bo & kIgnoreCondition) && (bo & kKeepCtr));
    const unsigned entry = p.find(pc_);
    const bool held = entry != p.kNoEntry;
    const bool followed = held && taken && p.to[entry] == nextPc_;
    constexpr unsigned kBySpr = Model::k604e ? kByRegister : kByDispatch;
    unsigned by = kByTargetCache;
    if (always) {
        by = followed ? kByTargetCache : bySpr ? kBySpr : kByDecode;
    } else if (!(bo & kKeepCtr)) {
        // ctr's shadow is known at dispatch; a cr bit with it is not
        const bool counted = ((ctr_ != 0) != ((bo & 2u) != 0));
        if (counted != taken) by = kByExecute;
        else if (taken ? !followed : held) by = kByDispatch;
    } else {
        uint8_t& h = p.history[(pc_ >> 2) & (p.kHistory - 1)];
        // without the table: backward taken, forward not, reversed by bo's y bit
        const bool backward = opcode(w) == 16 && (w & 0x8000u);
        const bool guess = (hid0_ & kHid0History) ? h >= 2 : backward != ((bo & 1u) != 0);
        const uint8_t now = uint8_t(taken ? std::min(h + 1, 3) : std::max(h - 1, 0));
        if (now != h) h = now, ++contents_;
        if (guess != taken) by = kByExecute;
        else if (taken ? !followed : held) by = bySpr && taken ? kBySpr : kByDecode;
    }
    if (by == kByExecute) ++notes_.mispredicted;
    if (followed) ++notes_.targetHits;
    if (taken && !followed && !(Model::k604e && (hid0_ & kHid0NoTargets))) {
        p.keep(pc_, nextPc_);
        ++contents_;
    } else if (!taken && held) {
        p.drop(entry);
        ++contents_;
    }
    return by << 1 | unsigned(taken);
}

// --- the pipeline ---

// t_ as offsets from its clock; a time too old to delay anything counts as the oldest that could not
template <class Model>
typename Ppc60x<Model>::Pipe Ppc60x<Model>::pipeOf(const Timing& t) {
    Pipe p;
    unsigned n = 0;
    const uint64_t at = std::max(t.fetched + kFetchToDispatch, t.dispatched);  // no dispatch comes sooner
    auto late = [&](uint64_t c, uint64_t low) { p.v[n++] = int16_t(int64_t(std::max(c, low) - t.clock)); };
    // rings: only the order from the next entry on matters
    auto ring = [&](const auto& r) {
        for (unsigned i = 0; i < r.at.size(); ++i) late(r.free(i), at);
    };
    late(t.fetched, 0);
    late(t.dispatched, 0);
    late(t.retired, 0);
    const bool sameCycle = at == t.dispatched;
    p.v[n++] = t.inFetch;
    p.v[n++] = sameCycle ? t.inDispatch : 0;
    p.v[n++] = t.inRetire;
    p.v[n++] = sameCycle ? t.used : 0;
    late(t.interlock, Model::k604e ? t.fetched + 1 : at);  // the 604e's decode asks if one is pending
    for (uint64_t c : t.unit) late(c, at + 1);
    for (const auto& u : t.began)
        for (uint64_t c : u) late(c, at);
    for (const auto& r : t.station) ring(r);
    for (unsigned i = 0; i < t.queue.at.size(); ++i) late(t.queue.free(i), t.fetched);
    ring(t.completion);
    ring(t.gprs);
    ring(t.fprs);
    ring(t.crs);
    ring(t.branches);
    for (uint64_t c : t.ready) late(c, at + 1);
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
    t.used = uint8_t(p.v[n++]);
    t.interlock = next();
    for (uint64_t& c : t.unit) c = next();
    for (auto& u : t.began)
        for (uint64_t& c : u) c = next();
    for (auto& r : t.station) ring(r);
    ring(t.queue);
    ring(t.completion);
    ring(t.gprs);
    ring(t.fprs);
    ring(t.crs);
    ring(t.branches);
    for (uint64_t& c : t.ready) c = next();
    timingStale_ = false;
}

// a branch's word too: key is its branchKey, ~0 for any other
template <class Model>
void Ppc60x<Model>::timeBranch(const Op& op, uint32_t w, unsigned key) {
    Timing& t = t_;
    const bool branch = op.unit == Unit::Branch;
    const bool serial = !(hid0_ & kHid0Parallel);

    // --- fetch: four a cycle, while the queue has room (604UM 6.2.1.1.1, 6.4.1) ---
    if (t.queue.free() > t.fetched) {
        t.fetched = t.queue.free();
        t.inFetch = 0;
    }
    const uint64_t fetchedAt = t.fetched;
    if (++t.inFetch == kWide) {
        t.inFetch = 0;
        ++t.fetched;
    }

    // --- dispatch: in order, one to a unit a cycle (604UM 6.6.1) ---
    unsigned gprs = 0, fprs = 0, crs = 0;
    for (uint8_t r : op.to) {
        gprs += r < kNone;
        fprs += r >= kFpr && r < kCrField;
        crs += r >= kCrField;
    }
    const uint64_t before = t.dispatched;
    uint64_t least = std::max({fetchedAt + kFetchToDispatch, before, t.completion.free()});
    if (gprs) least = std::max(least, t.gprs.free(gprs - 1));
    if (fprs) least = std::max(least, t.fprs.free(fprs - 1));
    if (crs) least = std::max(least, t.crs.free(crs - 1));
    // no word after a fourth unfinished branch, nor one of ctr's users past the interlock
    least = std::max(least, t.branches.free());
    if (branch || op.unit == Unit::Condition || (op.flags & kDispatchSerial)) least = std::max(least, t.interlock);
    if (serial) least = std::max(least, t.retired + 1);
    auto from = [&](unsigned u, unsigned bus) {
        const uint64_t at = std::max(least, t.station[u].free());
        return at == before && (t.inDispatch >= kWide || (t.used >> bus & 1u)) ? at + 1 : at;
    };
    unsigned u = 0;
    switch (op.unit) {
    case Unit::Integer: u = from(1, 1) < from(0, 0) ? 1 : 0; break;
    case Unit::Load: u = kLsu; break;
    case Unit::Float: u = kFpu; break;
    case Unit::System: u = kMciu; break;
    default: u = kBpu; break;
    }
    // the 604e's cr unit shares the branch unit's dispatch bus (604eUM C.5)
    const unsigned bus = u;
    if (Model::k604e && op.unit == Unit::Condition) u = kCru;
    const uint64_t at = from(u, bus);
    unitUsed_ = u;
    if (at != before) t.inDispatch = t.used = 0;
    t.dispatched = at;
    ++t.inDispatch;
    t.used = uint8_t(t.used | 1u << bus);
    if (branch) t.inDispatch = kWide;  // nothing follows a branch in its cycle
    t.queue.take(at);

    // --- execute ---
    uint64_t begin = at + 1;
    for (uint8_t r : op.from) begin = std::max(begin, t.ready[r]);
    if (op.flags & kSerial) begin = std::max(begin, t.retired + 1);  // once the oldest (604UM 6.4.7.2)
    unsigned latency = op.latency, throughput = op.throughput;
    if (op.flags & kMultiply) {
        latency = multiplyClocks(w);
        throughput = latency - 2;
    } else if (!latency) {
        // lswx and stswx: the count is in xer
        const unsigned n = ((xer_ & 0x7Fu) + 3) / 4;
        throughput = std::max(1u, xo10(w) == 533 ? 2 * n : n);
        latency = throughput + 2;
    }
    if (op.unit == Unit::Integer) {
        // a later word may go first: only a cycle already taken is lost
        auto& began = t.began[u];
        while (begin == began[0] || begin == began[1]) ++begin;
        began[0] = began[1];
        began[1] = begin;
    } else {
        begin = std::max(begin, t.unit[u]);
        t.unit[u] = begin + throughput;
    }
    const uint64_t done = begin + latency;
    t.station[u].take(begin);
    for (uint8_t r : op.to) t.ready[r] = done + (r >= kCrField && (op.flags & kCrLate) ? 1 : 0);
    if (op.to[0] == kCr || op.to[1] == kCr)
        for (unsigned f = 0; f < 8; ++f) t.ready[kCrField + f] = done;
    t.ready[kNone] = 0;

    // --- complete: in order, four a cycle, a store the first of its cycle, nothing after a taken branch ---
    uint64_t out = std::max(op.flags & kEarly ? done - 1 : done, t.retired);
    if (out == t.retired && (t.inRetire >= kWide || ((op.flags & kAlone) && t.inRetire))) ++out;
    if (out != t.retired) {
        t.retired = out;
        t.inRetire = 0;
    }
    ++t.inRetire;
    if (branch && (key & 1u)) t.inRetire = kWide;
    t.completion.take(out + 1);
    for (unsigned i = 0; i < gprs; ++i) t.gprs.take(std::max(out, done) + 1);
    for (unsigned i = 0; i < fprs; ++i) t.fprs.take(std::max(out, done) + 1);
    for (unsigned i = 0; i < crs; ++i) t.crs.take(std::max(out, done) + 1);

    // --- what it holds back ---
    if (op.unit == Unit::Load && throughput > 1) t.dispatched = at + throughput - 1;  // a string a word a cycle
    if (op.flags & kDispatchSerial) t.interlock = begin + latency;
    if (op.flags & kRefetch) {
        t.fetched = std::max(t.fetched, out + 1);
        t.inFetch = 0;
    }
    if (branch) {
        t.branches.take(out);
        unsigned by = key >> 1;
        if (by == kByRegister) by = t.interlock > fetchedAt + 1 ? kByDispatch : kByDecode;
        lateBy_ = by;
        uint64_t target = fetchedAt + 1;
        if (by == kByDecode) target = fetchedAt + 2;
        if (by == kByDispatch) target = at + 1;
        if (by == kByExecute) target = begin + 1;
        if ((key & 1u) || by != kByTargetCache) {
            t.fetched = std::max(t.fetched, target);
            t.inFetch = 0;
        }
    }
    if (out > t.clock) t.clock = out;
}

template <class Model>
void Ppc60x<Model>::timeOp(const Op& op, uint32_t w) { timeBranch(op, w, ~0u); }

}  // namespace happymac
