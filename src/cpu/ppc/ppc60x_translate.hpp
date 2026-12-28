// ppc60x_translate.hpp - a run of 603 or 604 words as host code
// references: PowerPC Microprocessor Family: The Programming Environments (32-bit) ("PEM") ch. 8;
// Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2

// a block's clocks are known before it runs, so its code has only the words' own work to do.
// register words, branches and loads and stores that hit are written out; the rest call the
// interpreter's own functions. code never throws: a word that ends the run says so

#pragma once

#include "happymac/cpu/ppc/host_code.hpp"
#include "happymac/cpu/ppc/ppc60x.hpp"

#include <bit>

#include "ppc60x_internal.hpp"
#include "ppc_host_words.hpp"

namespace happymac {

using namespace ppc;

// --- what the code calls ---

// one word by the interpreter's function: 0 to go on, or its place in the block plus one
template <class Model>
uint32_t Ppc60x<Model>::codeWord(Ppc60x* c, uint32_t w, uint32_t i, Run run) {
    c->pc_ = c->blockPc_ + 4 * i;
    c->nextPc_ = c->pc_ + 4;
    c->word_ = w;
    try {
        run(*c, w);
    } catch (const Abort&) {
        c->left_ = true;
    }
    return (c->boardTouched_ | c->left_ | (c->floatEnabled_ != 0) | (c->l2Wait_ != 0)) ? i + 1 : 0;
}

// a word that reads the clock, which in a block stands at its start
template <class Model>
uint32_t Ppc60x<Model>::codeTimed(Ppc60x* c, uint32_t w, uint32_t i, Run run) {
    c->t_.clock = c->blockClock_ + c->runClocks_[i];
    const uint32_t stop = codeWord(c, w, i, run);
    if (!stop) c->t_.clock = c->blockClock_;
    return stop;
}

// a load or store the code could not finish itself; what it did is noted for the next time
template <class Model>
uint32_t Ppc60x<Model>::codeAccess(Ppc60x* c, uint32_t w, uint32_t i, Run run) {
    const bool indexed = opcode(w) == 31;
    const uint32_t ea = indexed ? ((w >> 6) & 1 ? c->address<true, true>(w) : c->address<false, true>(w))
                                : ((w >> 26) & 1 ? c->address<true, false>(w) : c->address<false, false>(w));
    const uint32_t stop = codeWord(c, w, i, run);
    if (!c->left_) c->noteAccess(ea, indexed ? ((w >> 8) & 1) != 0 : ((w >> 28) & 1) != 0);
    return stop;
}

// the word at place i of the running block, found in the code it came from
template <class Model>
const typename Ppc60x<Model>::Op& Ppc60x<Model>::placedOp(uint32_t i) const {
    return runOps_[i];
}

template <class Model>
uint32_t Ppc60x<Model>::placedWord(Ppc60x* c, uint32_t i) {
    const Op& op = c->placedOp(i);
    return codeWord(c, op.word, i, op.run);
}

template <class Model>
uint32_t Ppc60x<Model>::placedTimed(Ppc60x* c, uint32_t i) {
    const Op& op = c->placedOp(i);
    return codeTimed(c, op.word, i, op.run);
}

// the registers it changed are left for the code to write again
template <class Model>
uint32_t Ppc60x<Model>::placedAccess(Ppc60x* c, uint32_t i) {
    const Op& op = c->placedOp(i);
    const uint32_t stop = codeAccess(c, op.word, i, op.run);
    c->slowValue_ = c->r_[rD(op.word)];
    c->slowAddress_ = c->r_[rA(op.word)];
    return stop;
}

// an access's outcome, kept while no translation changes and the block stays in the cache
template <class Model>
void Ppc60x<Model>::noteAccess(uint32_t ea, bool store) {
    if (!(hid0_ & kDce)) return;
    uint32_t physical = ea, wimg = kM | kG;
    const Page& p = pages_[(ea >> kPageShift) & (kPages - 1)];
    const bool translated = (msr_ & msr60x::kDR) || (!k603e && ioControllerSegment(sr_[ea >> kSegmentShift]));
    if (translated) {
        if (p.page != ea >> kPageShift || p.translations != translations_ ||
            p.stamp != dtlb_.stamps[p.set] || !(store ? p.stores : p.loads))
            return;
        physical = p.physical | (ea & kPageOffset);
        wimg = p.wimg;
    }
    if ((wimg & kI) || (store && (wimg & kW))) return;
    unsigned way = 0;
    Line* line = dcache_.find(physical, way);
    if (!line) return;
    const auto* const base = reinterpret_cast<const uint8_t*>(r_.data());
    const bool paged = translated && p.paged;
    Reach& r = (store ? storeReaches_ : loadReaches_)[(ea >> 5) & (kReaches - 1)];
    r.block = ea >> 5;
    r.translations = translations_;
    r.line = int32_t(reinterpret_cast<const uint8_t*>(line) - base);
    r.tag = line->tag;
    r.tlbOldest = int32_t((paged ? &dtlb_.oldest[p.set] : &unusedOldest_) - base);
    r.cacheOldest = int32_t(&dcache_.oldest[(physical >> 5) & (kSets - 1)] - base);
    r.tlbSet = paged ? p.set : kNoSet;
    r.tlbStamp = dtlb_.stamps[r.tlbSet];
    r.tlbValue = paged ? uint8_t(p.way ^ 1u) : uint8_t(0);
    r.way = kWays == 2 ? uint8_t(way ^ 1u) : uint8_t(way);
}

// --- the code ---

template <class Model>
struct Ppc60x<Model>::Writer : HostWords<Ppc60x<Model>> {
    using Words = HostWords<Ppc60x<Model>>;
    using Words::e, Words::c, Words::held, Words::field, Words::gpr, Words::loadRax, Words::result, Words::callShared;
    static constexpr uint8_t kBlockFrame = 32, kRoutineFrame = 40;  // the stack kept 16-byte aligned at a call
    bool chained = false;  // for a node, whose words leave by another way
    const Shared& shared() const { return chained ? c.chainShared_ : c.shared_; }
    // a move that only a supervisor may make, in user mode
    struct Slow {
        uint8_t* from = nullptr;
        uint8_t* back = nullptr;
        uint32_t i = 0;
    };
    // the registers a move only copies
    const uint32_t* plainSpr(unsigned n) const {
        if (n >= kSprSprg0 && n < kSprSprg0 + 4) return &c.sprg_[n - kSprSprg0];
        switch (n) {
        case kSprXer: return &c.xer_;
        case kSprLr: return &c.lr_;
        case kSprCtr: return &c.ctr_;
        case kSprSrr0: return &c.srr0_;
        case kSprSrr1: return &c.srr1_;
        default: return nullptr;
        }
    }
    std::array<Slow, kLineWords> slow{};
    unsigned slows = 0;

    void self() {  // the first argument
        const int32_t back = -int32_t(reinterpret_cast<const uint8_t*>(c.r_.data()) - reinterpret_cast<const uint8_t*>(&c));
        e.memory(0x8D, HostEmitter::kArgument[0], {kRbx, back}, 8);
    }
    void place(uint32_t i) {
        e.byte(0x41);  // mov r11b, imm8
        e.byte(0xB3);
        e.byte(uint8_t(i));
    }
    void callWord(const uint8_t* routine, uint32_t i) {
        place(i);
        callShared(routine);
        held = -1;
    }
    // a word that only reads and writes registers
    void callPure(const Op& op) {
        self();
        e.set(HostEmitter::kArgument[1], op.word);
        e.call(reinterpret_cast<const void*>(op.run));
        held = -1;
    }

    // --- loads and stores ---
    // rax the address, rcx the value
    void access(const Op& op, uint32_t i, HostAccess m) {
        const uint32_t w = op.word;
        const unsigned d = rD(w), a = rA(w), b = rB(w);
        if (a || m.update) {
            loadRax(a);
            if (m.indexed) e.memory(0x03, kRax, gpr(b));
            else if (simm(w)) e.withImmediate(0, kRax, uint32_t(simm(w)));
        } else if (m.indexed) {
            loadRax(b);
        } else {
            e.set(kRax, uint32_t(simm(w)));
        }
        if (m.store) e.load(kRcx, gpr(d));
        place(i);
        callShared(shared().access[c.littleEndian()][hostAccessOf(m.bytes, m.store, m.isSigned)]);
        if (!m.store) e.store(kRcx, gpr(d));
        held = -1;
        if (m.update) result(a);
    }

    // --- the shared routines ---
    // out of a block from inside a routine: rax says where it stopped
    void leaveFromRoutine() {
        e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(kRoutineFrame + 8 + kBlockFrame);  // add rsp
        e.byte(0x5B);  // pop rbx
        e.byte(0xC3);
    }
    void callPlaced(uint32_t (*how)(Ppc60x*, uint32_t)) {
        e.byte(0x48), e.byte(0x83), e.byte(0xEC), e.byte(kRoutineFrame);  // sub rsp
        if (chained) e.store(kR14, field(c.chainBudget_));
        self();
        e.registers(0x0FB6, HostEmitter::kArgument[1], kR11);  // movzx
        e.call(reinterpret_cast<const void*>(how));
        e.registers(0x85, kRax, kRax);
        uint8_t* const on = e.jumpIf(HostEmitter::kEqual);
        if (chained) HostEmitter::land(e.jump(), c.chain_.stopped);
        else leaveFromRoutine();
        HostEmitter::land(on, e.at);
        e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(kRoutineFrame);
    }
    void writeAccess(unsigned bytes, bool store, bool isSigned, bool little) {
        uint8_t* from[6] = {};
        unsigned count = 0;
        auto other = [&](uint8_t condition) { from[count++] = e.jumpIf(condition); };
        if (bytes > 1) {
            e.byte(0xA8);  // test al, imm8
            e.byte(uint8_t(bytes - 1));
            if (little) {
                other(HostEmitter::kNotEqual);
            } else {  // off its boundary it is made in pieces, which leave the same if one cache block has them all
                uint8_t* const aligned = e.jumpIf(HostEmitter::kEqual);
                e.memory(0x8D, kRdx, {kRax, int32_t(bytes - 1)});
                e.registers(0x31, kRax, kRdx);
                e.withImmediate(7, kRdx, kLineBytes);
                other(HostEmitter::kNotBelow);
                HostEmitter::land(aligned, e.at);
            }
        }
        static_assert(sizeof(Reach) == 32);
        e.move(kRdx, kRax);
        e.shift(5, kRdx, 5);
        e.move(kR8, kRdx);
        e.withImmediate(4, kR8, kReaches - 1);
        e.shift(4, kR8, 5);
        HostAddress reaches = field(store ? c.storeReaches_ : c.loadReaches_);
        reaches.index = kR8;
        e.memory(0x8D, kR8, reaches, 8);  // lea
        e.memory(0x3B, kRdx, {kR8, offsetof(Reach, block)});
        other(HostEmitter::kNotEqual);
        e.load(kRdx, field(c.translations_));
        e.memory(0x3B, kRdx, {kR8, offsetof(Reach, translations)});
        other(HostEmitter::kNotEqual);
        e.memory(0x0FB6, kR9, {kR8, offsetof(Reach, tlbSet)});
        HostAddress stamps = field(c.dtlb_.stamps);
        stamps.index = kR9;
        stamps.scale = 2;
        e.load(kRdx, stamps);
        e.memory(0x3B, kRdx, {kR8, offsetof(Reach, tlbStamp)});
        other(HostEmitter::kNotEqual);
        e.memory(0x63, kR9, {kR8, offsetof(Reach, line)}, 8);  // movsxd
        e.registers(0x01, kRbx, kR9, 8);
        e.load(kRdx, {kR8, offsetof(Reach, tag)});
        e.memory(0x3B, kRdx, {kR9, offsetof(Line, tag)});
        other(HostEmitter::kNotEqual);
        e.memory(0x80, 7, {kR9, offsetof(Line, state)});  // cmp byte, imm8
        e.byte(uint8_t(store ? Mei::M : Mei::I));
        other(store ? HostEmitter::kNotEqual : HostEmitter::kEqual);
        // the replacement orders as the access leaves them
        e.memory(0x63, kR10, {kR8, offsetof(Reach, tlbOldest)}, 8);  // movsxd
        e.memory(0x8A, kRdx, {kR8, offsetof(Reach, tlbValue)});
        e.memory(0x88, kRdx, {kRbx, 0, kR10});
        e.memory(0x63, kR10, {kR8, offsetof(Reach, cacheOldest)}, 8);
        if constexpr (kWays == 2) {
            e.memory(0x8A, kRdx, {kR8, offsetof(Reach, way)});
        } else {
            e.memory(0x0FB6, kRdx, {kR8, offsetof(Reach, way)});
            e.memory(0x0FB6, kR8, {kRbx, 0, kR10});
            e.memory(0x8D, kRdx, {kRdx, 0, kR8, kWays == 4 ? 2 : 3}, 8);
            e.set64(kR8, kWays == 4 ? reinterpret_cast<uint64_t>(kLruAfter.data()) : reinterpret_cast<uint64_t>(kTreeAfter.data()));
            e.memory(0x8A, kRdx, {kR8, 0, kRdx});
        }
        e.memory(0x88, kRdx, {kRbx, 0, kR10});
        e.move(kRdx, kRax);
        e.withImmediate(4, kRdx, kLineMask);
        if (little) e.withImmediate(6, kRdx, 8 - bytes);  // the address is changed, not the bytes (PEM 3.1.4.1)
        const HostAddress at{kR9, int32_t(offsetof(Line, data)), kRdx};
        if (store) {
            if (bytes == 4) {
                e.byte(0x0F);  // bswap ecx
                e.byte(0xC9);
            } else if (bytes == 2) {
                e.registers(0xC1, 0, kRcx, 2);  // rol cx, 8
                e.byte(8);
            }
            // an idle pass compares what changed
            const unsigned small = bytes == 1 ? 0 : 1;
            e.memory(0x38 + small, kRcx, at, bytes);
            uint8_t* const same = e.jumpIf(HostEmitter::kEqual);
            e.memory(0x88 + small, kRcx, at, bytes);
            e.memory(0xFF, 0, field(c.contents_), 8);  // inc
            HostEmitter::land(same, e.at);
        } else if (bytes == 4) {
            e.load(kRcx, at);
            e.byte(0x0F);
            e.byte(0xC9);
        } else if (bytes == 2) {
            e.memory(0x0FB7, kRcx, at);
            e.registers(0xC1, 0, kRcx, 2);
            e.byte(8);
            if (isSigned) e.registers(0x0FBF, kRcx, kRcx);
        } else {
            e.memory(0x0FB6, kRcx, at);
        }
        e.byte(0xC3);
        for (unsigned k = 0; k < count; ++k) HostEmitter::land(from[k], e.at);
        callPlaced(chained ? &nodeWord<&placedAccess> : &placedAccess);
        e.load(kRcx, field(c.slowValue_));
        e.load(kRax, field(c.slowAddress_));
        e.byte(0xC3);
    }

    void word(const Op& op, uint32_t i);
    void branch(uint32_t w, uint32_t i);
};

// a word as host code where it is worth it, else a call
template <class Model>
void Ppc60x<Model>::Writer::word(const Op& op, uint32_t i) {
    const uint32_t w = op.word;
    const unsigned d = rD(w), major = opcode(w);
    if (this->registerWord(w)) return;
    if (HostAccess m; hostAccess(w, m)) return access(op, i, m);
    switch (major) {
    case 19:
        switch (xo10(w)) {  // mcrf and the cr logic
        case 0: case 33: case 129: case 193: case 225: case 257: case 289: case 417: case 449: return callPure(op);
        default: break;
        }
        break;
    case 23: return callPure(op);  // rlwnm
    case 31:
        switch (xo10(w)) {
        case 339: case 467: {
            const unsigned n = sprField(w);
            const uint32_t* const spr = plainSpr(n);
            if (!spr) break;
            const HostAddress from = field(*spr);
            if (sprSupervisor(n)) {  // a program exception in user mode, by the slow way
                Slow& s = slow[slows++];
                s.i = i;
                e.memory(0xF7, 0, field(c.msr_));  // test
                e.u32(msr60x::kPR);
                s.from = e.jumpIf(HostEmitter::kNotEqual);
                if (xo10(w) == 339) {
                    e.load(kRax, from);
                    e.store(kRax, gpr(d));
                } else {
                    e.load(kRax, gpr(d));
                    e.store(kRax, from);
                }
                s.back = e.at;
                held = -1;
                return;
            }
            if (n == kSprXer && xo10(w) == 467) {
                loadRax(d);
                e.withImmediate(4, kRax, Model::kXerImplemented);
                e.store(kRax, from);
                return;
            }
            if (xo10(w) == 339) {
                e.load(kRax, from);
                return result(d);
            }
            if (held != int(d)) e.load(kRax, gpr(d));
            held = int(d);
            return e.store(kRax, from);
        }
        case 26: case 412: case 476: case 284: case 792: case 824: case 144: case 512: return callPure(op);
        default: break;
        }
        switch (xo9(w)) {  // the arithmetic left, with or without oe
        case 266: case 40: case 104: case 10: case 8: case 138: case 234: case 202: case 136: case 232: case 200:
        case 491: case 459: return callPure(op);
        default: break;
        }
        break;
    default: break;
    }
    callWord(shared().word, i);
}

// the block's last word: next, and what bo and lk change
template <class Model>
void Ppc60x<Model>::Writer::branch(uint32_t w, uint32_t i) {
    const unsigned bo = rD(w), bi = rA(w), major = opcode(w);
    const bool always = major == 18;
    held = -1;
    e.load(kRdx, field(c.blockPc_));
    e.withImmediate(0, kRdx, 4 * i + 4);  // the word after
    if (always || major == 16) {
        const uint32_t to = always ? uint32_t(int32_t((w & 0x03FFFFFCu) << 6) >> 6) : uint32_t(int32_t(int16_t(w & 0xFFFC)));
        if (aa(w)) e.set(kRax, to);
        else e.memory(0x8D, kRax, {kRdx, int32_t(to - 4)});
    } else {
        e.load(kRax, xo10(w) == 16 ? field(c.lr_) : field(c.ctr_));
    }
    // bcctr reads ctr before it counts
    if (!always && major == 19) e.withImmediate(4, kRax, ~3u);
    if (!always) {
        e.move(kRcx, kRax);
        if (!(bo & 4)) {
            e.memory(0xFF, 1, field(c.ctr_));  // dec
            e.registers(0x0F40u | ((bo & 2) ? HostEmitter::kNotEqual : HostEmitter::kEqual), kRcx, kRdx);
        }
        if (!(bo & 16)) {
            HostAddress cr = field(c.cr_);
            e.memory(0xF7, 0, cr);  // test, imm32
            e.u32(1u << (31 - bi));
            e.registers(0x0F40u | ((bo & 8) ? HostEmitter::kEqual : HostEmitter::kNotEqual), kRcx, kRdx);
        }
        e.move(kRax, kRcx);
    }
    if (lk(w)) e.store(kRdx, field(c.lr_));
    e.store(kRax, field(c.nextPc_));
}

template <class Model>
bool Ppc60x<Model>::translate(Block& b, const Op* ops) {
    b.heat = 0;
    constexpr size_t kMost = 128 * (kLineWords + 1);
    if (!HostCode::room(kMost)) return false;
    lookAtCode();  // the buffer may have been emptied
    uint8_t* const start = HostCode::room(kMost);
    if (!shared_.word) return false;
    Writer w{{{start}, *this}};
    HostEmitter& e = w.e;
    e.byte(0x53);  // push rbx; sub rsp, 32
    e.byte(0x48), e.byte(0x83), e.byte(0xEC), e.byte(0x20);
    e.memory(0x8D, kRbx, {HostEmitter::kArgument[0],
                          int32_t(reinterpret_cast<uint8_t*>(r_.data()) - reinterpret_cast<uint8_t*>(this))}, 8);
    const unsigned body = b.words - (b.branch || b.varies);
    for (unsigned i = 0; i < body; ++i) {
        if (b.timed >> i & 1) w.callWord(shared_.timed, i);
        else w.word(ops[i], i);
    }
    if (b.branch) w.branch(ops[body].word, body);
    e.registers(0x31, kRax, kRax);
    e.byte(0x48), e.byte(0x83), e.byte(0xC4), e.byte(0x20);
    e.byte(0x5B);
    e.byte(0xC3);
    for (unsigned i = 0; i < w.slows; ++i) {
        auto& s = w.slow[i];
        HostEmitter::land(s.from, e.at);
        w.callWord(shared_.word, s.i);
        HostEmitter::land(e.jump(), s.back);
    }
    HostCode::written(start, size_t(e.at - start));
    b.code = reinterpret_cast<HostBlock>(start);
    return true;
}

// code from a buffer since emptied, or another process's, is forgotten
template <class Model>
void Ppc60x<Model>::lookAtCode() {
    if (codeEpoch_ == HostCode::epoch()) return;
    codeEpoch_ = HostCode::epoch();
    for (Block& b : blocks_) b.code = nullptr;
    writeShared();
    writeChain();
    writeQuickRoutines();
    dropNodes();
}

// what every block calls, once for the buffer: a block's own code stays small in the host's cache
template <class Model>
void Ppc60x<Model>::writeShared() {
    shared_ = {};
    constexpr size_t kMost = 12288;
    uint8_t* const start = HostCode::room(kMost);
    if (!start) return;
    Writer w{{{start}, *this}};
    HostEmitter& e = w.e;
    auto begin = [&] {
        while (reinterpret_cast<uintptr_t>(e.at) & 15) e.byte(0xCC);
        return e.at;
    };
    struct Kind { unsigned bytes; bool store, isSigned; };
    for (const bool little : {false, true}) {
        for (const Kind k : {Kind{4, false, false}, {1, false, false}, {2, false, false}, {2, false, true},
                             {4, true, false}, {1, true, false}, {2, true, false}}) {
            shared_.access[little][hostAccessOf(k.bytes, k.store, k.isSigned)] = begin();
            w.writeAccess(k.bytes, k.store, k.isSigned, little);
        }
    }
    const uint8_t less[] = {HostEmitter::kLess, HostEmitter::kBelow, HostEmitter::kSign};
    for (unsigned k = 0; k < 3; ++k) {
        for (unsigned n = 0; n < 8; ++n) {
            shared_.conditions[k][n] = begin();
            w.writeConditions(n, less[k]);
            e.byte(0xC3);
        }
    }
    for (unsigned below = 0; below < 2; ++below) {
        shared_.carry[below] = begin();
        w.writeCarry(below ? HostEmitter::kBelow : HostEmitter::kNotBelow);
        e.byte(0xC3);
    }
    shared_.word = begin();
    w.callPlaced(&placedWord);
    e.byte(0xC3);
    shared_.timed = begin();
    w.callPlaced(&placedTimed);
    e.byte(0xC3);
    HostCode::written(start, size_t(e.at - start));
}

}  // namespace happymac
