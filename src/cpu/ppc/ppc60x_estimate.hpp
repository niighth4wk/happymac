// ppc60x_estimate.hpp - the experimental estimated timing: host code straight on memory
// references: PowerPC Microprocessor Family: The Programming Environments (32-bit) ("PEM") ch. 5, 7, 8;
// Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2

// what a program can see of its instructions stays exact: registers, memory, translation and
// exceptions. what the pipeline, the caches and the branch tables would take is not worked out:
// a block of words has one fixed count of clocks. a word that is not written out runs by the
// interpreter's own function, at the clock the estimate has reached

#pragma once

#include "happymac/cpu/ppc/host_code.hpp"
#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>
#include <cstddef>

#include "ppc60x_internal.hpp"
#include "ppc60x_translate.hpp"

namespace happymac {

using namespace ppc;

namespace {
constexpr unsigned kEstimateWords = 64;      // the longest block
constexpr unsigned kWordsPerClock = 3;       // no block is quicker, so a count of words bounds its clocks
constexpr unsigned kEighths = 8;             // the estimates' unit
constexpr uint64_t kEstimateLeast = 256;     // fewer words than this are run one at a time
constexpr int32_t kEstimateMost = 1 << 28;
constexpr uint32_t kPageBytes = kPageOffset + 1;
}  // namespace

// --- in and out of the mode ---

template <class Model>
void Ppc60x<Model>::setEstimated(bool on) {
    if (estimated_ == on) return;
    estimated_ = on;
    ++idleChanges_;
    if (!on) leaveDirect();
}

// whether the caches may be passed by: both on, neither locked nor a test of the second level, and a page table set
template <class Model>
bool Ppc60x<Model>::mayBeDirect() const {
    if constexpr (k750)
        if (l2_.testing()) return false;
    return estimated_ && (hid0_ & (kIce | kDce | kIlock | kDlock)) == (kIce | kDce) && sdr1_ && bus_.snoopMemory &&
           HostCode::available();
}

// memory takes what the caches held, and has the newest bytes from here on
template <class Model>
void Ppc60x<Model>::enterDirect() {
    for (unsigned set = 0; set < kSets; ++set)
        for (Line& line : dcache_.sets[set])
            if (line.state == Mei::M) {
                line.state = Mei::I;
                const uint32_t base = line.tag << 12 | (set << 5 & 0xFFFu);
                castOut(line, base);
            }
    if constexpr (k750) l2_.flush([this](uint32_t at, const uint8_t* bytes) {
        Line out;
        std::memcpy(out.data.data(), bytes, kLineBytes);
        pushLine(out, at);
    });
    dcache_.invalidate();
    invalidateCode();
    fetchLine_ = nullptr;
    if (idle_.phase != IdlePhase::Waiting) idleGiveUp();
    ++idleChanges_;
    direct_ = true;
    forgetTranslations();
    if (codeOn_) {
        writeQuickRoutines();
        lookAtCode();  // in case that emptied the buffer
    }
}

template <class Model>
void Ppc60x<Model>::leaveDirect() {
    if (!direct_) return;
    direct_ = false;
    dropEstimates();
    quickRoutines_ = {};
    invalidateCode();
    fetchLine_ = nullptr;
    forgetTranslations();
    settle(t_.clock);
}

template <class Model>
void Ppc60x<Model>::dropEstimates() {
    estimates_.assign(1, {});
    estimateWords_.clear();
    sites_.clear();
    codePages_.clear();
    quickExits_ = quickExit_ = 0;
    if (quick_) quick_->jumps.fill(QuickJump{});
}

// --- memory as the program sees it ---

template <class Model>
uint8_t* Ppc60x<Model>::plainMemory(uint32_t physical, unsigned bytes) const {
    return bus_.snoopMemory ? bus_.snoopMemory(physical, bytes) : nullptr;
}

// the same to read, rom too
template <class Model>
const uint8_t* Ppc60x<Model>::plainBytes(uint32_t physical, unsigned bytes) const {
    if (const uint8_t* p = plainMemory(physical, bytes)) return p;
    const uint8_t* page = bus_.readPage ? bus_.readPage(physical & ~kPageOffset) : nullptr;
    return page ? page + (physical & kPageOffset) : nullptr;
}

// a page reached by a load or store, for the code to reach by itself
template <class Model>
void Ppc60x<Model>::noteQuick(uint32_t ea, bool store) {
    uint32_t physical = ea & ~kPageOffset;
    if ((msr_ & msr60x::kDR) || (!k603e && ioControllerSegment(sr_[ea >> kSegmentShift]))) {
        const Page& p = pages_[(ea >> kPageShift) & (kPages - 1)];
        if (p.page != ea >> kPageShift || p.translations != translations_ || p.stamp != dtlb_.stamps[p.set] ||
            !(store ? p.stores : p.loads) || (p.wimg & kI))
            return;
        physical = p.physical;
    }
    const uint8_t* at = store ? plainMemory(physical, kPageBytes) : plainBytes(physical, kPageBytes);
    if (!at) return;
    const uint32_t page = ea & ~kPageOffset;
    QuickPage& q = (store ? quick_->stores : quick_->loads)[translations_ & 15u][(ea >> kPageShift) & (kQuickPages - 1)];
    q.page = page;
    q.host = reinterpret_cast<uint64_t>(at) - page;
}

// icbi, or another master's write
template <class Model>
void Ppc60x<Model>::codeChanged(uint32_t physical) {
    const auto found = codePages_.find(physical >> kPageShift);
    if (found == codePages_.end()) return;
    const unsigned line = (physical & kPageOffset) >> 5;
    if (!(found->second.lines[line / 64] >> (line % 64) & 1u)) return;
    // no jump leads to them until their words are compared again
    CodePage& page = found->second;
    page.stamp = ++codeStamp_;
    page.lines.fill(0);
    for (uint32_t n : page.blocks) {
        QuickJump& jump = quick_->jumps[(estimates_[n].pc >> 2) & (kQuickJumps - 1)];
        if (jump.pc == estimates_[n].pc) jump = {};
    }
    for (uint32_t n : page.exits) quick_->exits[n] = quickRoutines_.unmet;
    quickExit_ = 0;
    quickStop_ = true;
}

template <class Model>
void Ppc60x<Model>::allCodeChanged() {
    ++codeStamp_;
    for (auto& [physical, page] : codePages_) {
        page.stamp = codeStamp_;
        page.lines.fill(0);
    }
    if (quick_) {
        quick_->jumps.fill(QuickJump{});
        std::fill_n(quick_->exits.begin(), quickExits_, quickRoutines_.unmet);
    }
    quickExit_ = 0;
    quickStop_ = true;
}

// --- what the code calls ---

// one word by the interpreter's function at its own clock: 0 to go on, 1 to leave the code
template <class Model>
uint32_t Ppc60x<Model>::siteWord(Ppc60x* c, uint32_t n) {
    const Site s = c->sites_[n];
    const uint64_t clock = c->quickEnd_ - int64_t(c->quickLeft_) - s.clocks;
    c->t_.clock = clock;
    c->pc_ = s.pc;
    c->nextPc_ = s.pc + 4;
    c->word_ = s.word;
    const uint32_t translations = c->translations_, msr = c->msr_;
    const uint64_t decrementer = c->decrementerClock_;
    const bool requested = c->decrementerRequest_;
    uint32_t ea = 0;
    if (s.access) {
        const uint32_t w = s.word;
        ea = opcode(w) == 31 ? ((w >> 6) & 1 ? c->template address<true, true>(w) : c->template address<false, true>(w))
                             : ((w >> 26) & 1 && opcode(w) != 47 ? c->template address<true, false>(w) : c->template address<false, false>(w));
    }
    try {
        s.run(*c, s.word);
    } catch (const Abort&) {
        c->left_ = true;
    }
    const uint64_t took = c->t_.clock - clock;  // the board's own waits
    if (!(c->boardTouched_ | c->left_ | (c->floatEnabled_ != 0) | c->quickStop_ | c->sleeping_ | (c->decrementerRequest_ != requested) |
          (c->nextPc_ != s.pc + 4) | (c->translations_ != translations) | (c->msr_ != msr) | (c->decrementerClock_ != decrementer))) {
        if (s.access) c->noteQuick(ea, s.access == 2);
        if (took < uint64_t(kEstimateMost)) {
            c->quickLeft_ -= int32_t(took);
            return 0;
        }
    }
    // the words after it are not run
    c->quickStopped_ = true;
    c->quickWords_ -= s.words;
    return 1;
}

// --- the code ---

template <class Model>
struct Ppc60x<Model>::QuickWriter : Writer {
    using Writer::e, Writer::c, Writer::held, Writer::field, Writer::gpr, Writer::loadRax, Writer::result, Writer::callPure,
        Writer::callShared, Writer::plainSpr;
    static constexpr uint8_t kPages = kRbp, kJumps = kR12, kExits = kR13, kLeft = kR14, kWords = kR15;
    explicit QuickWriter(Writer w) : Writer(w) {}
    struct Far {  // a word finished by a call, out of the way
        uint8_t* from[3] = {};
        const uint8_t* back = nullptr;
        uint32_t site = 0;
        int load = -1;
        int address = -1;
    };
    std::vector<Far> far;
    std::array<uint16_t, kEstimateWords> clocksAfter{};
    uint32_t firstPc = 0;
    unsigned count = 0;

    uint32_t site(const Op& op, uint32_t i, uint8_t access = 0) {
        c.sites_.push_back({firstPc + 4 * i, op.word, op.run, clocksAfter[i], uint8_t(count - 1 - i), access});
        return uint32_t(c.sites_.size() - 1);
    }
    void callSite(uint32_t n) {
        e.set(HostEmitter::kArgument[1], n);
        callShared(c.quickRoutines_.site);
        held = -1;
    }
    // rax the address; rdx what is added to it. off a boundary of `aligned` it goes the long way
    Far reach(const Op& op, uint32_t i, HostAccess m, unsigned aligned) {
        const uint32_t w = op.word;
        const unsigned a = rA(w), b = rB(w);
        if (a || m.update) {
            loadRax(a);
            if (m.indexed) e.memory(0x03, kRax, gpr(b));
            else if (simm(w)) e.withImmediate(0, kRax, uint32_t(simm(w)));
        } else if (m.indexed) {
            loadRax(b);
        } else {
            e.set(kRax, uint32_t(simm(w)));
        }
        Far f;
        f.site = site(op, i, m.store ? 2 : 1);
        e.move(kRcx, kRax);
        e.shift(5, kRcx, kPageShift - 4);
        e.withImmediate(4, kRcx, (kQuickPages - 1) << 4);
        // the last byte's page is the page kept, or it goes the long way
        if (m.bytes > 1) e.memory(0x8D, kRdx, {kRax, int32_t(m.bytes - 1)});
        else e.move(kRdx, kRax);
        e.withImmediate(4, kRdx, ~uint32_t(kPageOffset));
        const int32_t at = m.store ? int32_t(offsetof(QuickData, stores) - offsetof(QuickData, loads)) : 0;
        e.memory(0x3B, kRdx, {kPages, at, kRcx});
        f.from[0] = e.jumpIf(HostEmitter::kNotEqual);
        if (aligned > 1) {
            e.byte(0xA8);  // test al, imm8
            e.byte(uint8_t(aligned - 1));
            f.from[1] = e.jumpIf(HostEmitter::kNotEqual);
        }
        e.load(kRdx, {kPages, at + int32_t(offsetof(QuickPage, host)), kRcx}, 8);
        return f;
    }
    // where the bytes are: in little-endian mode the address is changed, not the bytes (PEM 3.1.4.1)
    HostAddress bytesOf(unsigned bytes) {
        if (!c.littleEndian() || bytes == 8) return {kRdx, 0, kRax};
        e.move(kR8, kRax);
        e.withImmediate(6, kR8, 8 - bytes);
        return {kRdx, 0, kR8};
    }
    void finish(Far f, int address = -1) {
        f.back = e.at;
        f.address = address;
        far.push_back(f);
    }
    void access(const Op& op, uint32_t i, HostAccess m) {
        const unsigned d = rD(op.word), a = rA(op.word);
        const Far f = reach(op, i, m, c.littleEndian() ? m.bytes : 1);
        const HostAddress to = bytesOf(m.bytes);
        if (m.store) {
            e.load(kRcx, gpr(d));
            if (m.bytes == 4) {
                e.byte(0x0F), e.byte(0xC9);  // bswap ecx
                e.store(kRcx, to);
            } else if (m.bytes == 2) {
                e.registers(0xC1, 0, kRcx, 2);  // rol cx, 8
                e.byte(8);
                e.store(kRcx, to, 2);
            } else {
                e.memory(0x88, kRcx, to);
            }
            held = -1;
            if (m.update) result(a);
        } else {
            if (m.bytes == 4) {
                e.load(kRcx, to);
                e.byte(0x0F), e.byte(0xC9);
            } else if (m.bytes == 2) {
                e.memory(0x0FB7, kRcx, to);
                e.registers(0xC1, 0, kRcx, 2);
                e.byte(8);
                if (m.isSigned) e.registers(0x0FBF, kRcx, kRcx);
            } else {
                e.memory(0x0FB6, kRcx, to);
            }
            if (m.update) e.store(kRax, gpr(a));
            e.store(kRcx, gpr(d));
            held = -1;
        }
        finish(f, m.store && m.update ? int(a) : -1);
    }
    // lmw and stmw
    void several(const Op& op, uint32_t i) {
        const unsigned d = rD(op.word);
        const bool store = opcode(op.word) == 47;
        const Far f = reach(op, i, {4 * (32 - d), store}, 4);
        for (unsigned r = d; r < 32; ++r) {
            const HostAddress at{kRdx, int32_t(4 * (r - d)), kRax};
            e.load(kRcx, store ? gpr(r) : at);
            e.byte(0x0F), e.byte(0xC9);
            e.store(kRcx, store ? at : gpr(r));
        }
        held = -1;
        finish(f);
    }
    // lfs, lfd, stfs, stfd and their forms, with floating point on
    void floatAccess(const Op& op, uint32_t i, HostAccess m) {
        const unsigned d = rD(op.word);
        const HostAddress f64 = field(c.f_[d]);
        auto swapped = [&] { e.byte(0x48), e.byte(0x0F), e.byte(0xC9); };  // bswap rcx
        Far f = reach(op, i, m, c.littleEndian() ? m.bytes : 4);
        const HostAddress at = bytesOf(m.bytes);
        if (m.bytes == 8) {
            e.load(kRcx, m.store ? f64 : at, 8);
            swapped();
            e.store(kRcx, m.store ? at : f64, 8);
        } else if (m.store) {  // in the single format's range, or zero (PEM D.7)
            e.load(kRcx, f64, 8);
            e.move(kR9, kRcx, 8);
            e.registers(0x01, kR9, kR9, 8);
            uint8_t* const zero = e.jumpIf(HostEmitter::kEqual);
            e.registers(0xC1, 5, kR9, 8), e.byte(53);  // the exponent
            e.withImmediate(7, kR9, 896);
            f.from[2] = e.jumpIf(6);  // not above
            HostEmitter::land(zero, e.at);
            e.move(kR9, kRcx, 8);
            e.registers(0xC1, 5, kR9, 8), e.byte(29);
            e.withImmediate(4, kR9, 0x3FFFFFFFu);
            e.registers(0xC1, 5, kRcx, 8), e.byte(32);
            e.withImmediate(4, kRcx, 0xC0000000u);
            e.registers(0x09, kR9, kRcx);
            e.byte(0x0F), e.byte(0xC9);
            e.store(kRcx, at);
        } else {
            e.load(kRcx, at);
            e.byte(0x0F), e.byte(0xC9);
            e.memory(0x8D, kR9, {kRcx, 0, kRcx});
            e.withImmediate(7, kR9, 0xFF000000u);
            f.from[2] = e.jumpIf(HostEmitter::kNotBelow);  // an infinity or not a number
            e.byte(0x66), e.byte(0x0F), e.byte(0x6E), e.byte(0xC1);  // movd xmm0, ecx
            e.byte(0xF3), e.byte(0x0F), e.byte(0x5A), e.byte(0xC0);  // cvtss2sd xmm0, xmm0
            e.byte(0xF2);
            e.memory(0x0F11, 0, f64);  // movsd
        }
        held = -1;
        if (m.update) result(rA(op.word));
        finish(f, m.update ? int(rA(op.word)) : -1);
    }
    static bool floatAccessOf(uint32_t w, HostAccess& m) {
        const unsigned major = opcode(w);
        unsigned kind = 0;
        if (major >= 48 && major < 56) {
            kind = major - 48;
        } else {
            if (major != 31) return false;
            const unsigned xo = xo10(w);
            if (xo < 535 || xo > 759 || (xo - 535) % 32) return false;
            kind = (xo - 535) / 32;
            m.indexed = true;
        }
        m.bytes = kind & 2 ? 8 : 4;
        m.store = kind & 4;
        m.update = kind & 1;
        return true;
    }
    // rax the time base at word i
    void timeBase(uint32_t i) {
        e.load(kRax, field(c.quickEnd_), 8);
        e.registers(0x63, kRcx, kLeft, 8);  // movsxd
        e.registers(0x29, kRcx, kRax, 8);
        e.registers(0x81, 5, kRax, 8), e.u32(clocksAfter[i]);
        e.registers(0x31, kRdx, kRdx);
        e.load(kRcx, field(c.clocksPerTick_));
        e.registers(0xF7, 6, kRcx, 8);  // div
    }
    void other(const Op& op, uint32_t i) { callSite(site(op, i)); }

    // a way out to an address known now: the code there once it has been met, by way of a slot
    void leaveTo(uint32_t to) {
        e.set(kRcx, to);
        if ((to ^ firstPc) & ~uint32_t(kPageOffset)) {
            HostEmitter::land(e.jump(), c.quickRoutines_.jump);
            return;
        }
        const uint32_t n = c.quickExits_++;
        c.quick_->exits[n] = c.quickRoutines_.unmet;
        e.set(kRdx, n);
        e.memory(0xFF, 4, {kExits, int32_t(8 * n)});  // jmp
    }
    void branch(uint32_t w, uint32_t i) {
        const unsigned bo = rD(w), bi = rA(w), major = opcode(w);
        const uint32_t pc = firstPc + 4 * i;
        held = -1;
        if (major == 18) {
            const uint32_t to = uint32_t(int32_t((w & 0x03FFFFFCu) << 6) >> 6) + (aa(w) ? 0 : pc);
            if (lk(w)) setLink(pc + 4);
            return leaveTo(to);
        }
        if (major == 19) {  // bcctr reads ctr before it counts
            e.load(kR10, xo10(w) == 16 ? field(c.lr_) : field(c.ctr_));
            e.withImmediate(4, kR10, ~3u);
        }
        if (lk(w)) setLink(pc + 4);
        uint8_t* not_[2] = {};
        if (!(bo & 4)) {
            e.memory(0xFF, 1, field(c.ctr_));  // dec
            not_[0] = e.jumpIf((bo & 2) ? HostEmitter::kNotEqual : HostEmitter::kEqual);
        }
        if (!(bo & 16)) {
            e.memory(0xF7, 0, field(c.cr_));  // test, imm32
            e.u32(1u << (31 - bi));
            not_[1] = e.jumpIf((bo & 8) ? HostEmitter::kEqual : HostEmitter::kNotEqual);
        }
        if (major == 19) {
            e.move(kRcx, kR10);
            HostEmitter::land(e.jump(), c.quickRoutines_.jump);
        } else {
            leaveTo(uint32_t(int32_t(int16_t(w & 0xFFFC))) + (aa(w) ? 0 : pc));
        }
        if (!not_[0] && !not_[1]) return;
        for (uint8_t* n : not_)
            if (n) HostEmitter::land(n, e.at);
        leaveTo(pc + 4);
    }
    void setLink(uint32_t v) {
        e.memory(0xC7, 0, field(c.lr_));
        e.u32(v);
    }
    void word(const Op& op, uint32_t i) {
        const uint32_t w = op.word;
        if (this->registerWord(w)) return;
        if (HostAccess m; hostAccess(w, m)) return access(op, i, m);
        if (HostAccess m; (c.msr_ & msr60x::kFP) && floatAccessOf(w, m)) return floatAccess(op, i, m);
        const unsigned d = rD(w), major = opcode(w), xo = xo10(w);
        if (major == 23) return callPure(op);
        if ((major == 46 || major == 47) && !c.littleEndian()) return several(op, i);
        if (major == 19) {
            switch (xo) {
            case 0: case 33: case 129: case 193: case 225: case 257: case 289: case 417: case 449: return callPure(op);
            case 150: return;  // isync: what changes the context has left the code already
            default: return other(op, i);
            }
        }
        if (major != 31) return other(op, i);
        switch (xo) {
        case 26: case 412: case 476: case 284: case 792: case 824: case 144: case 512: return callPure(op);
        case 246: case 278: case 598: case 854: return;  // dcbtst, dcbt, sync, eieio
        case 371: {
            const unsigned n = sprField(w);
            if (n != 268 && n != 269) return other(op, i);
            timeBase(i);
            e.memory(0x03, kRax, field(c.timeBaseOffset_), 8);
            if (n == 269) e.registers(0xC1, 5, kRax, 8), e.byte(32);
            held = -1;
            return result(d);
        }
        case 83:  // mfmsr
            if (c.msr_ & msr60x::kPR) return other(op, i);
            e.load(kRax, field(c.msr_));
            return result(d);
        case 339: case 467: {
            const unsigned n = sprField(w);
            const uint32_t* const plain = plainSpr(n);
            if (sprSupervisor(n) && (c.msr_ & msr60x::kPR)) return other(op, i);
            if (n == kSprDec && xo == 339) {
                timeBase(i);
                e.registers(0xF7, 3, kRax);  // neg
                e.memory(0x03, kRax, field(c.decrementerOffset_));
                held = -1;
                return result(d);
            }
            if (!plain) return other(op, i);
            const HostAddress spr = field(*plain);
            if (xo == 339) {
                e.load(kRax, spr);
                return result(d);
            }
            loadRax(d);
            if (n == kSprXer) e.withImmediate(4, kRax, Model::kXerImplemented);
            else held = int(d);
            return e.store(kRax, spr);
        }
        default: break;
        }
        switch (xo9(w)) {
        case 266: case 40: case 104: case 10: case 8: case 138: case 234: case 202: case 136: case 232: case 200:
        case 491: case 459: case 235: case 75: case 11: return callPure(op);
        default: return other(op, i);
        }
    }
};

// a word's clocks in eighths, as they come out over ordinary code with its misses spread over it
template <class Model>
unsigned Ppc60x<Model>::estimateOf(const Op& op, uint32_t w) const {
    if (faster_) return kEighths;
    unsigned eighths = Model::kEstimate;
    if (op.flags & kMultiply) eighths += 2 * kEighths;
    else if (op.throughput > 1) eighths += (op.throughput - 1) * kEighths;
    if (op.unit == Unit::Branch && opcode(w) == 19) eighths += kEighths;
    return eighths;
}

// the block at pc_, made or found; 0 if the word there is one to step over
template <class Model>
uint32_t Ppc60x<Model>::estimateHere() {
    uint32_t wimg = 0;
    const uint32_t physical = translateFetch(pc_, wimg);
    if (left_) return 0;
    const uint32_t at = physical & kPageOffset;
    const uint8_t* const bytes = plainBytes(physical - at, kPageBytes);
    if (!bytes) return 0;
    CodePage& page = codePages_[physical >> kPageShift];
    const bool little = littleEndian();
    const uint8_t mode = estimateMode();
    auto wordAt = [&](unsigned i) { return uint32_t(bytesAt(bytes + ((at + 4 * i) ^ (little ? 4u : 0u)), 4)); };
    auto cover = [&](unsigned words) {
        for (unsigned line = at >> 5; line <= (at + 4 * (words - 1)) >> 5; ++line) page.lines[line / 64] |= uint64_t(1) << (line % 64);
    };
    for (uint32_t n = page.first[at / 4]; n; n = estimates_[n].sibling) {
        Estimate& b = estimates_[n];
        if (b.pc != pc_ || b.mode != mode) continue;
        if (b.stamp != page.stamp) {
            unsigned i = 0;
            while (i < b.count && estimateWords_[b.words + i] == wordAt(i)) ++i;
            if (i < b.count) continue;
            b.stamp = page.stamp;
            cover(b.count);
        }
        return n;
    }
    constexpr size_t kMost = 512 * (kEstimateWords + 2);
    if (!HostCode::room(kMost)) return 0;
    if (codeEpoch_ != HostCode::epoch() || quickExits_ + 2 > kQuickExits || estimates_.size() > kEstimatesMost) {
        // the buffer was emptied, or there is no more room for these
        if (codeEpoch_ == HostCode::epoch()) HostCode::clear();
        lookAtCode();
        return estimateHere();
    }
    // --- the words ---
    std::array<Op, kEstimateWords> ops;
    unsigned count = 0;
    bool branch = false;
    const unsigned most = std::min<unsigned>(kEstimateWords, (kPageBytes - (pc_ & kPageOffset)) / 4);
    while (count < most) {
        const uint32_t w = wordAt(count);
        const Op& op = ops[count++] = opFor(w);
        branch = op.unit == Unit::Branch;
        if (branch || opcode(w) == 17 || (opcode(w) == 19 && xo10(w) == 50)) break;
    }
    uint8_t* const start = HostCode::room(kMost);
    QuickWriter w{Writer{{{start}, *this}}};
    HostEmitter& e = w.e;
    w.firstPc = pc_;
    w.count = count;
    const uint32_t exitsBefore = quickExits_;
    unsigned eighths = 0;
    for (unsigned i = 0; i < count; ++i) eighths += estimateOf(ops[i], ops[i].word);
    const unsigned clocks = std::max({1u, (eighths + kEighths / 2) / kEighths, (count + kWordsPerClock - 1) / kWordsPerClock});
    for (unsigned i = 0, sum = 0; i < count; ++i) {
        w.clocksAfter[i] = uint16_t(clocks - std::min(clocks, sum / kEighths));
        sum += estimateOf(ops[i], ops[i].word);
    }
    e.registers(0x85, QuickWriter::kLeft, QuickWriter::kLeft);
    uint8_t* const over = e.jumpIf(14);  // no clocks left
    e.withImmediate(5, QuickWriter::kLeft, clocks);
    e.withImmediate(0, QuickWriter::kWords, count);
    for (unsigned i = 0; i < count - branch; ++i) w.word(ops[i], i);
    if (branch) w.branch(ops[count - 1].word, count - 1);
    else w.leaveTo(pc_ + 4 * count);
    HostEmitter::land(over, e.at);
    e.set(kRcx, pc_);
    HostEmitter::land(e.jump(), quickRoutines_.stop);
    for (const auto& f : w.far) {
        for (uint8_t* from : f.from)
            if (from) HostEmitter::land(from, e.at);
        w.callSite(f.site);
        if (f.address >= 0) e.load(kRax, w.gpr(unsigned(f.address)));
        HostEmitter::land(e.jump(), f.back);
    }
    HostCode::written(start, size_t(e.at - start));
    for (uint32_t n = exitsBefore; n < quickExits_; ++n) page.exits.push_back(n);
    const uint32_t n = uint32_t(estimates_.size());
    uint32_t& first = page.first[at / 4];
    estimates_.push_back({pc_, first, uint32_t(estimateWords_.size()), page.stamp, start, uint8_t(count), mode});
    for (unsigned i = 0; i < count; ++i) estimateWords_.push_back(ops[i].word);
    first = n;
    page.blocks.push_back(n);
    cover(count);
    return n;
}

// the routines every block shares
template <class Model>
void Ppc60x<Model>::writeQuickRoutines() {
    quickRoutines_ = {};
    if (!direct_) return;
    if (!quick_) quick_ = std::make_unique<QuickData>();
    dropEstimates();
    quickOwners_.fill(0);
    constexpr size_t kMost = 1024;
    uint8_t* const start = HostCode::room(kMost);
    if (!start) return;
    Writer w{{{start}, *this}};
    HostEmitter& e = w.e;
    auto begin = [&] {
        while (reinterpret_cast<uintptr_t>(e.at) & 15) e.byte(0xCC);
        return e.at;
    };
    const uint8_t kSaved[] = {kRbx, kRbp, kR12, kR13, kR14, kR15};
    auto push = [&](uint8_t r) { if (r >> 3) e.byte(0x41); e.byte(uint8_t(0x50 | (r & 7))); };
    auto pop = [&](uint8_t r) { if (r >> 3) e.byte(0x41); e.byte(uint8_t(0x58 | (r & 7))); };
    // enter(core, code)
    quickRoutines_.enter = reinterpret_cast<void (*)(Ppc60x*, const uint8_t*)>(begin());
    for (uint8_t r : kSaved) push(r);
    e.byte(0x48), e.byte(0x83), e.byte(0xEC), e.byte(kQuickFrame);  // sub rsp
    e.move(kRax, HostEmitter::kArgument[1], 8);
    e.memory(0x8D, kRbx, {HostEmitter::kArgument[0],
                          int32_t(reinterpret_cast<uint8_t*>(r_.data()) - reinterpret_cast<uint8_t*>(this))}, 8);
    e.load(QuickWriter::kPages, w.field(quickPages_), 8);
    e.set64(QuickWriter::kJumps, reinterpret_cast<uint64_t>(quick_->jumps.data()));
    e.set64(QuickWriter::kExits, reinterpret_cast<uint64_t>(quick_->exits.data()));
    e.load(QuickWriter::kLeft, w.field(quickLeft_));
    e.registers(0x31, QuickWriter::kWords, QuickWriter::kWords);
    e.byte(0xFF), e.byte(0xE0);  // jmp rax
    // out of the code
    quickRoutines_.stop = begin();
    e.store(kRcx, w.field(pc_));
    uint8_t* const leave = e.at;
    e.store(QuickWriter::kLeft, w.field(quickLeft_));
    e.memory(0x01, QuickWriter::kWords, w.field(quickWords_));
    e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(kQuickFrame);
    for (unsigned i = sizeof kSaved; i--;) pop(kSaved[i]);
    e.byte(0xC3);
    // a way out not met yet: edx its slot
    quickRoutines_.unmet = begin();
    e.withImmediate(0, kRdx, 1);
    e.store(kRdx, w.field(quickExit_));
    HostEmitter::land(e.jump(), quickRoutines_.stop);
    // on to ecx, by the table of jumps
    quickRoutines_.jump = begin();
    e.move(kRdx, kRcx);
    e.shift(5, kRdx, 2);
    e.withImmediate(4, kRdx, kQuickJumps - 1);
    e.shift(4, kRdx, 4);
    e.registers(0x01, QuickWriter::kJumps, kRdx, 8);
    e.memory(0x3B, kRcx, {kRdx, offsetof(QuickJump, pc)});
    uint8_t* const otherPc = e.jumpIf(HostEmitter::kNotEqual);
    e.load(kRax, w.field(quickKey_));
    e.memory(0x3B, kRax, {kRdx, offsetof(QuickJump, key)});
    uint8_t* const otherMap = e.jumpIf(HostEmitter::kNotEqual);
    e.memory(0xFF, 4, {kRdx, offsetof(QuickJump, code)});
    HostEmitter::land(otherPc, quickRoutines_.stop);
    HostEmitter::land(otherMap, quickRoutines_.stop);
    // one word by the interpreter: argument 1 its site
    quickRoutines_.site = begin();
    e.byte(0x48), e.byte(0x83), e.byte(0xEC), e.byte(kQuickFrame);
    e.store(QuickWriter::kLeft, w.field(quickLeft_));
    w.self();
    e.call(reinterpret_cast<const void*>(&siteWord));
    e.registers(0x85, kRax, kRax);
    uint8_t* const ended = e.jumpIf(HostEmitter::kNotEqual);
    e.load(QuickWriter::kLeft, w.field(quickLeft_));
    e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(kQuickFrame);
    e.byte(0xC3);
    HostEmitter::land(ended, e.at);
    e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(kQuickFrame + 8);  // and the way back
    HostEmitter::land(e.jump(), leave);
    HostCode::written(start, size_t(e.at - start));
}

// --- running ---

template <class Model>
typename Ppc60x<Model>::Ran Ppc60x<Model>::runEstimated(uint64_t count, uint64_t untilCycles) {
    if ((msr_ & msr60x::kEE) && (externalInterrupt_ || decrementerRequest_)) return Ran::None;
    if ((msr_ & (msr60x::kSE | msr60x::kBE)) || accessesWatched_ || !codeOn_ || !quickRoutines_.enter) return Ran::None;
    if (count - stepsThisRun_ < kEstimateLeast) return Ran::None;
    if (!decrementerRequest_ && t_.clock >= decrementerClock_) return Ran::None;
    const uint64_t until = std::min<uint64_t>(untilCycles, decrementerRequest_ ? ~0ull : decrementerClock_);
    if (until <= t_.clock) return Ran::None;
    const uint32_t memory = (bus_.generation ? *bus_.generation : 0u) + (bus_.memoryGeneration ? *bus_.memoryGeneration * 0x10001u : 0u);
    if (memory != quickMemory_) {  // memory has moved
        quickMemory_ = memory;
        allCodeChanged();
        forgetTranslations();
    }
    quickKey_ = translations_ ^ ((msr_ & msr60x::kFP) ? 1u << 31 : 0u);
    const uint8_t* code = nullptr;
    QuickJump& jump = quick_->jumps[(pc_ >> 2) & (kQuickJumps - 1)];
    if (jump.pc == pc_ && jump.key == quickKey_) {
        code = jump.code;
    } else {
        uint32_t n = 0;
        try {
            n = estimateHere();
        } catch (const Abort&) {
            left_ = true;
        }
        if (left_) {  // the fetch raised: that was the word
            left_ = false;
            ++instructions_;
            ++stepsThisRun_;
            return boardTouched_ ? Ran::Ended : Ran::Words;
        }
        if (!n) return Ran::None;
        code = estimates_[n].code;
        jump = {pc_, quickKey_, code};
        if (boardTouched_) return Ran::Ended;  // a table search went to the board
    }
    // the way out just met is joined to it
    if (quickExit_ && quickExitPc_ == pc_ && quickExitKey_ == quickKey_) quick_->exits[quickExit_ - 1] = code;
    quickExit_ = 0;
    const unsigned mode = translations_ & 15u;
    if (quickOwners_[mode] != translations_) {
        for (QuickPage& p : quick_->loads[mode]) p.page = 1;
        for (QuickPage& p : quick_->stores[mode]) p.page = 1;
        quickOwners_[mode] = translations_;
    }
    quickPages_ = reinterpret_cast<const uint8_t*>(quick_->loads[mode].data());
    const uint64_t most = std::min<uint64_t>({until - t_.clock, (count - stepsThisRun_ - kEstimateWords) / kWordsPerClock,
                                              uint64_t(kEstimateMost)});
    quickEnd_ = t_.clock + most;
    quickLeft_ = int32_t(most);
    quickWords_ = 0;
    quickStopped_ = quickStop_ = false;
    quickRoutines_.enter(this, code);
    quickExitPc_ = pc_;
    quickExitKey_ = quickKey_;
    instructions_ += quickWords_;
    estimatedRan_ += quickWords_;
    stepsThisRun_ += quickWords_;
    stepClock_ = t_.clock;
    if (quickStopped_) {  // at a word that ended the run, which has set the clock
        if (left_) {
            left_ = false;
        } else if (floatEnabled_) {
            const uint32_t bits = floatEnabled_;
            floatEnabled_ = 0;
            enter(Ppc60xVector::Program, (bits & kNextAddress) ? nextPc_ : pc_, bits);
        } else {
            pc_ = nextPc_;
        }
        if (boardTouched_) return Ran::Ended;
    } else {
        t_.clock = quickEnd_ - int64_t(quickLeft_);
    }
    return t_.clock >= untilCycles ? Ran::Ended : Ran::Words;
}

}  // namespace happymac
