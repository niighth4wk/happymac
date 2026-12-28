// ppc60x_idle.hpp - an idle loop's passes repeated without running them
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD), ch. 3 (the caches),
// 5 (the tlbs), 6 (timing)

// a pass that read no clock, reached the board only for what always takes the same time, and came
// back to its start, with what the caches, the branch tables, the tlbs and the board's cache hold,
// repeats exactly until an event or the decrementer ends it. a pass so ended is kept, and repeats again
// once all that steers it is back, the memory behind its fills too

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace happymac {

// --- the state a pass must come back to ---

// the time base and decrementer are not here: they follow the clock, and a pass that reads them never proves
template <class Model>
void Ppc60x<Model>::idleImage(std::vector<uint8_t>& image) {
    if (image.empty()) image.resize(4096);
    size_t at = 0;
    auto append = [&](const auto& value) {
        std::memcpy(image.data() + at, &value, sizeof value);
        at += sizeof value;
    };
    append(r_);
    append(hidden_);
    append(f_);
    const uint32_t words[] = {fpscr_, floatEnabled_, pc_, cr_, xer_, lr_, ctr_, msr_, srr0_, srr1_, dsisr_, dar_,
                              sdr1_, ear_, hid0_, iabr_, dmiss_, dcmp_, hash1_, hash2_, imiss_, icmp_, rpa_,
                              reservedLine_, uint32_t(reserved_), uint32_t(externalInterrupt_),
                              uint32_t(decrementerRequest_)};
    append(words);
    if constexpr (k604) {
        const uint32_t more[] = {dabr_, pir_, mmcr0_, pmc_[0], pmc_[1], sia_, sda_};
        append(more);
    }
    if constexpr (k750) {
        const uint32_t more[] = {dabr_, mmcr0_, mmcr1_, pmc_[0], pmc_[1], pmc_[2], pmc_[3], sia_, l2_.control(), ictc_,
                                 thrm_[0], thrm_[1], thrm_[2], uint32_t(l2BusyUntil_ > t_.clock)};
        append(more);
    }
    append(sprg_);
    append(ibat_);
    append(dbat_);
    append(sr_);
    findPipe();
    append(pipe_);
    image.resize(at);
}

// which way holds a line shows nowhere, only the order the ways are replaced in
template <class Model>
bool Ppc60x<Model>::sameLines(const Cache& a, const Cache& b) {
    for (unsigned set = 0; set < kSets; ++set) {
        // an invalid way is filled first, by its number
        bool byNumber = false;
        if constexpr (kWays == 8) {
            for (unsigned k = 0; k < kWays; ++k) byNumber |= a.sets[set][k].state == Mei::I;
            if (byNumber && a.oldest[set] != b.oldest[set]) return false;
        }
        for (unsigned k = 0; k < kWays; ++k) {
            auto way = [&](const Cache& c) {
                if (kWays == 8) return byNumber ? k : unsigned(treeWay(c.oldest[set], k));
                return kWays == 2 ? c.oldest[set] ^ k : unsigned(c.oldest[set]) >> 2 * k & 3u;
            };
            const Line &x = a.sets[set][way(a)], &y = b.sets[set][way(b)];
            if (x.state != y.state) return false;
            if (x.state != Mei::I && (x.tag != y.tag || x.data != y.data)) return false;
        }
    }
    return true;
}

template <class Model>
bool Ppc60x<Model>::samePages(const Tlb& a, const Tlb& b) {
    if constexpr (!kSearches) return a.oldest == b.oldest && a.sets == b.sets;  // a miss puts the way in srr1
    for (unsigned set = 0; set < kTlbSets; ++set)
        for (unsigned k = 0; k < kTlbWays; ++k)
            if (!(a.sets[set][a.oldest[set] ^ k] == b.sets[set][b.oldest[set] ^ k])) return false;
    return true;
}

template <class Model>
bool Ppc60x<Model>::sameContents(const Contents& held) const {
    if constexpr (k750)
        if (held.beyond != l2_.state()) return false;
    return samePages(held.dataPages, dtlb_) && samePages(held.codePages, itlb_) && held.predictor.same(predictor_) &&
           sameLines(held.data, dcache_) && sameLines(held.code, icache_);
}

// --- finding and proving a pass ---

template <class Model>
void Ppc60x<Model>::idleSync() {
    idle_.changes = idleChanges_;
    idle_.contents = contents_;
    idle_.transfers = steadyTransfers_;
    idle_.writes = memoryWrites_;
    idle_.pushes = pushes_;
}

// a proven pass that ended is kept: what interrupted it may put everything back
template <class Model>
void Ppc60x<Model>::idleLeave() {
    if (idle_.pass().proven) idle_.at ^= 1u;
    idle_.pass().proven = false;
}

template <class Model>
void Ppc60x<Model>::idleBegin() {
    idleLeave();
    idle_.phase = IdlePhase::Recording;
    idle_.startSteps = stepsSoFar();
    idle_.startClock = t_.clock;
    idle_.startInstructions = instructions_;
    idleSync();
    if (bus_.steady) bus_.steady->hold(idle_.at);
    Pass& pass = idle_.pass();
    pass.head = pc_;
    pass.fills.clear();
    pass.pushed.clear();
    idleImage(pass.image);
    if (pass.held.empty()) pass.held.resize(1);
    Contents& held = pass.held[0];
    held.code = icache_;
    held.data = dcache_;
    held.predictor = predictor_;
    held.codePages = itlb_;
    held.dataPages = dtlb_;
    if constexpr (k750) held.beyond = l2_.state();
}

// a line filled while a pass is looked for: as memory had it when the pass began, unless cast out since
template <class Model>
void Ppc60x<Model>::idleFilled(uint32_t base, const uint8_t* memory) {
    Pass& pass = idle_.pass();
    if (std::find(pass.pushed.begin(), pass.pushed.end(), base) != pass.pushed.end()) return;
    if (pass.fills.size() > kIdleMostFills) return;
    pass.fills.push_back({base, {}});
    std::memcpy(pass.fills.back().data.data(), memory, kLineBytes);
}

// a line about to be cast out while a pass is looked for
template <class Model>
void Ppc60x<Model>::idlePushed(uint32_t base, const uint8_t* memory) {
    Pass& pass = idle_.pass();
    if (pass.pushed.size() >= kIdleMostPushes) ++idleChanges_;  // too much written to look through
    idleFilled(base, memory);
    if (std::find(pass.pushed.begin(), pass.pushed.end(), base) == pass.pushed.end()) pass.pushed.push_back(base);
}

// whether the memory a pass reads and writes past the caches is as when it began
template <class Model>
bool Ppc60x<Model>::idleMemory(const Pass& pass) const {
    if (pass.fills.size() > kIdleMostFills) return false;
    for (const auto& fill : pass.fills) {
        const uint8_t* memory = bus_.readPage ? bus_.readPage(fill.base & ~kPageOffset) : nullptr;
        if (memory) memory += fill.base & kPageOffset;
        else memory = bus_.snoopMemory ? bus_.snoopMemory(fill.base, kLineBytes) : nullptr;
        if (!memory || std::memcmp(memory, fill.data.data(), kLineBytes)) return false;
    }
    return true;
}

template <class Model>
void Ppc60x<Model>::idleGiveUp() {
    idleLeave();
    idle_.phase = IdlePhase::Waiting;
    idle_.countdown = idle_.wait;
    idle_.stride = 1;
    idle_.wait = std::min(idle_.wait * 2u, kIdleLongestWait);
}

template <class Model>
void Ppc60x<Model>::idleRunBegins() {
    if (idle_.phase == IdlePhase::Waiting) return;
    // a pass being looked for goes on: what came between shows in what is compared
    idle_.countdown = idle_.stride = 1;
    if (idle_.phase != IdlePhase::Recording || !idle_.pass().proven) return;
    idle_.phase = IdlePhase::Seeking;
    idle_.startSteps = stepsSoFar();
}

// at the head: whether everything that steers the pass is as it was
template <class Model>
bool Ppc60x<Model>::idleSame() {
    const Pass& pass = idle_.pass();
    if (idle_.changes != idleChanges_ || std::memcmp(pass.image.data(), &r_, sizeof r_)) return false;
    // lines filled anew hold what memory holds, unless another master wrote it
    const bool transfers = idle_.transfers != steadyTransfers_;
    if ((transfers || (pass.proven && pass.transfers)) && idle_.writes != memoryWrites_) return false;
    idleImage(idle_.scratch);
    if (idle_.scratch != pass.image) return false;
    const Contents& held = pass.held[0];
    if (idle_.contents == contents_)
        return held.code.oldest == icache_.oldest && held.data.oldest == dcache_.oldest &&
               held.codePages.oldest == itlb_.oldest && held.dataPages.oldest == dtlb_.oldest;
    // lines cast out since, by the pass or by what came between, may have changed what it reads
    return sameContents(held) && (!transfers || bus_.steady->same(idle_.at)) &&
           (idle_.pushes == pushes_ || idleMemory(pass));
}

// at the kept pass's head: whether all of it is back, whatever came between
template <class Model>
bool Ppc60x<Model>::idleBack() {
    const Pass& kept = idle_.kept();
    if (!kept.proven || pc_ != kept.head || std::memcmp(kept.image.data(), &r_, sizeof r_)) return false;
    idleImage(idle_.scratch);
    if (idle_.scratch != kept.image || !sameContents(kept.held[0])) return false;
    if (!kept.transfers) return true;
    return bus_.steady->same(idle_.at ^ 1u) && idleMemory(kept);
}

template <class Model>
void Ppc60x<Model>::idleLook(uint64_t count, uint64_t untilCycles) {
    idle_.countdown = idle_.stride = 1;
    if (hooked() || exceptionTrace_ || monitored_) {  // an instrument sees every instruction
        idleGiveUp();
        return;
    }
    if (idle_.phase == IdlePhase::Waiting) {
        // the instruction about to run is the head to try
        idle_.tries = idle_.fruitless = 0;
        idle_.window = kIdleFirstWindow;
        idleBegin();
        return;
    }
    const uint64_t steps = stepsSoFar() - idle_.startSteps;
    bool checked = false;
    if (!idle_.pass().proven) {
        if (idleBack()) {
            idle_.at ^= 1u;
            idleSync();
            checked = true;
        } else if (idle_.phase == IdlePhase::Returning) {
            // not back within a pass's length: another is looked for beside it
            if (steps >= idle_.kept().steps) idleBegin();
            return;
        } else if (idle_.changes != idleChanges_) {
            if (++idle_.tries >= kIdleTries) idleGiveUp();
            else idleBegin();
            return;
        } else if (pc_ != idle_.pass().head || t_.clock <= idle_.startClock || !idleSame()) {
            if (steps < idle_.window) return;
            // the head may lie before the loop, or the pass be longer
            if (idle_.window >= kIdleLastWindow) {
                idleGiveUp();
                return;
            }
            idle_.window *= 2;
            idleBegin();
            return;
        } else {
            Pass& pass = idle_.pass();
            pass.proven = true;
            pass.clocks = t_.clock - idle_.startClock;
            pass.steps = steps;
            pass.instructions = instructions_ - idle_.startInstructions;
            pass.contents = idle_.contents != contents_;
            pass.transfers = idle_.transfers != steadyTransfers_;
            if (pass.transfers) bus_.steady->measure(idle_.at);
        }
    } else {
        if (steps > 2 * kIdleLastWindow) {
            idleGiveUp();
            return;
        }
        if (pc_ != idle_.pass().head) return;
    }
    const Pass& pass = idle_.pass();
    // whole passes that end before the batch does and before the decrementer passes 0
    auto before = [&](uint64_t end) -> uint64_t {
        end = std::min(end, decrementerClock_);
        if (end <= t_.clock || count <= stepsThisRun_ + 1) return 0;
        const uint64_t n = std::min((end - t_.clock - 1) / pass.clocks, (count - stepsThisRun_ - 1) / pass.steps);
        return pass.contents && n * pass.steps < kIdleWorthwhile ? 0 : n;
    };
    uint64_t n = before(untilCycles);
    // events the processor cannot see end no pass; they run ahead with a pass to spare
    const uint64_t most = bus_.nextUnseen && bus_.nextUnseen() ? before(~uint64_t(0)) : 0;
    const bool ahead = most > 1 && most > n;
    // with no room for a pass the state is checked where one fits
    if (n || ahead) {
        if (!checked && !idleSame()) {
            idle_.tries = 0;
            idle_.window = std::max(kIdleFirstWindow, std::bit_ceil(unsigned(pass.steps)));
            idleLeave();
            idle_.phase = IdlePhase::Returning;
            idle_.startSteps = stepsSoFar();
            return;
        }
        idleSync();
        if (ahead) n = std::max(n, before(bus_.runUnseen(t_.clock + (most - 1) * pass.clocks, pass.clocks)));
        if (n) idleRepeat(n);
        idle_.tries = idle_.fruitless = 0;
        idle_.wait = kIdleFirstWait;
    } else if (++idle_.fruitless >= kIdleFruitless && !pass.contents) {
        idleGiveUp();  // too short a window to repeat any, too often: look less
        return;
    }
    idle_.phase = IdlePhase::Recording;
    idle_.startSteps = stepsSoFar();
    if (pass.steps > 1) idle_.countdown = idle_.stride = unsigned(pass.steps);
}

// n passes like the proven one: the pipeline is in the same state, by its number, n passes on
template <class Model>
void Ppc60x<Model>::idleRepeat(uint64_t n) {
    const Pass& pass = idle_.pass();
    findPipe();
    t_.clock += n * pass.clocks;
    timingStale_ = true;
    instructions_ += n * pass.instructions;
    stepsThisRun_ += n * pass.steps;
    stepClock_ = t_.clock;
    idle_.repeated += n * pass.steps;
    if (pass.transfers) bus_.steady->repeat(idle_.at, n);
}

}  // namespace happymac
