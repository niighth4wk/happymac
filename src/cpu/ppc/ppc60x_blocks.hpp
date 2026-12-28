// ppc60x_blocks.hpp - words of one cache block run together, their timing remembered
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD), ch. 3 (the caches),
// 4 (exceptions), 6 (timing)

// the pipeline's state, taken relative to its clock, is one of a few thousand: from the
// same state the same words always take the same clocks and leave the same state. each
// run of words keeps the last few states it began in and what came of them; anything
// that leaves a run early first puts the clocks and counts where step() would have them

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>
#include <cstring>

#include "ppc60x_chain.hpp"
#include "ppc60x_internal.hpp"
#include "ppc60x_translate.hpp"

namespace happymac {

using namespace ppc;

namespace {
constexpr size_t kPipeSlots = 262144, kPipesMost = 131072;
constexpr size_t kSettledSlots = 4096;
constexpr unsigned kMoveBits = 16;
constexpr size_t kMoves = size_t(1) << kMoveBits;
constexpr unsigned kShelfBits = 16;
}  // namespace

// --- the pipeline's states ---

template <class Model>
uint32_t Ppc60x<Model>::pipeId() {
    if (pipeSlots_.empty()) pipeSlots_.assign(kPipeSlots, 0);
    const Pipe p = pipeOf(t_);
    uint64_t words[sizeof p.v / 8];
    std::memcpy(words, p.v.data(), sizeof words);
    uint64_t h = 0;
    for (uint64_t w : words) h = (h ^ w) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
    for (size_t slot = h & (kPipeSlots - 1);; slot = (slot + 1) & (kPipeSlots - 1)) {
        uint32_t& s = pipeSlots_[slot];
        if (!s) {
            pipes_.push_back(p);
            s = uint32_t(pipes_.size());
            return pipeBase_ + s - 1;
        }
        if (!std::memcmp(&pipes_[s - 1], &p, sizeof p)) return pipeBase_ + s - 1;
    }
}

template <class Model>
void Ppc60x<Model>::findPipe() {
    if (pipeKnown_) return;
    pipe_ = pipeId();
    pipeKnown_ = true;
}

// every kept state dropped: none of their numbers is used again
template <class Model>
void Ppc60x<Model>::forgetPipes() {
    loadTiming();
    pipeBase_ += uint32_t(pipes_.size());
    pipes_.clear();
    std::fill(pipeSlots_.begin(), pipeSlots_.end(), 0u);
    pipeKnown_ = false;
    nodesStale_ = true;
}

// settle() by the state's number, each distance worked out once
template <class Model>
void Ppc60x<Model>::settle(uint64_t at) {
    const uint64_t by = at > t_.clock ? at - t_.clock : 0;
    if (!pipeKnown_) {
        settleTiming(at);
        return;
    }
    if (settled_.empty()) settled_.resize(kSettledSlots);
    Settled& s = settled_[(pipe_ * 0x9E3779B1u ^ uint32_t(by) * 0x85EBCA6Bu) >> 20];
    if (s.from != pipe_ || s.by != by) {
        if (pipes_.size() > kPipesMost) {
            forgetPipes();
            findPipe();
        }
        loadTiming();
        const uint32_t from = pipe_;
        settleTiming(at);
        s = Settled{from, pipeId(), by};
    } else {
        t_.clock += by;
        timingStale_ = true;
    }
    pipe_ = s.to;
}

template <class Model>
uint32_t Ppc60x<Model>::kindOf(const Op& op) {
    // a branch has no flags; its time goes by its form and which way the fetcher guesses it (timeBranch)
    uint8_t flags = op.flags;
    if (op.unit == Unit::Branch) flags = uint8_t(opcode(op.word) << 1 | (opcode(op.word) == 16 && ((op.word >> 15 ^ op.word >> 21) & 1u)));
    const std::array<uint8_t, 11> how = {uint8_t(op.unit), op.latency, op.throughput, flags, op.from[0], op.from[1],
                                         op.from[2], op.from[3], op.to[0], op.to[1], op.to[2]};
    return kinds_.try_emplace(how, uint32_t(kinds_.size() + 1)).first->second;
}

// one word's timing, from the last time a word of its kind met this state
// key: a multiply's clocks, a string's bytes, or a branch's branchKey
template <class Model>
void Ppc60x<Model>::timeWord(const Op& op, uint32_t w, unsigned key) {
    if (pipes_.size() > kPipesMost) forgetPipes();
    findPipe();
    if (moves_.empty()) moves_.resize(kMoves);
    Move& m = moves_[((pipe_ * 0x9E3779B1u) ^ ((op.kind << 8 | key) * 0x85EBCA6Bu)) >> (32 - kMoveBits)];
    if (m.from != pipe_ || m.kind != op.kind || m.key != key || monitored_) {
        loadTiming();
        const uint64_t clock = t_.clock;
        if (op.unit == Unit::Branch) timeBranch(op, w, key);
        else timeOp(op, w);
        m = Move{pipe_, op.kind, pipeId(), uint16_t(key), uint16_t(t_.clock - clock)};
    } else {
        t_.clock += m.clocks;
        timingStale_ = true;
    }
    pipe_ = m.to;
}

// --- the words of a cache block ---

// this block's decoded words, checked against its bytes when it was filled since
// the host fetches what the word after pc will want while the board works
template <class Model>
void Ppc60x<Model>::expectCode(const Code& code) const {
    const uint32_t at = code.nodes[((pc_ & kLineMask) / 4 + 1) & (kLineWords - 1)];
    if (at < nodes_.size()) __builtin_prefetch(&nodes_[at]);
}

template <class Model>
void Ppc60x<Model>::holdLine(const Line& line, uint32_t physical, unsigned set, unsigned way) {
    if (codes_.empty()) codes_.resize(kCodes), codeTags_.assign(kCodes, 2);  // no block's
    const uint32_t base = (physical & ~kLineMask) | uint32_t(littleEndian());
    // four places for each: an idle loop's blocks do not push each other out
    const size_t places = codePlaces(base);
    unsigned place = 0;
    while (place < kCodeWays && codeTags_[places + place] != base) ++place;
    if (place == kCodeWays) place = codeVictim_++ & (kCodeWays - 1);
    Code& code = codes_[places + place];
    uint32_t& stamp = lineStamps_[set][way];
    if (code.physical != base || stamp != code.stamp) {
        if (code.physical != base || std::memcmp(code.bytes.data(), line.data.data(), kLineBytes)) {
            code.physical = codeTags_[places + place] = base;
            code.nodes.fill(0);
            code.bytes = line.data;
            code.stamp = ++stamps_;
            for (Op& op : code.ops) op.run = nullptr;
            for (uint32_t& b : code.blocks) {
                if (b) freeBlocks_.push_back(b);
                b = 0;
            }
        }
        stamp = code.stamp;
    }
    fetchLine_ = line.data.data();
    fetchLineAt_ = pc_ & ~kLineMask;
    fetchCode_ = &code;
    expectCode(code);
}

template <class Model>
const typename Ppc60x<Model>::Op& Ppc60x<Model>::opAt(Code& code, unsigned i) {
    Op& op = code.ops[i];
    if (!op.run) {
        op = opFor(code.word(i));
    }
    return op;
}

// the fetch of a new cache block where it can raise nothing and needs no bus
template <class Model>
bool Ppc60x<Model>::fetchHeld() {
    if (fetchLine_ && (pc_ & ~kLineMask) == fetchLineAt_) return true;
    Fetched& f = fetched_[(pc_ >> 5) & (kFetched - 1)];
    if (f.block == pc_ >> 5 && f.translations == translations_ && f.tlbStamp == itlb_.stamps[f.tlbSet] &&
        lineStamps_[f.set][f.way] == f.stamp && f.code->stamp == f.stamp) {
        if (f.tlbSet != kNoSet) itlb_.oldest[f.tlbSet] = f.tlbValue;
        icache_.use(f.set, f.way);
        fetchLine_ = f.line->data.data();
        fetchLineAt_ = pc_ & ~kLineMask;
        fetchCode_ = f.code;
        return true;
    }
    if (!(hid0_ & kIce)) return false;
    uint32_t physical = pc_;
    const bool translated = (msr_ & msr60x::kIR) != 0;
    if (translated) {
        if ((!fetchPageValid_ || (pc_ >> kPageShift) != fetchPage_) && !recallFetchPage()) return false;
        if (fetchWimg_ & kI) return false;
        physical = fetchPhysical_ | (pc_ & kPageOffset);
    }
    unsigned way = 0;
    Line* line = icache_.find(physical, way);
    if (!line) return false;
    const unsigned set = (physical >> 5) & (kSets - 1);
    if (translated && fetchPaged_) itlb_.oldest[fetchSet_] = uint8_t(fetchWay_ ^ 1u);
    icache_.use(set, way);
    holdLine(*line, physical, set, way);
    const uint8_t from = translated && fetchPaged_ ? fetchSet_ : kNoSet;
    f = Fetched{pc_ >> 5, translations_, line, fetchCode_, fetchCode_->stamp, itlb_.stamps[from], uint8_t(set),
                uint8_t(way), from, uint8_t(fetchWay_ ^ 1u)};
    return true;
}

// how a word may run in a block
template <class Model>
typename Ppc60x<Model>::Place Ppc60x<Model>::placeOf(const Op& op, uint32_t w) {
    // an illegal word, or one whose time depends on an operand
    if (op.word != w || !op.latency) return Place::Alone;
    if (op.flags & kMultiply) return Place::Varies;
    if (op.unit == Unit::Branch) return Place::Last;
    const unsigned major = opcode(w), xo = xo10(w);
    if (major == 17) return Place::Alone;                             // sc
    if (major == 19 && xo == 50) return Place::Jump;                  // rfi
    if (major == 19 && xo == 150) return Place::Last;                 // isync
    if (major != 31) return Place::Within;
    switch (xo) {
    case 146: return Place::Mode;                                     // mtmsr
    case 371: return Place::Timed;                                    // mftb
    case 982: return Place::Last;                                     // icbi
    case 210: case 242: case 306: case 978: case 1010: return Place::Last;  // mtsr, tlbie, tlbld: translation
    case 339: case 467: {
        const unsigned n = sprField(w);
        if (n == kSprDec && xo == 339) return Place::Timed;
        if (n == kSprDec || n == kSprTbl || n == kSprTbu || n == kSprHid0 || n == kSprIabr) return Place::Alone;
        // the 604's counters count whole instructions; its data breakpoint changes the path of an access
        if (kSearches && ((n >= kSprMmcr0 && n <= kSprSda) || n == kSprDabr)) return Place::Alone;
        if (k750 && n >= kSprL2cr) return Place::Alone;
        return n >= kSprIbat0u && n < kSprDbat0u + 8 ? Place::Last : Place::Within;
    }
    default: return Place::Within;
    }
}

template <class Model>
uint32_t Ppc60x<Model>::makeBlock(Code& code, unsigned first) {
    if (blocks_.empty()) blocks_.resize(1), details_.resize(1);
    uint32_t n = uint32_t(blocks_.size());
    if (freeBlocks_.empty()) {
        blocks_.emplace_back();
        details_.emplace_back();
    } else {
        n = freeBlocks_.back();
        freeBlocks_.pop_back();
        blocks_[n] = Block{};
    }
    Block& b = blocks_[n];
    details_[n].serial = ++serials_;
    code.blocks[first] = n;
    for (unsigned i = first; i < kLineWords; ++i) {
        const Op& op = opAt(code, i);
        const Place place = placeOf(op, code.word(i));
        if (place == Place::Alone) break;
        ++b.words;
        b.last = op.word;
        b.branch = op.unit == Unit::Branch;
        b.varies = place == Place::Varies;
        b.jumps = place == Place::Jump;
        b.modal = b.jumps || place == Place::Mode;
        if (place == Place::Timed) b.timed |= uint8_t(1u << (b.words - 1));
        else if (place != Place::Within) break;
    }
    return n;
}

template <class Model>
size_t Ppc60x<Model>::shelfAt(uint32_t serial, uint32_t from) {
    return (serial * 0x9E3779B1u ^ from * 0x85EBCA6Bu) * 0xC2B2AE35u >> (32 - kShelfBits);
}

// what the words take from this state: off the shelf, or worked out by the timing model itself
template <class Model>
unsigned Ppc60x<Model>::makeCourse(Block& b, Details& d, const Op* ops) {
    if (pipes_.size() > kPipesMost - 64) {  // room for this run's, so none is forgotten in it
        forgetPipes();
        findPipe();
    }
    const unsigned k = b.oldest;
    b.oldest = uint8_t((k + 1) % kCourses);
    Course& c = b.courses[k];
    if (shelf_.empty()) shelf_.resize(size_t(1) << kShelfBits);
    if (b.from[k] >= pipeBase_) {
        Shelved& s = shelf_[shelfAt(d.serial, b.from[k])];
        s.course = c;
        s.serial = d.serial;
        s.from = b.from[k];
        s.clocks = d.clocks[k];
        s.after = d.after[k];
    }
    const uint32_t from = b.from[k] = pipe_;
    if (const Shelved& s = shelf_[shelfAt(d.serial, from)]; s.serial == d.serial && s.from == from) {
        c = s.course;
        d.clocks[k] = s.clocks;
        d.after[k] = s.after;
        return k;
    }
    c = Course{};
    const uint64_t clock = t_.clock;
    const unsigned body = b.words - (b.branch || b.varies);
    for (unsigned i = 0; i < body; ++i) {
        if (faster_) settle(t_.clock + 1);
        else timeWord(ops[i], ops[i].word, 0);
        d.clocks[k][i] = uint16_t(t_.clock - clock);
        d.after[k][i] = pipe_;
    }
    c.lastBegins = b.words > 1 ? d.clocks[k][b.words - 2] : uint16_t(0);
    c.bodyEnds = body ? d.clocks[k][body - 1] : uint16_t(0);
    c.after = pipe_;
    t_.clock = clock;
    pipe_ = from;
    timingStale_ = true;
    return k;
}

// the word now running is the one at pc: its clocks and counts as step() would have them
template <class Model>
void Ppc60x<Model>::leaveBlock() {
    inBlock_ = false;
    const unsigned i = (pc_ - blockPc_) / 4;
    const uint16_t* const clocks = runClocks_;
    stepClock_ = i ? blockClock_ + clocks[i - 1] : blockClock_;
    t_.clock = blockClock_ + clocks[i];
    pipe_ = runAfter_[i];
    timingStale_ = true;
    instructions_ += i + 1;
    stepsThisRun_ += i;  // the word itself is counted as it ends
}

template <class Model>
typename Ppc60x<Model>::Ran Ppc60x<Model>::runBlock(uint64_t count, uint64_t untilCycles) {
    // step() would do something else first, or after each word
    if (msr_ & (msr60x::kSE | msr60x::kBE)) return Ran::None;
    if ((msr_ & msr60x::kEE) && (externalInterrupt_ || decrementerRequest_)) return Ran::None;
    const bool codeRuns = codeOn_ && !accessesWatched_, chains = codeRuns && nodesOn_ && chain_.enter;
    // block after block: what was asked above, only a block that says so can change
    Course* went = nullptr;  // the block before's, which keeps its next
    unsigned guess = 0;      // and that one's course
    for (;;) {
        const uint64_t clock = t_.clock;
        if (clock >= decrementerClock_ || !fetchHeld()) return Ran::None;
        const bool chained = chains && (!idleOn_ || idle_.phase == IdlePhase::Waiting || idle_.stride > 1);
        if (chained) {
            if (nodesStale_) dropNodes();
            findPipe();
            if (const uint32_t at = nodeHere()) {
                const uint64_t before = stepsThisRun_;
                bool leaves = false;
                if (runNodes(at, count, untilCycles, leaves)) {
                    if (k750 && l2Wait_) waitForL2();
                    const bool ended = boardTouched_ || t_.clock >= untilCycles;
                    if (idleOn_) {
                        const unsigned ran = unsigned(stepsThisRun_ - before);
                        // a loop that reaches the board each time round is looked at too
                        idle_.countdown = ended ? std::max(1u, idle_.countdown - std::min(idle_.countdown, ran)) : idle_.countdown - ran;
                    }
                    if (ended) return Ran::Ended;
                    if (idleOn_) {
                        if (idle_.countdown == 0) idleLook(count, untilCycles);
                    }
                    if (leaves || stepsThisRun_ >= count) return Ran::Words;
                    went = nullptr;
                    guess = 0;
                    continue;
                }
                if (!fetchHeld()) return Ran::None;
            }
        }
        Code& code = *fetchCode_;
        const unsigned first = (pc_ & kLineMask) / 4;
        uint32_t n = code.blocks[first];
        if (n) {
            if (went && went->next != n) went->next = n;
        } else {
            n = makeBlock(code, first);
            went = nullptr;  // the blocks may have moved
        }
        Block& b = blocks_[n];
        if (!b.words) return Ran::None;
        unsigned words = unsigned(std::min<uint64_t>(b.words, count - stepsThisRun_));
        // the idle detector acts only at its heads: no run goes past one
        bool look = false;
        if (idleOn_) {
            if (idle_.phase != IdlePhase::Waiting && idle_.stride == 1) {
                look = true;
                auto stopAt = [&](uint32_t at) {
                    const uint32_t head = (at - pc_) / 4;
                    if (head && head < words) words = head;
                };
                stopAt(idle_.pass().head);
                if (!idle_.pass().proven && idle_.kept().proven) stopAt(idle_.kept().head);
            } else {
                words = std::min(words, idle_.countdown);
            }
        }
        findPipe();
        unsigned k = guess;
        if (b.from[k] != pipe_) {
            k = 0;
            while (k < kCourses && b.from[k] != pipe_) ++k;
            if (k == kCourses) k = makeCourse(b, details_[n], &code.ops[first]);
            if (went) went->nextCourse = k;
        }
        // met often enough in this state: code that goes on by itself
        if (chained && words == b.words && !b.modal && b.code) {
            uint8_t& heat = nodeHeat_[nodeSlot(pc_, pipe_, fetchCode_->stamp)];
            if (heat < kNodeHeat) {
                ++heat;
            } else if (clock + b.courses[k].lastBegins < std::min(untilCycles, decrementerClock_) &&
                       makeNode(b, details_[n], k, &code.ops[first])) {
                went = nullptr;
                guess = 0;
                continue;
            }
        }
        Course& c = b.courses[k];
        // the host fetches the next one's record while this one runs
        went = &c;
        guess = c.nextCourse;
        const Block& ahead = blocks_[c.next];
        __builtin_prefetch(&ahead);
        __builtin_prefetch(&ahead.courses[guess]);
        // no word begins at or after the batch's end or the decrementer's request
        const uint64_t limit = std::min(untilCycles, decrementerClock_);
        const uint32_t start = pc_;
        const uint64_t stepsBefore = stepsThisRun_;
        blockClock_ = clock;
        blockPc_ = start;
        runOps_ = &code.ops[first];
        runClocks_ = details_[n].clocks[k].data();
        runAfter_ = details_[n].after[k].data();
        bool left = false;
        if (words == b.words && clock + c.lastBegins < limit && codeRuns &&
            (b.code || (++b.heat >= kHot && translate(b, &code.ops[first])))) {
            // the whole block as host code, its branch too
            inBlock_ = true;
            if (const uint32_t stop = b.code(this)) {
                left = endWord(start + 4 * (stop - 1));
            } else {
                inBlock_ = false;
                stepClock_ = clock + c.lastBegins;
                t_.clock = clock + c.bodyEnds;
                pipe_ = c.after;
                timingStale_ = true;
                pc_ = start + 4 * (words - (b.branch || b.varies));
                if (b.branch) takeBranch(c, code.ops[first + words - 1], b.last);
                else if (b.varies) takeMultiply(c, code.ops[first + words - 1]);
                else if (b.jumps) pc_ = nextPc_;
                instructions_ += words;
                stepsThisRun_ += words;
            }
        } else {
            const Details& d = details_[n];
            const Op* const ops = &code.ops[first];
            while (words > 1 && clock + d.clocks[k][words - 2] >= limit) --words;
            const bool whole = words == b.words, branch = b.branch && whole;
            const bool varies = b.varies && whole;
            const unsigned body = words - (branch || varies);
            inBlock_ = body != 0;
            unsigned i = 0;
            uint32_t stop = 0;
            for (; i < body && !stop; ++i)
                stop = (b.timed >> i & 1) ? codeTimed(this, ops[i].word, i, ops[i].run) : codeWord(this, ops[i].word, i, ops[i].run);
            if (stop) {
                left = endWord(start + 4 * (stop - 1));
            } else {
                inBlock_ = false;
                stepClock_ = words > 1 ? clock + d.clocks[k][words - 2] : clock;
                if (body) {
                    t_.clock = clock + d.clocks[k][body - 1];
                    pipe_ = d.after[k][body - 1];
                    timingStale_ = true;
                }
                pc_ = start + 4 * body;
                if (branch) {
                    word_ = ops[body].word;
                    nextPc_ = pc_ + 4;
                    ops[body].run(*this, word_);
                    takeBranch(c, ops[body], word_);
                } else if (varies) {
                    takeMultiply(c, ops[body]);
                } else if (b.jumps && whole) {
                    pc_ = nextPc_;
                }
                instructions_ += words;
                stepsThisRun_ += words;
            }
        }
        // mtmsr or rfi may have let something in; the trace of an mtmsr is its own (603UM 4.5.11)
        if (b.modal) {
            if (!left && words == b.words && !b.jumps && (msr_ & msr60x::kSE))
                enter(Ppc60xVector::Trace, pc_, k604 ? traceBits(b.last, false) : 0u);
            left = true;
        }
        if (k750 && l2Wait_) waitForL2();
        if (boardTouched_ || t_.clock >= untilCycles) return Ran::Ended;
        if (idleOn_) {
            const unsigned ran = unsigned(stepsThisRun_ - stepsBefore);
            if (look) idle_.stride = ran;
            else idle_.countdown -= ran;
            if (look || idle_.countdown == 0) idleLook(count, untilCycles);
        }
        if (left || stepsThisRun_ >= count) return Ran::Words;
    }
}

// the word at pc ended the run: true once an exception has set pc
template <class Model>
bool Ppc60x<Model>::endWord(uint32_t pc) {
    ++stepsThisRun_;
    if (left_) {
        left_ = false;
        return true;
    }
    if (inBlock_) leaveBlock();
    if (floatEnabled_) {
        const uint32_t bits = floatEnabled_;
        floatEnabled_ = 0;
        enter(Ppc60xVector::Program, (bits & kNextAddress) ? nextPc_ : pc, bits);
        return true;
    }
    pc_ = nextPc_;
    return false;
}

// the branch at pc has set the next address: its time, which depends on the way it went
template <class Model>
void Ppc60x<Model>::takeBranch(Course& c, const Op& op, uint32_t w) {
    const bool taken = nextPc_ != pc_ + 4;
    takeOutcome(c, op, w, faster_ ? unsigned(taken) : branchKey(w, taken));
    pc_ = nextPc_;
}

// the multiply at pc: timed first, for it may change its own operand
template <class Model>
void Ppc60x<Model>::takeMultiply(Course& c, const Op& op) {
    takeOutcome(c, op, op.word, faster_ ? 0u : multiplyClocks(op.word));
    word_ = op.word;
    nextPc_ = pc_ + 4;
    op.run(*this, op.word);
    pc_ = nextPc_;
}

// the last word's time, one of a few
template <class Model>
void Ppc60x<Model>::takeOutcome(Course& c, const Op& op, uint32_t w, unsigned key) {
    unsigned i = 0;
    while (i < Course::kOutcomes && !(c.branchKeys[i] == key && c.branchAfter[i])) ++i;
    if (i == Course::kOutcomes) {
        i = c.oldestOutcome;
        c.oldestOutcome = uint8_t((i + 1) % Course::kOutcomes);
        if (faster_) settle(t_.clock + 1);
        else timeWord(op, w, key);
        c.branchKeys[i] = uint8_t(key);
        c.branchAfter[i] = pipe_;
        c.branchClocks[i] = uint16_t(t_.clock - blockClock_);
    }
    pipe_ = c.branchAfter[i];
    t_.clock = blockClock_ + c.branchClocks[i];
    timingStale_ = true;
}

}  // namespace happymac
