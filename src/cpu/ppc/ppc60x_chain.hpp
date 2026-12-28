// ppc60x_chain.hpp - host code that goes from block to block by itself
// references: PowerPC 750 RISC Microprocessor User's Manual 6.4.1 (branch prediction); PowerPC 604
// User's Manual 6.4.4; Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2

// a node is a block's host code. a pace is what the node takes when begun in one state of the
// pipeline: its clocks, and for each way its branch can go the pace that follows. the code is one
// for all its paces, which keeps it small in the host's cache. c++ is met only at a deadline, a
// way out not joined yet, and a word that ends the run. what a node does is exactly what
// runBlock would have done

#pragma once

#include "happymac/cpu/ppc/host_code.hpp"
#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>

#include "ppc60x_internal.hpp"
#include "ppc60x_translate.hpp"

namespace happymac {

using namespace ppc;

namespace {
constexpr size_t kNodeSlots = 32768;
constexpr uint8_t kNodeHeat = 6;  // times a block is met in one state before it has a node
}  // namespace

// --- finding and forgetting ---

template <class Model>
size_t Ppc60x<Model>::nodeSlot(uint32_t pc, uint32_t from, uint32_t stamp) {
    static_assert(kNodeSlots == 1u << 15);
    return (((pc >> 2) * 0x9E3779B1u ^ from * 0x85EBCA6Bu ^ stamp * 0x27D4EB2Fu) * 0xC2B2AE35u) >> 17;
}

// the pace for the word about to run, 0 if none
template <class Model>
uint32_t Ppc60x<Model>::nodeHere() {
    const uint32_t stamp = fetchCode_->stamp;
    for (const NodeSlot& s : nodeSlots_[nodeSlot(pc_, pipe_, stamp)].at)
        if (s.pc == pc_ && s.from == pipe_ && s.stamp == stamp) return s.index;
    // pushed out of the table
    for (uint32_t at = fetchCode_->nodes[(pc_ & kLineMask) / 4]; at && at < nodes_.size(); at = nodes_[at].sibling) {
        const Node& n = nodes_[at];
        if (n.code != fetchCode_) break;
        if (n.pc != pc_ || n.stamp != stamp) continue;
        for (uint32_t k = n.paces; k; k = chainData_->paces[k].sibling)
            if (chainData_->paces[k].from == pipe_) {
                keepSlot(pc_, pipe_, stamp, k);
                return k;
            }
    }
    return 0;
}

template <class Model>
void Ppc60x<Model>::keepSlot(uint32_t pc, uint32_t from, uint32_t stamp, uint32_t index) {
    auto& slots = nodeSlots_[nodeSlot(pc, from, stamp)].at;
    auto free = std::find_if(slots.begin(), slots.end(), [](const NodeSlot& s) { return s.index == 0; });
    if (free == slots.end()) free = slots.begin() + (nodeVictim_++ & 3u);
    *free = {pc, from, stamp, index};
}

template <class Model>
uint32_t Ppc60x<Model>::jumpSlot(uint32_t from) { return (from * 0x9E3779B1u) >> 16; }

template <class Model>
void Ppc60x<Model>::dropNodes() {
    nodesStale_ = false;
    nodes_.assign(1, Node{});
    nodeSlots_.assign(kNodeSlots, NodeSlots{});
    nodeHeat_.assign(kNodeSlots, 0);
    heldOps_.resize(size_t(kHelds) * kLineWords);
    helds_ = 0;
    chainSite_ = nullptr;
    pace_ = nullptr;
    if (!chainData_) return;
    chainData_->held.fill(Held{});
    chainData_->jumps.fill(Jump{});
    paceAfters_.assign(kKeys, {});
    paceCount_ = kKeys;
    for (unsigned key = 0; key < kKeys; ++key) {
        Pace& p = chainData_->paces[key] = Pace{};
        p.entry = p.inLine = chain_.unmet;
        p.from = key;
    }
}

// the cache block pc is in, as the last fetch found it
template <class Model>
uint32_t Ppc60x<Model>::heldAt() {
    const Fetched& f = fetched_[(pc_ >> 5) & (kFetched - 1)];
    const auto fresh = [&] {
        return f.block == pc_ >> 5 && f.code == fetchCode_ && f.stamp == fetchCode_->stamp && f.translations == translations_ &&
               f.tlbStamp == itlb_.stamps[f.tlbSet];
    };
    bool known = fresh();
    if (!known) {  // it came by a miss, which notes nothing: found again
        fetchLine_ = nullptr;
        if (!fetchHeld()) return kHelds;
        known = fresh();
    }
    const uint8_t from = known ? f.tlbSet : kNoSet;
    const uint8_t mode = translations_ & 15u;
    uint32_t slot = ((pc_ >> 5) * 0x9E3779B1u ^ (fetchCode_->stamp << 4 | mode) * 0x85EBCA6Bu) >> 18;
    static_assert(kHelds == 1u << 14);
    for (unsigned k = 0; k < 64; ++k, slot = (slot + 1) & (kHelds - 1)) {
        Held& h = chainData_->held[slot];
        if (h.used && !(h.block == pc_ >> 5 && h.stamp == fetchCode_->stamp && h.mode == mode && (!known || h.tlbSet == from))) continue;
        if (!h.used) {
            if (!known) return kHelds;
            if (++helds_ > kHelds / 2) nodesStale_ = true;
            h.used = true;
            h.block = pc_ >> 5;
            h.stamp = f.stamp;
            h.tlbSet = from;
            h.mode = mode;
            // the decoded block may be put to another use while the cache still holds this one
            for (unsigned i = 0; i < kLineWords; ++i) heldOps_[slot * kLineWords + i] = opAt(*fetchCode_, i);
        }
        if (known) {
            h.translations = f.translations;
            h.tlbStamp = f.tlbStamp;
            h.way = f.way;
            h.tlbValue = f.tlbValue;
        }
        return slot;
    }
    nodesStale_ = true;
    return kHelds;
}

// --- what the code calls ---

// the interpreter's view of the running node's start
template <class Model>
void Ppc60x<Model>::openNode() {
    const Pace& p = *pace_;
    const Node& n = nodes_[p.node];
    const uint32_t ran = chainMark_ - (chainBudget_ + n.words);
    chainMark_ -= ran;
    instructions_ += ran;
    stepsThisRun_ += ran;
    t_.clock = blockClock_;
    pipe_ = p.from;
    timingStale_ = true;
    blockPc_ = n.pc;
    runOps_ = n.ops;
    runClocks_ = p.clocks.data();
    runAfter_ = paceAfters_[size_t(&p - chainData_->paces.data())].data();
    inBlock_ = true;
}

template <class Model>
template <uint32_t (*How)(Ppc60x<Model>*, uint32_t)>
uint32_t Ppc60x<Model>::nodeWord(Ppc60x* c, uint32_t i) {
    c->openNode();
    const uint32_t stop = How(c, i);
    if (!stop) c->inBlock_ = false;
    return stop;
}

// whether the branch at pc finds its target held, and what it leaves
template <class Model>
uint32_t Ppc60x<Model>::nodeTarget(Ppc60x* c, uint32_t pc) {
    if constexpr (k750) {
        auto& p = c->predictor_;
        const unsigned entry = p.find(pc);
        if (entry != p.kNoEntry && p.to[entry] == c->nextPc_) return 1;
        p.keep(pc, c->nextPc_);
        ++c->contents_;
    }
    return 0;
}

template <class Model>
uint32_t Ppc60x<Model>::nodeKey(Ppc60x* c, uint32_t w, uint32_t pc) {
    c->pc_ = pc;
    return c->branchKey(w, c->nextPc_ != pc + 4);
}

// --- the code ---

template <class Model>
struct Ppc60x<Model>::ChainWriter : Ppc60x<Model>::Writer {
    using W = typename Ppc60x<Model>::Writer;
    using W::e;
    using W::c;
    using W::field;
    using W::self;

    void storeWord(const uint32_t& to, uint32_t v) {
        e.memory(0xC7, 0, field(to));
        e.u32(v);
    }
    void compareWord(HostAddress m, uint32_t v) {
        e.memory(0x81, 7, m);
        e.u32(v);
    }
    void to(const uint8_t* routine) { HostEmitter::land(e.jump(), routine); }
    void toIf(uint8_t condition, const uint8_t* routine) { HostEmitter::land(e.jumpIf(condition), routine); }

    // r15 points at the running pace, rbp at what all the code shares
    static HostAddress pace(size_t offset) { return {kR15, int32_t(offset)}; }
    static HostAddress next(unsigned key) { return pace(offsetof(Pace, out) + key * sizeof(typename Pace::Out)); }
    static HostAddress clocks(unsigned key) {
        return pace(offsetof(Pace, out) + key * sizeof(typename Pace::Out) + offsetof(typename Pace::Out, clocks));
    }
    HostAddress shared(const void* p) const {
        return {kRbp, int32_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(c.chainData_.get()))};
    }

    // on to the pace whose offset is in r15
    void go(bool sameLine) {
        e.registers(0x01, kRbp, kR15, 8);
        e.memory(0xFF, 4, pace(sameLine ? offsetof(Pace, inLine) : offsetof(Pace, entry)));  // jmp
    }
    // the way out `key` leaves its clocks
    void clockOn(HostAddress by) {
        e.load(kRax, by);
        e.registers(0x01, kRax, kR12, 8);
    }

    // --- a node's parts ---
    // the fetch of its cache block: whether the block fetched last time is there. ecx: its way
    void fetch(const Node& n) {
        const Held& h = c.chainData_->held[n.held];
        e.load(kRax, shared(&h.translations));
        e.memory(0x3B, kRax, field(c.translations_));
        toIf(HostEmitter::kNotEqual, c.chain_.refused);
        if (h.tlbSet != kNoSet) {
            e.load(kRax, shared(&h.tlbStamp));
            e.memory(0x3B, kRax, field(c.itlb_.stamps[h.tlbSet]));
            toIf(HostEmitter::kNotEqual, c.chain_.refused);
        }
        e.memory(0x0FB6, kRcx, shared(&h.way));
        HostAddress stamps = field(c.lineStamps_[n.set]);
        stamps.index = kRcx;
        stamps.scale = 2;
        compareWord(stamps, n.stamp);
        toIf(HostEmitter::kNotEqual, c.chain_.refused);
    }
    // no word begins at or after the batch's end
    void begins(const Node& n) {
        e.memory(0x0FB7, kRax, pace(offsetof(Pace, lastBegins)));
        e.registers(0x01, kR12, kRax, 8);
        e.registers(0x3B, kRax, kR13, 8);
        toIf(HostEmitter::kNotBelow, c.chain_.refused);
        e.withImmediate(7, kR14, n.words);
        toIf(HostEmitter::kLess, c.chain_.refused);
        e.withImmediate(5, kR14, n.words);
    }
    // what fetching it leaves, once its first word is sure to run: an interrupt taken first fetches nothing
    void fetched(const Node& n) {
        const Held& h = c.chainData_->held[n.held];
        const HostAddress order = field(c.icache_.oldest[n.set]);
        if constexpr (kWays == 2) {
            e.withImmediate(6, kRcx, 1);
        } else {
            e.memory(0x0FB6, kRdx, order);
            e.memory(0x8D, kRcx, {kRcx, 0, kRdx, kWays == 4 ? 2 : 3}, 8);
            HostAddress after = shared(c.chainData_->after.data());
            after.index = kRcx;
            e.memory(0x8A, kRcx, after);
        }
        e.memory(0x88, kRcx, order);
        if (h.tlbSet != kNoSet) {
            e.memory(0x8A, kRcx, shared(&h.tlbValue));
            e.memory(0x88, kRcx, field(c.itlb_.oldest[h.tlbSet]));
        }
    }

    // --- its ways out ---
    // a way not met yet leads to a pace that stands for its key, and so to c++
    struct Way {
        bool sameLine = false, byRegister = false;
    };
    Way way_{};
    struct Cold {  // a register's branch whose state is not known yet
        uint8_t* from = nullptr;
        unsigned key = 0;
    };
    std::array<Cold, 32> cold_{};
    unsigned colds_ = 0;
    void outcome(unsigned key) {
        if (way_.byRegister) {
            e.load(kRdx, next(key));
            e.registers(0x85, kRdx, kRdx);
            cold_[colds_++] = {e.jumpIf(HostEmitter::kEqual), key};
            clockOn(clocks(key));
            e.load(kRcx, field(c.nextPc_));
            to(c.chain_.byRegister);
            return;
        }
        clockOn(clocks(key));
        e.load(kR15, next(key));
        go(way_.sameLine);
    }
    // eax the key
    void outcomeByKey() {
        HostAddress by = clocks(0), on = next(0);
        by.index = on.index = kRax;
        by.scale = on.scale = 3;
        if (way_.byRegister) {
            e.load(kRdx, on);
            e.registers(0x85, kRdx, kRdx);
            cold_[colds_++] = {e.jumpIf(HostEmitter::kEqual), kAnyKey};
            clockOn(by);
            e.load(kRcx, field(c.nextPc_));
            to(c.chain_.byRegister);
            return;
        }
        e.load(kRcx, by);
        e.registers(0x01, kRcx, kR12, 8);
        e.load(kR15, on);
        go(way_.sameLine);
    }
    void writeCold() {
        for (unsigned i = 0; i < colds_; ++i) {
            HostEmitter::land(cold_[i].from, e.at);
            if (cold_[i].key == kAnyKey) e.store(kRax, field(c.chainKey_));
            else storeWord(c.chainKey_, cold_[i].key);
            to(c.chain_.outcome);
        }
    }
    // on to ecx in state edx
    void byRegister() {
        static_assert(sizeof(Jump) == 12 && kJumps == 65536);
        e.registers(0x69, kRax, kRdx);  // imul eax, edx, imm32
        e.u32(0x9E3779B1u);
        e.shift(5, kRax, 16);
        e.move(kR8, kRcx);
        e.shift(5, kR8, 2);
        e.registers(0x31, kR8, kRax);
        e.registers(0x0FB7, kRax, kRax);  // movzx eax, ax
        e.memory(0x8D, kRax, {kRax, 0, kRax, 1}, 8);  // times three
        HostAddress at = shared(c.chainData_->jumps.data());
        at.index = kRax;
        at.scale = 2;
        e.memory(0x8D, kR8, at, 8);
        e.memory(0x3B, kRcx, {kR8, offsetof(Jump, pc)});
        uint8_t* const otherPc = e.jumpIf(HostEmitter::kNotEqual);
        e.memory(0x3B, kRdx, {kR8, offsetof(Jump, pipe)});
        uint8_t* const otherPipe = e.jumpIf(HostEmitter::kNotEqual);
        e.load(kR15, {kR8, offsetof(Jump, pace)});
        go(false);
        HostEmitter::land(otherPc, e.at);
        HostEmitter::land(otherPipe, e.at);
        e.store(kRcx, field(c.pc_));
        e.store(kRdx, field(c.pipe_));
    }
    // --- the guess, once for all the branches ---
    // in: edx the branch's address, ecx where it went, r10 its word (a 604's). out: eax the outcome's key
    void bumpContents() { e.memory(0xFF, 0, field(c.contents_), 8); }
    template <class T>
    void count(const T& v) { e.memory(0xFF, 0, field(v), sizeof(T)); }
    static HostAddress indexed(HostAddress m, uint8_t by, uint8_t scale = 0) {
        m.index = int8_t(by);
        m.scale = scale;
        return m;
    }
    // eax the count before
    void moveHistory(bool taken) {
        if constexpr (k604 || k750) {
            e.move(kR8, kRdx);
            e.shift(5, kR8, 2);
            e.withImmediate(4, kR8, c.predictor_.kHistory - 1);
            const HostAddress h = indexed(field(c.predictor_.history), kR8);
            e.memory(0x0FB6, kRax, h);
            e.withImmediate(7, kRax, taken ? 3 : 0);
            uint8_t* const atEnd = e.jumpIf(HostEmitter::kEqual);
            e.memory(0xFE, taken ? 0 : 1, h);  // inc, dec
            bumpContents();
            HostEmitter::land(atEnd, e.at);
        }
    }
    // eax `taken`, and `wrong` too where the count said otherwise
    void judge(bool taken, unsigned wrong) {
        e.registers(0x31, kR8, kR8);
        e.withImmediate(7, kRax, 2);
        e.registers(0x0F90u | (taken ? HostEmitter::kBelow : HostEmitter::kNotBelow), 0, kR8);  // setcc r8b
        e.registers(0x69, kRax, kR8);  // imul eax, r8d, imm32
        e.u32(wrong);
        if (taken) e.withImmediate(1, kRax, 1);
    }
    // r8 the first entry kept for the branch, the flags its sign when there is none
    void firstTarget() {
        if constexpr (k604 || k750) {
            e.move(kR8, kRdx);
            e.shift(5, kR8, 2);
            e.move(kRax, kRdx);
            e.shift(5, kRax, 10);
            e.registers(0x31, kRax, kR8);
            e.registers(0x0FB6, kR8, kR8);
            static_assert(Model::Predictor::kChains == 256);
            e.memory(0x0FB6, kR8, indexed(field(c.predictor_.first), kR8));
            e.registers(0x84, kR8, kR8);
        }
    }
    void callOut(const void* f) {
        e.byte(0x48), e.byte(0x83), e.byte(0xEC), e.byte(Writer::kRoutineFrame);
        e.call(f);
        e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(Writer::kRoutineFrame);
    }
    void guess750(bool taken, bool history, bool targets) {
        if constexpr (k750) {
            if (history) {
                moveHistory(taken);
                judge(taken, 4);
            } else {
                e.set(kRax, taken);
            }
            if (!targets) return e.byte(0xC3);
            auto& p = c.predictor_;
            e.store(kRax, field(c.chainKey_));
            firstTarget();
            uint8_t* const none = e.jumpIf(HostEmitter::kSign);
            e.memory(0x3B, kRdx, indexed(field(p.from), kR8, 2));
            uint8_t* const another = e.jumpIf(HostEmitter::kNotEqual);
            e.memory(0x3B, kRcx, indexed(field(p.to), kR8, 2));
            uint8_t* const elsewhere = e.jumpIf(HostEmitter::kNotEqual);
            e.load(kRax, field(c.chainKey_));
            e.withImmediate(1, kRax, 2);
            e.byte(0xC3);
            for (uint8_t* j : {none, another, elsewhere}) HostEmitter::land(j, e.at);
            e.store(kRcx, field(c.nextPc_));
            if (HostEmitter::kArgument[1] != kRdx) e.move(HostEmitter::kArgument[1], kRdx);
            self();
            callOut(reinterpret_cast<const void*>(&nodeTarget));
            e.registers(0x01, kRax, kRax);
            e.memory(0x0B, kRax, field(c.chainKey_));
            e.byte(0xC3);
        }
    }
    // the usual cases: the target cache has the target of a branch taken, or nothing of one that is
    // not. any other is the interpreter's
    void guess604(bool taken, bool history) {
        if constexpr (k604) {
            auto& p = c.predictor_;
            uint8_t* others[3] = {};
            unsigned n = 0;
            firstTarget();
            if (taken) {
                others[n++] = e.jumpIf(HostEmitter::kSign);
                e.memory(0x3B, kRdx, indexed(field(p.from), kR8, 2));
                others[n++] = e.jumpIf(HostEmitter::kNotEqual);
                e.memory(0x3B, kRcx, indexed(field(p.to), kR8, 2));
                others[n++] = e.jumpIf(HostEmitter::kNotEqual);
                count(c.notes_.targetHits);
            } else {
                others[n++] = e.jumpIf(HostEmitter::kNotSign);
            }
            if (history) {
                moveHistory(taken);
                e.withImmediate(7, kRax, 2);
                uint8_t* const right = e.jumpIf(taken ? HostEmitter::kNotBelow : HostEmitter::kBelow);
                count(c.notes_.mispredicted);
                e.set(kRax, unsigned(taken) | 6u);  // put right by execute
                e.byte(0xC3);
                HostEmitter::land(right, e.at);
            }
            e.set(kRax, taken);
            e.byte(0xC3);
            for (unsigned i = 0; i < n; ++i) HostEmitter::land(others[i], e.at);
            keyFromCall();
        }
    }
    void keyFromCall() {
        e.store(kRcx, field(c.nextPc_));
        e.move(kRax, kRdx);
        e.move(HostEmitter::kArgument[2], kRax);
        e.move(HostEmitter::kArgument[1], kR10);
        self();
        callOut(reinterpret_cast<const void*>(&nodeKey));
        e.byte(0xC3);
    }
    // a branch gone this way: its guess and its target asked, and on
    void guessed(const Node& n, uint32_t w, uint32_t pc, bool taken) {
        const unsigned bo = rD(w);
        const bool always = opcode(w) == 18, onCondition = !always && !(bo & 0x10u);
        const bool history = (c.hid0_ & kHid0History) != 0, targets = taken && (c.hid0_ & kHid0Btic);
        if (k750 && !onCondition && !targets) return outcome(taken);
        e.set(kRdx, pc);
        if (way_.byRegister) e.load(kRcx, field(c.nextPc_));
        else e.set(kRcx, taken ? n.target : pc + 4);
        if constexpr (k604) {
            e.set(kR10, w);
            const bool counts = !always && !(bo & 4u);
            // the word after it as the target: not taken, but not foreseen either
            const bool nowhere = !taken && n.target == pc + 4;
            this->callShared(nowhere || (onCondition && (counts || !history)) ? c.chain_.key : c.chain_.guess[taken][onCondition]);
        } else {
            this->callShared(c.chain_.guess[taken][onCondition | unsigned(targets) << 1]);
            if (onCondition && !history) {  // the history is kept but not followed
                const bool backward = opcode(w) == 16 && (w & 0x8000u);
                const bool guess = backward != ((bo & 1u) != 0);
                e.withImmediate(4, kRax, 3);
                if (guess != taken) e.withImmediate(1, kRax, 4);
            }
        }
        outcomeByKey();
    }

    // the last word: which way it goes, what it writes, and a jump for each outcome
    void branches(Node& n, uint32_t w) {
        const unsigned bo = rD(w), bi = rA(w), major = opcode(w);
        const uint32_t pc = n.pc + 4 * (n.words - 1), next = pc + 4;
        const bool always = major == 18, toRegister = major == 19;
        if (toRegister) {
            e.load(kRax, xo10(w) == 16 ? field(c.lr_) : field(c.ctr_));
            e.withImmediate(4, kRax, ~3u);
            e.store(kRax, field(c.nextPc_));
        } else {
            n.target = always ? uint32_t(int32_t((w & 0x03FFFFFCu) << 6) >> 6) : uint32_t(int32_t(int16_t(w & 0xFFFC)));
            if (!aa(w)) n.target += pc;
        }
        if (lk(w)) storeWord(c.lr_, next);
        uint8_t* not_[2] = {};
        unsigned nots = 0;
        if (!always && !(bo & 4)) {
            e.memory(0xFF, 1, field(c.ctr_));  // dec
            not_[nots++] = e.jumpIf((bo & 2) ? HostEmitter::kNotEqual : HostEmitter::kEqual);
        }
        if (!always && !(bo & 16)) {
            e.memory(0xF7, 0, field(c.cr_));  // test
            e.u32(1u << (31 - bi));
            not_[nots++] = e.jumpIf((bo & 8) ? HostEmitter::kEqual : HostEmitter::kNotEqual);
        }
        // a branch to the word after it is not taken, as the interpreter sees it
        const bool nowhere = !toRegister && n.target == next;
        auto way = [&](bool taken) {
            way_.byRegister = toRegister && taken;
            way_.sameLine = !way_.byRegister && ((taken ? n.target : next) >> 5) == (n.pc >> 5);
            if (c.faster_ || (!k604 && !k750)) return outcome(taken);
            guessed(n, w, pc, taken);
        };
        if (toRegister) {
            // taken to the next word counts as not taken
            compareWord(field(c.nextPc_), next);
            uint8_t* const there = e.jumpIf(HostEmitter::kNotEqual);
            to(c.chain_.any);
            HostEmitter::land(there, e.at);
        }
        way(!nowhere);
        if (nots) {
            for (unsigned k = 0; k < nots; ++k) HostEmitter::land(not_[k], e.at);
            if (nowhere) return to(c.chain_.any);
            way(false);
        }
    }
    // --- multiplies ---
    // rb's size says how long it takes, asked before the work, which may change it
    void multiplies(const Op& op) {
        const uint32_t w = op.word;
        uint8_t* work[8] = {};
        unsigned works = 0;
        auto timed = [&](unsigned key, bool last) {
            clockOn(clocks(key));
            e.load(kR15, next(key));
            e.withImmediate(7, kR15, uint32_t(kKeys * sizeof(Pace)));
            toIf(HostEmitter::kBelow, c.chain_.unmetOffset);
            if (!last) work[works++] = e.jump();
        };
        const bool isSigned = xo9(w) != 11;
        if (c.faster_) {
            timed(0, true);
        } else if constexpr (k604) {
            e.load(kRax, this->gpr(rB(w)));
            e.shift(5, kRax, 17);
            uint8_t* const small = e.jumpIf(HostEmitter::kEqual);
            uint8_t* negative = nullptr;
            if (isSigned) {
                e.withImmediate(7, kRax, 0x7FFF);
                negative = e.jumpIf(HostEmitter::kEqual);
            }
            timed(4, false);
            HostEmitter::land(small, e.at);
            if (negative) HostEmitter::land(negative, e.at);
            timed(3, true);
        } else {
            e.load(kRax, this->gpr(rB(w)));
            if (isSigned) {
                e.move(kRcx, kRax);
                e.shift(7, kRcx, 31);
                e.registers(0x31, kRcx, kRax);
            }
            unsigned key = 2;
            for (const uint32_t below : {1u << 7, 1u << 15, 1u << 23, 1u << 31}) {
                if (isSigned && below >> 31) break;
                e.withImmediate(7, kRax, below);
                uint8_t* const larger = e.jumpIf(HostEmitter::kNotBelow);
                timed(key++, false);
                HostEmitter::land(larger, e.at);
            }
            timed(key, true);
        }
        for (unsigned i = 0; i < works; ++i) HostEmitter::land(work[i], e.at);
        multiply(op);
        go(false);
    }
    void multiply(const Op& op) {
        const uint32_t w = op.word;
        if (oe(w)) return this->callPure(op);
        e.load(kRax, this->gpr(rA(w)));
        if (xo9(w) == 235) {
            e.memory(0x0FAF, kRax, this->gpr(rB(w)));
        } else {
            if (xo9(w) == 11) {
                e.memory(0xF7, 4, this->gpr(rB(w)));  // mul
            } else {
                e.memory(0xF7, 5, this->gpr(rB(w)));  // imul
            }
            e.move(kRax, kRdx);
        }
        this->result(rD(w));
        this->record(w);
    }
    // the time base as word i ends
    void timeBase(uint32_t w, unsigned i) {
        e.memory(0x0FB7, kRax, pace(offsetof(Pace, clocks) + 2 * i));
        e.registers(0x01, kR12, kRax, 8);
        if (c.clocksPerTick_ > 1) {
            // over the clocks a tick: by its reciprocal, exact for any clock met
            e.set64(kRcx, ~uint64_t(0) / c.clocksPerTick_ + 1);
            e.registers(0xF7, 4, kRcx, 8);
        } else {
            e.move(kRdx, kRax, 8);
        }
        e.memory(0x03, kRdx, field(c.timeBaseOffset_), 8);
        if (sprField(w) != 268) {
            e.registers(0xC1, 5, kRdx, 8);
            e.byte(32);
        }
        e.store(kRdx, this->gpr(rD(w)));
        e.memory(0xFF, 0, field(c.idleChanges_));
        this->held = -1;
    }
};

// the ways in and out, and the routines a node's words call
template <class Model>
void Ppc60x<Model>::writeChain() {
    chain_ = {};
    if (!chainData_) chainData_.reset(new ChainData);
    if constexpr (kWays == 4) std::memcpy(chainData_->after.data(), kLruAfter.data(), sizeof kLruAfter);
    else if constexpr (kWays == 8) std::memcpy(chainData_->after.data(), kTreeAfter.data(), sizeof kTreeAfter);
    constexpr size_t kMost = 16384;
    uint8_t* const start = HostCode::room(kMost);
    if (!start || !shared_.word) return;
    ChainWriter w{{{{start}, *this}}};
    HostEmitter& e = w.e;
    auto begin = [&] {
        while (reinterpret_cast<uintptr_t>(e.at) & 15) e.byte(0xCC);
        return e.at;
    };
    // in: rbx the registers, rbp the shared data, r12 the clock, r13 the first clock no word may begin at,
    // r14 the words left, r15 the pace
    chain_.enter = reinterpret_cast<HostChain>(begin());
    e.byte(0x53);
    e.byte(0x55);
    e.byte(0x41), e.byte(0x54);
    e.byte(0x41), e.byte(0x55);
    e.byte(0x41), e.byte(0x56);
    e.byte(0x41), e.byte(0x57);
    e.byte(0x48), e.byte(0x83), e.byte(0xEC), e.byte(kChainFrame);
    e.memory(0x8D, kRbx, {HostEmitter::kArgument[0],
                          int32_t(reinterpret_cast<uint8_t*>(r_.data()) - reinterpret_cast<uint8_t*>(this))}, 8);
    e.move(kR15, HostEmitter::kArgument[1], 8);
    e.set64(kRbp, reinterpret_cast<uint64_t>(chainData_.get()));
    e.load(kR12, w.field(t_.clock), 8);
    e.load(kR13, w.field(chainLimit_), 8);
    e.load(kR14, w.field(chainBudget_));
    e.memory(0xFF, 4, ChainWriter::pace(offsetof(Pace, inLine)));  // jmp
    // out: ecx why
    const uint8_t* const out = begin();
    e.store(kR12, w.field(chainClock_), 8);
    e.store(kR14, w.field(chainBudget_));
    e.store(kR15, w.field(chainPace_), 8);
    e.move(kRax, kRcx);
    e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(kChainFrame);
    e.byte(0x41), e.byte(0x5F);
    e.byte(0x41), e.byte(0x5E);
    e.byte(0x41), e.byte(0x5D);
    e.byte(0x41), e.byte(0x5C);
    e.byte(0x5D);
    e.byte(0x5B);
    e.byte(0xC3);
    chain_.refused = begin();
    e.set(kRcx, kChainRefused);
    w.to(out);
    chain_.byRegister = begin();
    w.byRegister();
    e.set(kRcx, kChainAt);
    w.to(out);
    if constexpr (k604) {
        for (unsigned way = 0; way < 4; ++way) {
            chain_.guess[way >> 1][way & 1] = begin();
            w.guess604(way >> 1, way & 1);
        }
        chain_.key = begin();
        w.keyFromCall();
    } else if constexpr (k750) {
        for (unsigned way = 1; way < 8; ++way) {
            if (way == 2 || way == 3 || way == 4) continue;  // not taken, no target is asked
            chain_.guess[way >> 2][way & 3] = begin();
            w.guess750(way >> 2, way & 1, way & 2);
        }
    }
    chain_.any = begin();
    w.storeWord(chainKey_, kAnyKey);
    chain_.outcome = e.at;
    e.set(kRcx, kChainOutcome);
    w.to(out);
    chain_.unmetOffset = begin();  // r15 its offset
    e.registers(0x01, kRbp, kR15, 8);
    chain_.unmet = e.at;
    e.load(kRax, ChainWriter::pace(offsetof(Pace, from)));
    e.store(kRax, w.field(chainKey_));
    w.to(chain_.outcome);
    // from within a routine: eax the place that ended the run
    chain_.stopped = begin();
    e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(Writer::kRoutineFrame + 8);
    e.move(kRcx, kRax);
    w.to(out);
    w.chained = true;
    chainShared_ = shared_;
    struct Kind { unsigned bytes; bool store, isSigned; };
    for (const bool little : {false, true}) {
        for (const Kind k : {Kind{4, false, false}, {1, false, false}, {2, false, false}, {2, false, true},
                             {4, true, false}, {1, true, false}, {2, true, false}}) {
            chainShared_.access[little][hostAccessOf(k.bytes, k.store, k.isSigned)] = begin();
            w.writeAccess(k.bytes, k.store, k.isSigned, little);
        }
    }
    chainShared_.word = begin();
    w.callPlaced(&nodeWord<&placedWord>);
    e.byte(0xC3);
    chainShared_.timed = begin();
    w.callPlaced(&nodeWord<&placedTimed>);
    e.byte(0xC3);
    HostCode::written(start, size_t(e.at - start));
}

// block b from the state it now begins in, its course k just worked out or remembered
template <class Model>
uint32_t Ppc60x<Model>::makeNode(const Block& b, const Details& d, unsigned k, const Op* ops) {
    if (paceCount_ >= kPacesMost) nodesStale_ = true;
    if (nodesStale_ || !chain_.enter) return 0;
    const uint32_t held = heldAt();
    if (held == kHelds || nodesStale_) return 0;
    uint32_t& head = fetchCode_->nodes[(pc_ & kLineMask) / 4];
    const uint32_t stamp = fetchCode_->stamp;
    if (head >= nodes_.size() || nodes_[head].code != fetchCode_) head = 0;  // from before they were dropped
    uint32_t at = head;
    while (at && (nodes_[at].pc != pc_ || nodes_[at].stamp != stamp || nodes_[at].held != held)) at = nodes_[at].sibling;
    if (!at) {
        Node n;
        n.pc = pc_;
        n.stamp = stamp;
        n.held = held;
        n.code = fetchCode_;
        n.set = uint16_t(setOf(fetchCode_->physical));
        n.words = b.words;
        n.branch = b.branch;
        n.varies = b.varies;
        n.ops = &heldOps_[size_t(held) * kLineWords + (pc_ & kLineMask) / 4];
        if (!writeNode(n, b, ops)) return 0;
        n.sibling = head;
        at = head = uint32_t(nodes_.size());
        nodes_.push_back(n);
    }
    Node& n = nodes_[at];
    const Course& course = b.courses[k];
    const uint32_t index = paceCount_++;
    Pace& p = chainData_->paces[index] = Pace{};
    p.entry = n.entry;
    p.inLine = n.inLine;
    p.lastBegins = course.lastBegins;
    p.bodyEnds = course.bodyEnds;
    p.bodyAfter = course.after;
    p.node = at;
    p.clocks = d.clocks[k];
    p.from = b.from[k];
    p.sibling = n.paces;
    n.paces = index;
    const bool register_ = n.branch && opcode(n.ops[n.words - 1].word) == 19;
    for (unsigned key = 0; key < kKeys; ++key) p.out[key].next = register_ && (key & 1u) ? 0u : uint32_t(key * sizeof(Pace));
    paceAfters_.push_back(d.after[k]);
    keepSlot(n.pc, p.from, n.stamp, index);
    return index;
}

// a node's code, from what is the same in every state
template <class Model>
bool Ppc60x<Model>::writeNode(Node& n, const Block& b, const Op* ops) {
    constexpr size_t kMost = 160 * kLineWords + 2048;
    const uint64_t epoch = HostCode::epoch();
    uint8_t* const start = HostCode::room(kMost);
    if (!start || HostCode::epoch() != epoch) {
        lookAtCode();
        return false;
    }
    ChainWriter w{{{{start}, *this}}};
    w.chained = true;
    HostEmitter& e = w.e;
    n.entry = e.at;
    w.fetch(n);
    w.begins(n);
    w.fetched(n);
    const uint8_t* const words = e.at;
    e.store(kR12, w.field(blockClock_), 8);
    e.store(kR15, w.field(pace_), 8);
    const unsigned body = n.words - (n.branch || n.varies);
    for (unsigned i = 0; i < body; ++i) {
        if ((b.timed >> i & 1) && xo10(ops[i].word) == 371) w.timeBase(ops[i].word, i);
        else if (b.timed >> i & 1) w.callWord(chainShared_.timed, i);
        else w.word(ops[i], i);
    }
    if (n.branch) {
        w.branches(n, ops[body].word);
    } else if (n.varies) {
        w.multiplies(ops[body]);
    } else {
        w.outcome(0);
    }
    n.inLine = e.at;
    w.begins(n);
    w.to(words);
    w.writeCold();
    for (unsigned i = 0; i < w.slows; ++i) {
        auto& s = w.slow[i];
        HostEmitter::land(s.from, e.at);
        w.callWord(chainShared_.word, s.i);
        HostEmitter::land(e.jump(), s.back);
    }
    HostCode::written(start, size_t(e.at - start));
    return true;
}

// the running node ended a way its pace has not met: its clocks, and where to join what follows
template <class Model>
void Ppc60x<Model>::finishOutcome() {
    Pace& p = chainData_->paces[size_t(pace_ - chainData_->paces.data())];
    const Node& n = nodes_[p.node];
    const uint32_t key = chainKey_;
    t_.clock = blockClock_ + p.bodyEnds;
    pipe_ = p.bodyAfter;
    timingStale_ = true;
    chainSite_ = nullptr;
    chainClocks_ = p.bodyEnds;
    if (!n.branch && !n.varies) {
        pc_ = n.pc + 4 * n.words;
        chainSite_ = &p.out[0];
        return;
    }
    const unsigned body = n.words - 1;
    const uint32_t w = n.ops[body].word;
    pc_ = n.pc + 4 * body;
    bool byRegister = false;
    if (n.varies) {  // timed before it changes its operand
        timeOutcome(n.ops[body], w, key);
        word_ = w;
        n.ops[body].run(*this, w);
        pc_ += 4;
    } else {
        unsigned real = key;
        if (key == kAnyKey) {  // a branch to the word after it
            nextPc_ = pc_ + 4;
            real = faster_ ? 0u : branchKey(w, false);
        }
        timeOutcome(n.ops[body], w, real);
        const bool taken = (real & 1u) != 0;
        byRegister = opcode(w) == 19 && taken;
        if (key != kAnyKey && !byRegister) nextPc_ = taken ? n.target : pc_ + 4;
        pc_ = nextPc_;
        if (key == kAnyKey) return;
    }
    if (nodesStale_ || p.from < pipeBase_) return;
    chainClocks_ = uint32_t(t_.clock - blockClock_);
    if (byRegister) p.out[key] = {pipe_, chainClocks_};
    else chainSite_ = &p.out[key];
}

template <class Model>
void Ppc60x<Model>::timeOutcome(const Op& op, uint32_t w, unsigned key) {
    if (faster_) settle(t_.clock + 1);
    else timeWord(op, w, key);
}

// from a pace on, as far as the code goes by itself. false: not one word could run
template <class Model>
bool Ppc60x<Model>::runNodes(uint32_t first, uint64_t count, uint64_t untilCycles, bool& left) {
    const Pace& p = chainData_->paces[first];
    const Node& n = nodes_[p.node];
    if (const Held& h = chainData_->held[n.held]; h.translations != translations_ || h.tlbStamp != itlb_.stamps[h.tlbSet] ||
                                                  lineStamps_[n.set][h.way] != h.stamp)
        heldAt();
    // the way that led here goes straight on from now on, unless something came between
    if (n.pc == chainPc_ && p.from == chainPipe_) {
        const uint32_t at = uint32_t(first * sizeof(Pace));
        if (chainSite_) {
            const Node& from = nodes_[pace_->node];
            const bool sameLine = from.branch && (from.pc >> 5) == (n.pc >> 5);
            if (!sameLine || from.held == n.held) *chainSite_ = {at, chainClocks_};
        } else if (jumpWanted_) {
            chainData_->jumps[(n.pc >> 2 ^ jumpSlot(p.from)) & (kJumps - 1)] = Jump{n.pc, p.from, at};
        }
    }
    chainSite_ = nullptr;
    jumpWanted_ = false;
    uint64_t budget = std::min<uint64_t>(count - stepsThisRun_, 1u << 30);
    if (idleOn_) budget = std::min<uint64_t>(budget, idle_.countdown);
    chainMark_ = chainBudget_ = uint32_t(budget);
    chainLimit_ = std::min(untilCycles, decrementerClock_);
    pace_ = nullptr;
    const uint32_t why = chain_.enter(this, &p);
    fetchLine_ = nullptr;
    left = false;
    if (why < kChainAt) {
        left = endWord(blockPc_ + 4 * (why - 1));
        return true;
    }
    const uint32_t ran = chainMark_ - chainBudget_;
    instructions_ += ran;
    stepsThisRun_ += ran;
    timingStale_ = true;
    if (why == kChainOutcome) {
        finishOutcome();
    } else {
        t_.clock = chainClock_;
        if (why == kChainRefused) {
            pc_ = nodes_[chainPace_->node].pc;
            pipe_ = chainPace_->from;
            if (pace_) {  // the way there, in case other code is in its place now
                const uint32_t at = uint32_t(reinterpret_cast<const uint8_t*>(chainPace_) - reinterpret_cast<const uint8_t*>(chainData_->paces.data()));
                Pace& from = chainData_->paces[size_t(pace_ - chainData_->paces.data())];
                const Node& f = nodes_[from.node];
                if (!(f.branch && opcode(f.ops[f.words - 1].word) == 19))
                    for (typename Pace::Out& o : from.out)
                        if (o.next == at) chainSite_ = &o, chainClocks_ = o.clocks;
            }
        }
    }
    jumpWanted_ = !chainSite_;
    chainPc_ = pc_;
    chainPipe_ = pipe_;
    if (!ran) return false;
    stepClock_ = blockClock_ + pace_->lastBegins;
    return true;
}

}  // namespace happymac
