// ppc601_blocks.cpp - the exact 601's blocks: words run together, their timing looked up
// references: PowerPC 601 RISC Microprocessor User's Manual (MPC601UM/AD), ch. 4 and 7

// taken relative to its clock the pipeline is in one of some thousands of states: each has a
// number, and what a word, or a whole block of them, does to a state is worked out once by the
// timing model itself. a block is words of one cache sector, up to a branch

#include "happymac/cpu/ppc/ppc601.hpp"

#include <algorithm>
#include <cstring>

#include "ppc601_internal.hpp"

namespace happymac {

using namespace ppc;

namespace {
constexpr size_t kPipeSlots = 65536, kPipesMost = 40000;
constexpr unsigned kMoveBits = 16;
constexpr size_t kSettledSlots = 4096;
constexpr uint32_t kSectorMask = Ppc601::kCacheSectorBytes - 1;
constexpr unsigned kLrSlot = 35, kCtrSlot = 36;  // among timing's gprs
constexpr unsigned kReadFields = 8;              // the cr fields; the ninth is never read
}  // namespace

// --- the pipeline's state, by number ---

// every clock taken from timing_'s own; one too old to delay anything is the oldest that could not
Ppc601::Pipe Ppc601::pipeOf(const Timing& t) {
    Pipe p;
    unsigned n = 0;
    const uint64_t ie = std::max(t.ie, t.next);                                // no word executes sooner
    const uint64_t be = std::max(t.next ? t.next - 1 : 0, t.lastBe + 1);  // nor a branch
    auto put = [&](uint64_t c) { p.v[n++] = int16_t(int64_t(c - t.clock)); };
    auto late = [&](uint64_t c, uint64_t low) { put(std::max(c, low)); };
    put(ie);
    late(t.next, std::min(ie, be + 1));
    put(be - 1);
    late(t.iwa, ie);
    late(t.fpu, ie);
    late(t.fpscr, ie);
    late(t.unresolved, be);
    for (uint64_t c : {t.id1, t.id2, t.id3}) late(c, be);
    for (unsigned i = 0; i < t.fpDone.size(); ++i) late(t.fpDone[(t.fpNext + i) % t.fpDone.size()], ie);
    for (unsigned r = 0; r < 32; ++r) late(t.gpr[r], ie);
    late(t.gpr[34], ie);
    late(t.gpr[kLrSlot], std::min(ie, be));
    late(t.gpr[kCtrSlot], std::min(ie, be));
    for (uint64_t c : t.fpr) late(c, ie);
    for (unsigned f = 0; f < kReadFields; ++f) late(t.crForBranch[f], be);
    for (unsigned f = 0; f < kReadFields; ++f) late(t.crForIu[f], ie);
    p.v[n++] = t.slow;
    return p;
}

// timing_ from the state's number
void Ppc601::loadTiming() {
    if (!timingStale_) return;
    timingStale_ = false;
    const Pipe& p = pipes_[pipe_ - pipeBase_];
    Timing& t = timing_;
    unsigned n = 0;
    auto next = [&] { return t.clock + uint64_t(int64_t(p.v[n++])); };
    t.ie = next();
    t.next = next();
    t.lastBe = next();
    t.iwa = next();
    t.fpu = next();
    t.fpscr = next();
    t.unresolved = next();
    t.id1 = next();
    t.id2 = next();
    t.id3 = next();
    for (uint64_t& c : t.fpDone) c = next();
    t.fpNext = 0;
    for (unsigned r = 0; r < 32; ++r) t.gpr[r] = next();
    t.gpr[32] = 0;  // always ready
    t.gpr[34] = next();
    t.gpr[kLrSlot] = next();
    t.gpr[kCtrSlot] = next();
    for (uint64_t& c : t.fpr) c = next();
    for (unsigned f = 0; f < kReadFields; ++f) t.crForBranch[f] = next();
    for (unsigned f = 0; f < kReadFields; ++f) t.crForIu[f] = next();
    t.slow = p.v[n++] != 0;
}

uint32_t Ppc601::pipeId() {
    if (pipeSlots_.empty()) pipeSlots_.assign(kPipeSlots, 0);
    const Pipe p = pipeOf(timing_);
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

void Ppc601::findPipe() {
    if (pipeKnown_) return;
    if (pipes_.size() > kPipesMost) forgetPipes();
    pipe_ = pipeId();
    pipeKnown_ = true;
}

// timing_ is about to be changed in place
void Ppc601::openTiming() {
    loadTiming();
    pipeKnown_ = false;
}

// every kept state dropped: none of their numbers is used again
void Ppc601::forgetPipes() {
    openTiming();
    pipeBase_ += uint32_t(pipes_.size());
    pipes_.clear();
    std::fill(pipeSlots_.begin(), pipeSlots_.end(), 0u);
}

// the board held the processor for its bus tenures
void Ppc601::stall(uint64_t clocks) {
    if (faster_ || !pipeKnown_) {
        openTiming();
        stallTiming(clocks);
        return;
    }
    if (settled_.empty()) settled_.resize(kSettledSlots);
    Settled& s = settled_[(pipe_ * 0x9E3779B1u ^ uint32_t(clocks) * 0x85EBCA6Bu) >> 20];
    if (s.from != pipe_ || s.by != clocks) {
        if (pipes_.size() > kPipesMost) forgetPipes(), findPipe();
        const uint32_t from = pipe_;
        loadTiming();
        stallTiming(clocks);
        s = Settled{from, pipeId(), clocks};
    } else {
        timing_.clock += clocks;
        timingStale_ = true;
    }
    pipe_ = s.to;
}

// a word's time, from the last time a word of its kind met this state
void Ppc601::timeWord(const TimingOp& op, unsigned key) {
    findPipe();
    if (pipes_.size() > kPipesMost) forgetPipes(), findPipe();
    if (moves_.empty()) moves_.resize(size_t(1) << kMoveBits);
    Move& m = moves_[((pipe_ * 0x9E3779B1u) ^ ((op.kind << 8 | key) * 0x85EBCA6Bu)) >> (32 - kMoveBits)];
    if (m.from != pipe_ || m.kind != op.kind || m.key != key) {
        loadTiming();
        const uint32_t from = pipe_;
        const uint64_t clock = timing_.clock;
        timing_.kind = Timing::Kind::Other;
        timeKey_ = key;
        timeInstruction(op);
        if (op.isBranch()) timeBranch(key != 0);
        timing_.slow = timing_.kind == Timing::Kind::SlowMtspr;
        m = Move{from, op.kind, pipeId(), uint16_t(key), uint16_t(timing_.clock - clock), timing_.kind};
    } else {
        timing_.clock += m.clocks;
        timing_.kind = m.after;
        timingStale_ = true;
    }
    pipe_ = m.to;
}

// words alike in all the timing model reads of them have one kind
void Ppc601::decode(TimingOp& op, uint32_t w) {
    if (decodes_.empty()) decodes_.resize(kDecodes);
    TimingOp& known = decodes_[(w * 0x9E3779B1u) >> 20];
    if (known.word == w && known.kind) {
        op = known;
        return;
    }
    op = describeTiming(w);
    std::array<uint8_t, 16> how{op.form};
    if (op.form == 0) {
        std::memcpy(&how[1], &w, 4);
    } else {
        how = {op.form, op.cycles, op.iwa, op.use, op.s1, op.s2, op.s3, op.dst, op.update, op.xer, op.field, op.flags,
               uint8_t(op.bytes != 0)};
    }
    op.kind = kinds_.try_emplace(how, uint32_t(kinds_.size() + 1)).first->second;
    op.place = placeOf(op, w);
    known = op;
}

// --- the words of a sector ---

// how a word may run in a block
Ppc601::Place Ppc601::placeOf(const TimingOp& op, uint32_t w) {
    if (op.isBranch()) return Place::Last;
    const unsigned major = opcode(w), x = xo10(w);
    if (major >= 32 && major <= 47) return Place::Memory;
    if (major >= 48 && major <= 55) return Place::FloatMemory;
    if (major == 59 || major == 63) return Place::Float;
    if (major == 19) return x == 50 ? Place::Alone : Place::Within;  // rfi
    if (major == 3 || major == 17 || major < 3 || (major > 3 && major < 7) || major == 30 || major > 55) return Place::Alone;
    if (major != 31) return Place::Within;
    switch (x) {
    case 4: case 146: case 210: case 242: case 306:     // tw mtmsr mtsr mtsrin tlbie
    case 533: case 597: case 661: case 725: case 277:  // the strings
    case 310: case 438: case 983:                      // external control, stfiwx
        return Place::Alone;
    case 467:
        switch (sprField(w)) {
        case kSprMq: case kSprXer: case kSprLr: case kSprCtr: case kSprDsisr: case kSprDar: case kSprSrr0: case kSprSrr1:
        case kSprSprg0: case kSprSprg0 + 1: case kSprSprg0 + 2: case kSprSprg0 + 3:
            return Place::Within;
        default: return Place::Alone;  // translation, the debug modes, time
        }
    case 339: return Place::Memory;  // the rtc and the dec are the board's
    case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375: case 534: case 790: case 151: case 183:
    case 215: case 247: case 407: case 439: case 662: case 918: case 20: case 150:  // loads and stores
    case 54: case 86: case 246: case 278: case 470: case 1014:                      // cache control
        return Place::Memory;
    case 598: case 854: return Place::Memory;  // sync, eieio: address-only transfers
    case 535: case 567: case 599: case 631: case 663: case 695: case 727: case 759: return Place::FloatMemory;
    default: break;
    }
    switch (x & 0x1FF) {
    case 75: case 11: return oe(w) ? Place::Alone : Place::Keyed;  // multiplies
    case 235: case 107: return Place::Keyed;
    default: return Place::Within;
    }
}

// the sector pc is in, held and decoded; false where the fetch does more than read it
bool Ppc601::findSector() {
    if ((!fetchPageValid_ || (pc_ >> 12) != fetchPage_) && !fetchPageQuiet(pc_)) return false;
    if (fetchPageWim_ & kWimI) return false;
    const uint32_t physical = fetchPagePhysical_ | (pc_ & 0xFFFu), base = physical & ~kSectorMask;
    const unsigned set = (physical >> 6) & (kCacheSets - 1), sector = (physical >> 5) & 1u;
    DecodedSector& d = decoded_[(physical >> 5) & (kDecodedSectors - 1)];
    unsigned line = d.line;
    if (uint32_t& held = sectorStamps_[2 * line + sector]; d.base == base && held && held == d.stamp) {
        // these very words, in a line not refilled since
        const unsigned way = line % kCacheWays;
        blockSector_ = &d;
        blockStamp_ = &held;
        blockLru_ = &lru_[set][0];
        blockSet_ = set;
        blockWay_ = uint8_t(way);
        if (lru_[set][0] != way) touchLine(set, way);
        return true;
    }
    if (d.base != base || cache_[line].tag != physical >> 12 || cache_[line].state[sector] == Mesi::I ||
        line / kCacheWays != set) {
        unsigned way = 0;
        const CacheLine* at = findLine(physical, way);
        if (!at || at->state[sector] == Mesi::I) return false;
        line = set * kCacheWays + way;
    }
    uint32_t& stamp = sectorStamps_[2 * line + sector];
    if (d.base != base || !stamp || stamp != d.stamp) {
        const uint8_t* p = cache_[line].data.data() + sector * kCacheSectorBytes;
        bool same = d.base == base && d.stamp;
        for (unsigned i = 0; i < d.ops.size(); ++i, p += 4) {
            const uint32_t w = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
            if (d.ops[i].word == w && d.ops[i].kind) continue;
            decode(d.ops[i], w);
            same = false;
        }
        if (!same) {
            for (uint32_t& b : d.blocks) {
                if (!b) continue;
                for (Course& c : blocks_[b].courses) c.from = c.stamp = 0;  // no code goes there any more
                freeBlocks_.push_back(b);
                b = 0;
            }
            d.stamp = ++stamps_;
        }
        d.base = base;
        stamp = d.stamp;
    }
    d.line = uint16_t(line);
    const unsigned way = line % kCacheWays;
    if (lru_[set][0] != way) touchLine(set, way);
    blockSector_ = &d;
    blockStamp_ = &stamp;
    blockLru_ = &lru_[set][0];
    blockSet_ = set;
    blockWay_ = uint8_t(way);
    return true;
}

uint32_t Ppc601::makeBlock(DecodedSector& d, unsigned first) {
    if (blocks_.empty()) blocks_.resize(1);
    uint32_t n = uint32_t(blocks_.size());
    if (freeBlocks_.empty()) {
        blocks_.emplace_back();
    } else {
        n = freeBlocks_.back();
        freeBlocks_.pop_back();
        blocks_[n] = Block{};
    }
    Block& b = blocks_[n];
    d.blocks[first] = n;
    b.sector = &d;
    b.ops = &d.ops[first];
    for (Course& c : b.courses) c.code = shared_.missed;
    for (unsigned i = first; i < d.ops.size(); ++i) {
        const Place place = d.ops[i].place;
        if (place == Place::Alone) break;
        ++b.words;
        b.floats = b.floats || place == Place::Float || place == Place::FloatMemory;
        b.keyed = place == Place::Last || place == Place::Keyed;
        if (b.keyed) break;
    }
    return n;
}

// what the words take from this state, the timing model asked word by word
Ppc601::Course& Ppc601::makeCourse(Block& b, const TimingOp* ops) {
    if (pipes_.size() > kPipesMost - 64) forgetPipes(), findPipe();  // none forgotten under way
    Course& c = b.courses[b.oldest];
    b.oldest = uint8_t((b.oldest + 1) % b.courses.size());
    c = Course{};
    c.code = b.body ? b.code : shared_.missed;
    c.from = pipe_;
    c.stamp = b.sector->stamp;
    c.block = b.sector->blocks[size_t(b.ops - b.sector->ops.data())];
    const uint64_t clock = timing_.clock;
    for (unsigned i = 0; i < b.words - unsigned(b.keyed); ++i) {
        timeWord(ops[i], 0);
        c.clocks[i] = uint16_t(timing_.clock - clock);
        c.after[i] = pipe_;
    }
    c.lastBegins = b.words > 1 ? c.clocks[b.words - 2] : uint16_t(0);
    timing_.clock = clock;
    pipe_ = c.from;
    timingStale_ = true;
    return c;
}

// the word now running is the block's i-th: its clocks and counts as step() would have them
void Ppc601::leaveBlock(unsigned i) {
    inBlock_ = false;
    const Course& c = *course_;
    stepClock_ = i ? blockClock_ + c.clocks[i - 1] : blockClock_;
    timing_.clock = blockClock_ + c.clocks[i];
    pipe_ = c.after[i];
    timingStale_ = true;
    instructions_ += i + 1;
    stepsThisRun_ += i;  // the word itself is counted as it ends
}

// where the words are held now, for the code that comes here
void Ppc601::placeCourse(Course& c) const {
    c.slot = uint32_t(blockStamp_ - sectorStamps_.data());
    c.way = blockWay_;
    c.page = blockSector_->base & ~kPageOffset;
}

// the course that followed last time, if pc, its words and the state are the same again
Ppc601::Course* Ppc601::follow(const Course::Next& next) {
    if (next.pc != pc_ || !pipeKnown_) return nullptr;
    Course& c = *next.course;
    if (c.from != pipe_ || c.stamp != next.stamp) return nullptr;
    if ((!fetchPageValid_ || (pc_ >> 12) != fetchPage_) && !fetchPageQuiet(pc_)) return nullptr;
    if (fetchPageWim_ & kWimI) return nullptr;
    const uint32_t physical = fetchPagePhysical_ | (pc_ & 0xFFFu);
    DecodedSector& d = decoded_[(physical >> 5) & (kDecodedSectors - 1)];
    uint32_t& held = sectorStamps_[c.slot];
    if (d.stamp != c.stamp || held != c.stamp || !held || d.base != (physical & ~kSectorMask)) return nullptr;
    const unsigned line = c.slot / 2, set = line / kCacheWays, way = line % kCacheWays;
    blockSector_ = &d;
    blockStamp_ = &held;
    blockLru_ = &lru_[set][0];
    blockSet_ = set;
    blockWay_ = uint8_t(way);
    if (lru_[set][0] != way) touchLine(set, way);
    return &c;
}

// the block's i-th word ended in an exception, or the core has stopped
Ppc601::Ran Ppc601::blockRaised(unsigned i, uint64_t untilCycles) {
    if (inBlock_) leaveBlock(i);  // pc is the vector's already
    ++stepsThisRun_;
    if (state_ == State::Running) {
        openTiming();
        timing_.kind = Timing::Kind::Other;
        timeException();
    }
    return boardTouched_ || timing_.clock >= untilCycles ? Ran::Ended : Ran::Words;
}

// block after block, for as long as step() would do nothing else
Ppc601::Ran Ppc601::runBlocks(uint64_t count, uint64_t untilCycles) {
    if (littleEndian() || (msr_ & msr601::kSE) || (hid1_ >> kHid1ModeShift & 7u) || hid5_ || hooked()) return Ran::None;
    if ((msr_ & msr601::kEE) && (externalInterrupt_ || decrementerRequest_)) return Ran::None;
    const bool precise = (msr_ & (msr601::kFE0 | msr601::kFE1)) != 0;
    const bool host = hostOn_ && hostReady();
    breakpointChecked_ = false;
    Course* before = nullptr;  // the block just run whole, and its way out
    unsigned beforeKey = 0;
    for (;;) {
        Course* c = nullptr;
        const unsigned first = (pc_ & kSectorMask) / 4;
        if (before) c = follow(before->next[beforeKey]);
        if (!c) {
            if (!findSector()) return Ran::None;
            uint32_t n = blockSector_->blocks[first];
            if (!n) n = makeBlock(*blockSector_, first);
            Block& b = blocks_[n];
            if (!b.words) return Ran::None;
            findPipe();
            for (Course& k : b.courses)
                if (k.from == pipe_) c = &k;
            if (!c) {
                c = &makeCourse(b, b.ops);
                if (c == before) before = nullptr;  // made in its place
            }
            placeCourse(*c);
            if (before && before->stamp) {
                const Block& from = blocks_[before->block];
                const uint16_t clocks = from.keyed ? before->ends[beforeKey].clocks : before->clocks[from.words - 1];
                const Course::Next next{c->from, c->stamp, c, pc_, clocks};
                before->next[beforeKey] = next;
                if (beforeKey && opcode(from.ops[from.words - 1].word) == 19)
                    jumps_[((pc_ >> 2) ^ c->from) & (kJumps - 1)] = next;
            }
        }
        Block* b = &blocks_[c->block];
        // a precise floating-point mode times its words another way
        if (precise && b->floats) return Ran::None;
        const bool watched = idleOn_ && (idle_.phase != IdlePhase::Waiting || idle_.proven);
        uint64_t clock = timing_.clock;
        uint32_t start = pc_;
        unsigned words = 0, key = 0;
        bool whole = false;
        if (host && !watched) {
            if (!b->body && ++b->heat >= kHostHeat) {
                writeHostBlock(*b);
                if (!hostReady()) return Ran::None;
            }
            uint64_t budget = std::min<uint64_t>(count - stepsThisRun_, 1u << 30);
            if (idleOn_) budget = std::min<uint64_t>(budget, idle_.countdown);
            if (b->body && budget >= b->words && clock + c->lastBegins < untilCycles) {
                const uint32_t why = hostRun(*c, *b, uint32_t(budget), untilCycles);
                if (why == kHostDone) return hostRan_;
                c = course_;
                b = &blocks_[c->block];
                hostCount(b->words);
                clock = blockClock_;
                start = blockPc_;
                words = why == kHostStop ? hostStop_ : b->words;
                const unsigned body = why == kHostStop ? words : words - unsigned(b->keyed);
                if (body) {
                    timing_.clock = clock + c->clocks[body - 1];
                    pipe_ = c->after[body - 1];
                }
                pc_ = start + 4 * words;
                if (why == kHostStop && !words) return Ran::None;
                word_ = b->ops[words - 1].word;
                if (why == kHostMiss) {
                    whole = true;
                    key = hostWay_;
                    pc_ = nextPc_ = hostPc_;
                    if (b->keyed) timeEnd(*c, b->ops[body], key);
                }
            }
        }
        if (!words) {
            const TimingOp* const ops = b->ops;
            words = unsigned(std::min<uint64_t>(b->words, count - stepsThisRun_));
            if (watched && idle_.countdown == 1) {
                // up to the head: a pass is looked at where it began
                if (const uint32_t ahead = (idle_.head - pc_) / 4; ahead && ahead < words) words = ahead;
                idle_.countdown = idle_.stride = words;
            } else if (idleOn_) {
                words = std::min(words, idle_.countdown);
            }
            while (words > 1 && clock + c->clocks[words - 2] >= untilCycles) --words;
            const bool keyed = b->keyed && words == b->words;
            const unsigned body = words - unsigned(keyed);
            course_ = c;
            blockClock_ = clock;
            blockPc_ = pc_;
            unsigned i = 0;
            inBlock_ = body != 0;
            try {
                for (; i < body; ++i) {
                    const TimingOp& op = ops[i];
                    pc_ = start + 4 * i;
                    word_ = op.word;
                    if (op.place >= Place::Memory && timingKey(op)) {
                        // an operand over a double word: this one by itself
                        inBlock_ = false;
                        if (!i) return Ran::None;
                        words = i;
                        break;
                    }
                    if (watched && idle_.tracing) idleNoteInstruction(op.word);
                    if (op.place == Place::Within) {
                        kRuns[op.run](*this, op.word);
                        continue;
                    }
                    if (op.place == Place::Float) {
                        floatEnabled_ = 0;
                        kRuns[op.run](*this, op.word);
                        if (floatEnabled_) {
                            const uint32_t srr1 = floatEnabled_;
                            floatEnabled_ = 0;
                            raise(Ppc601Vector::Program, (srr1 & srr1601::kSubsequentAddress) ? pc_ + 4 : pc_, srr1);
                        }
                        continue;
                    }
                    nextPc_ = pc_ + 4;
                    kRuns[op.run](*this, op.word);
                    if (!inBlock_) {  // it reached the board
                        pc_ += 4;
                        ++stepsThisRun_;
                        return Ran::Ended;
                    }
                    if (*blockStamp_ != blockSector_->stamp) {  // it wrote these words
                        words = ++i;
                        break;
                    }
                    // the next word's fetch, a use of its line
                    if (*blockLru_ != blockWay_ && i + 1 < words) touchLine(blockSet_, blockWay_);
                }
            } catch (const Abort&) {
                return blockRaised(i, untilCycles);
            }
            inBlock_ = false;
            if (i) {
                timing_.clock = clock + c->clocks[i - 1];
                pipe_ = c->after[i - 1];
                timingStale_ = true;
            }
            pc_ = start + 4 * i;
            if (i < words) {  // the last, whose time its outcome or its operand says
                const TimingOp& op = ops[i];
                word_ = op.word;
                if (watched && idle_.tracing) idleNoteInstruction(op.word);
                nextPc_ = pc_ + 4;
                if (op.isBranch()) {
                    kRuns[op.run](*this, op.word);
                    key = nextPc_ != pc_ + 4;
                    timeEnd(*c, op, key);
                } else {
                    key = timingKey(op);
                    timeEnd(*c, op, key);
                    kRuns[op.run](*this, op.word);
                }
                pc_ = nextPc_;
            }
            whole = words == b->words;
        }
        stepClock_ = words > 1 ? clock + c->clocks[words - 2] : clock;
        instructions_ += words;
        blockInstructions_ += words;
        stepsThisRun_ += words;
        if (timing_.clock >= untilCycles) return Ran::Ended;
        if (idleOn_ && (idle_.countdown -= words) == 0) {
            idleLook(count, untilCycles);
            return Ran::Words;
        }
        if (stepsThisRun_ >= count) return Ran::Words;
        before = whole ? c : nullptr;
        beforeKey = key;
    }
}

// the last word's time, one of a few
void Ppc601::timeEnd(Course& c, const TimingOp& op, unsigned key) {
    Course::End& e = c.ends[key % c.ends.size()];
    if (!e.after || e.key != key) {
        timeWord(op, key);
        e.after = pipe_;
        e.clocks = uint16_t(timing_.clock - blockClock_);
        e.key = uint8_t(key);
        return;
    }
    timing_.clock = blockClock_ + e.clocks;
    pipe_ = e.after;
    timingStale_ = true;
}

}  // namespace happymac
