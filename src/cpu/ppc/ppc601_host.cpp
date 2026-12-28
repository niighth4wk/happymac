// ppc601_host.cpp - the exact 601's blocks as host code, going from one to the next by themselves
// references: PowerPC 601 RISC Microprocessor User's Manual (MPC601UM/AD), ch. 4, 6 and 7;
// Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2

// a block's code is one for every state of the pipeline it is begun in: what differs is in the
// course r15 points at, its clocks and what followed it. c++ is met at a deadline, on a way not
// joined yet, and for a word that reaches the board. code never throws

#include "happymac/cpu/ppc/host_code.hpp"
#include "happymac/cpu/ppc/ppc601.hpp"

#include <algorithm>
#include <cstddef>

#include "ppc601_internal.hpp"
#include "ppc_host_words.hpp"

namespace happymac {

using namespace ppc;

namespace {
constexpr uint32_t kSectorWords = Ppc601::kCacheSectorBytes / 4;
constexpr size_t kBlockMost = 192 * kSectorWords + 1024, kSharedMost = 16384;
constexpr uint8_t kFrame = 40;  // the stack 16-byte aligned at a call, with win64's 32 bytes below it
constexpr uint32_t kFloatModes = msr601::kFE0 | msr601::kFE1;
}  // namespace

// --- what the code calls ---

// the blocks before this one are counted, and this one stands at its start
void Ppc601::hostCount(unsigned words) {
    const uint32_t ran = hostMark_ - hostBudget_ - words;
    hostMark_ = hostBudget_ + words;
    instructions_ += ran;
    blockInstructions_ += ran;
    stepsThisRun_ += ran;
    if (idleOn_) idle_.countdown -= ran;
    timing_.clock = blockClock_;
    pipe_ = course_->from;
    timingStale_ = true;
}

// the running block's i-th word by its own function
uint32_t Ppc601::hostWord(Ppc601* cpu, uint32_t i) {
    Ppc601& c = *cpu;
    const Block& b = c.blocks_[c.course_->block];
    const TimingOp& op = b.ops[i];
    c.pc_ = c.blockPc_ + 4 * i;
    c.word_ = op.word;
    if (op.place >= Place::Memory && c.timingKey(op)) {  // an operand over a double word: by itself
        c.hostStop_ = i;
        return kHostStop;
    }
    c.hostCount(b.words);
    c.inBlock_ = true;
    c.nextPc_ = c.pc_ + 4;
    try {
        c.floatEnabled_ = 0;
        kRuns[op.run](c, op.word);
        if (c.floatEnabled_) {
            const uint32_t srr1 = c.floatEnabled_;
            c.floatEnabled_ = 0;
            c.raise(Ppc601Vector::Program, (srr1 & srr1601::kSubsequentAddress) ? c.pc_ + 4 : c.pc_, srr1);
        }
    } catch (const Abort&) {
        c.hostRan_ = c.blockRaised(i, c.hostLimit_);
        return kHostDone;
    }
    if (!c.inBlock_) {  // it reached the board
        c.pc_ += 4;
        ++c.stepsThisRun_;
        c.hostRan_ = Ran::Ended;
        return kHostDone;
    }
    c.inBlock_ = false;
    if (c.sectorStamps_[c.course_->slot] != c.course_->stamp) {  // it wrote these words
        c.hostStop_ = i + 1;
        return kHostStop;
    }
    return 0;
}

// a load or store the code could not make itself; the registers it changed are left for the code
uint32_t Ppc601::hostAccessWord(Ppc601* cpu, uint32_t i) {
    Ppc601& c = *cpu;
    const uint32_t w = c.blocks_[c.course_->block].ops[i].word;
    const uint32_t stop = hostWord(cpu, i);
    c.slowValue_ = c.r_[rD(w)];
    c.slowAddress_ = c.r_[rA(w)];
    return stop;
}

// where a sector is, if an access to it is a plain hit the code can make: 1 once noted
uint32_t Ppc601::hostReach(Ppc601* cpu, uint32_t ea, uint32_t store) {
    Ppc601& c = *cpu;
    DataMemo& m = (store ? c.storeMemo_ : c.loadMemo_)[(ea >> kPageShift) & (kDataMemos - 1)];
    if (!c.heldPage(m, ea) && !c.dataMemoFor(ea, store, m)) return 0;
    if ((m.wim & kWimI) || (store && (m.wim & kWimW))) return 0;
    const uint32_t physical = m.physical | (ea & kPageOffset);
    unsigned way = 0;
    const CacheLine* line = c.findLine(physical, way);
    if (!line) return 0;
    const unsigned sector = (physical >> 5) & 1u;
    const uint32_t slot = uint32_t(2 * (line - c.cache_.data()) + sector);
    // words kept decoded are the interpreter's to change
    if (store ? line->state[sector] != Mesi::M || c.sectorStamps_[slot] : line->state[sector] == Mesi::I) return 0;
    const auto* const base = reinterpret_cast<const uint8_t*>(c.r_.data());
    Reach& r = (store ? c.storeReaches_ : c.loadReaches_)[(ea >> 5) & (kReaches - 1)];
    r.sector = ea >> 5;
    r.generation = c.dataMemoGeneration_;
    r.tlbSet = m.set;
    r.tlbStamp = m.tlbStamp;
    r.replace = m.replace;
    r.tag = line->tag;
    r.line = int32_t(reinterpret_cast<const uint8_t*>(line) - base);
    r.state = int32_t(reinterpret_cast<const uint8_t*>(&line->state[sector]) - base);
    r.slot = uint16_t(slot);
    r.way = uint8_t(way);
    return 1;
}

// the page of the next block's first word: false where its fetch is c++'s to make
uint32_t Ppc601::hostPage(Ppc601* cpu, uint32_t pc) {
    if ((!cpu->fetchPageValid_ || (pc >> kPageShift) != cpu->fetchPage_) && !cpu->fetchPageQuiet(pc)) return 0;
    return !(cpu->fetchPageWim_ & kWimI);
}

// --- the code ---

struct Ppc601::Writer : HostWords<Ppc601> {
    struct Cold {  // out of a word's way, written after the block
        uint8_t* from = nullptr;
        uint8_t* back = nullptr;
        uint8_t place = 0;
        bool touch = false;  // the block's line made the newest, else the word called
    };
    std::array<Cold, 2 * kSectorWords + 2> cold{};
    unsigned colds = 0;

    void to(const uint8_t* routine) { HostEmitter::land(e.jump(), routine); }
    void toIf(uint8_t condition, const uint8_t* routine) { HostEmitter::land(e.jumpIf(condition), routine); }
    void stack(bool down, uint8_t by) {  // sub or add rsp
        e.byte(0x48), e.byte(0x83), e.byte(down ? 0xEC : 0xC4), e.byte(by);
    }
    void self() {
        const int32_t back = -int32_t(reinterpret_cast<const uint8_t*>(c.r_.data()) - reinterpret_cast<const uint8_t*>(&c));
        e.memory(0x8D, HostEmitter::kArgument[0], {kRbx, back}, 8);
    }
    static HostAddress course(size_t offset) { return {kR15, int32_t(offset)}; }
    static HostAddress target(size_t offset) { return {kR9, int32_t(offset)}; }
    static HostAddress next(unsigned way, size_t offset) { return course(offsetof(Course, next) + way * sizeof(Course::Next) + offset); }
    static HostAddress end(unsigned way, size_t offset) { return course(offsetof(Course, ends) + way * sizeof(Course::End) + offset); }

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
    void callPure(const TimingOp& op) {
        self();
        e.set(HostEmitter::kArgument[1], op.word);
        e.call(reinterpret_cast<const void*>(kRuns[op.run]));
        held = -1;
    }

    // --- words ---

    void access(uint32_t w, uint32_t i, const HostAccess& m) {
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
        callShared(c.shared_.access[hostAccessOf(m.bytes, m.store, m.isSigned)]);
        if (!m.store) e.store(kRcx, gpr(d));
        held = -1;
        // a load with update leaves rA alone when rA=0 or rA=rD (601UM lbzux, lwzu)
        if (m.update && (m.store || (a != 0 && a != d))) result(a);
    }

    const uint32_t* plainSpr(unsigned n) const {
        if (n >= kSprSprg0 && n < kSprSprg0 + 4) return &c.sprg_[n - kSprSprg0];
        switch (n) {
        case kSprMq: return &c.mq_;
        case kSprXer: return &c.xer_;
        case kSprLr: return &c.lr_;
        case kSprCtr: return &c.ctr_;
        case kSprDsisr: return &c.dsisr_;
        case kSprDar: return &c.dar_;
        case kSprSrr0: return &c.srr0_;
        case kSprSrr1: return &c.srr1_;
        default: return nullptr;
        }
    }
    bool move(uint32_t w, uint32_t i) {
        const unsigned n = sprField(w), d = rD(w);
        const uint32_t* const spr = plainSpr(n);
        if (!spr) return false;
        if (sprSupervisor(n)) {  // a program exception in user mode
            e.memory(0xF7, 0, field(c.msr_));  // test
            e.u32(msr601::kPR);
            cold[colds] = {e.jumpIf(HostEmitter::kNotEqual), nullptr, uint8_t(i), false};
        }
        if (xo10(w) == 339) {
            e.load(kRax, field(*spr));
            e.store(kRax, gpr(d));
        } else {
            e.load(kRax, gpr(d));
            if (n == kSprXer) e.withImmediate(4, kRax, xer601::kImplemented);
            e.store(kRax, field(*spr));
        }
        held = -1;
        if (sprSupervisor(n)) cold[colds++].back = e.at;
        return true;
    }

    static bool computes(uint32_t w) {  // registers in, registers out, and never an exception
        const unsigned major = opcode(w);
        if (major == 9 || major == 22 || major == 23) return true;
        if (major == 10 || major == 11) return true;
        if (major == 19) {
            switch (xo10(w)) {
            case 0: case 33: case 129: case 193: case 225: case 257: case 289: case 417: case 449: return true;
            default: return false;
            }
        }
        if (major != 31) return false;
        switch (xo10(w)) {
        case 0: case 32: case 26: case 412: case 476: case 284: case 792: case 824: case 144: case 512:
        case 29: case 541: case 537:                                  // maskg maskir rrib
        case 153: case 217: case 184: case 248: case 216: case 152:  // the shifts with mq
        case 665: case 729: case 696: case 760: case 728: case 664: case 921: case 952: case 920: return true;
        default: break;
        }
        switch (xo9(w)) {
        case 266: case 40: case 104: case 10: case 8: case 138: case 234: case 202: case 136: case 232: case 200:
        case 491: case 459: case 264: case 360: case 488: case 235: case 107: return true;
        case 75: case 11: return !oe(w);
        default: return false;
        }
    }

    void word(const TimingOp& op, uint32_t i, bool last) {
        const uint32_t w = op.word;
        if (opcode(w) == 31 && (xo10(w) == 339 || xo10(w) == 467) && move(w, i)) return;
        if (HostAccess m; hostAccess(w, m)) {
            access(w, i, m);
        } else if (op.place == Place::Within) {
            if (registerWord(w)) return;
            if (computes(w)) return callPure(op);
            return callWord(c.shared_.word, i);
        } else {
            callWord(c.shared_.word, i);
            if (op.place == Place::Float) return;
        }
        if (!last) refetch();  // the next word's fetch, a use of its line
    }

    // the block's line is its set's newest
    void refetch() {
        e.memory(0x0FB6, kR11, course(offsetof(Course, way)));
        e.memory(0x38, kR11, field(c.lru_[set]));  // cmp byte
        cold[colds].from = e.jumpIf(HostEmitter::kNotEqual);
        cold[colds].touch = true;
        cold[colds++].back = e.at;
    }
    unsigned set = 0;

    void writeCold() {
        for (unsigned k = 0; k < colds; ++k) {
            HostEmitter::land(cold[k].from, e.at);
            if (cold[k].touch) {
                e.memory(0x8D, kRdx, field(c.lru_[set]), 8);  // lea
                callShared(c.shared_.touch);
            } else {
                callWord(c.shared_.word, cold[k].place);
            }
            to(cold[k].back);
        }
    }

    // --- ways out of a block ---

    // eax the next word's address
    void leave(unsigned way, bool byRegister = false) {
        e.memory(0x3B, kRax, next(way, offsetof(Course::Next, pc)));
        toIf(HostEmitter::kNotEqual, byRegister ? c.shared_.jump : c.shared_.miss[way]);
        e.memory(0x0FB7, kR10, next(way, offsetof(Course::Next, clocks)));
        e.registers(0x01, kR13, kR10, 8);
        e.load(kRdx, next(way, offsetof(Course::Next, from)), 8);
        e.load(kR9, next(way, offsetof(Course::Next, course)), 8);
        e.set(kRcx, way);
        e.memory(0xFF, 4, target(offsetof(Course, code)));  // jmp
    }
    void after(unsigned words) { e.memory(0x8D, kRax, {kR12, int32_t(4 * words)}); }  // lea eax

    void branch(uint32_t w, unsigned words) {
        const unsigned bo = rD(w), bi = rA(w), major = opcode(w);
        const bool toRegister = major == 19, always = major == 18;
        if (toRegister) {
            e.load(kRax, xo10(w) == 16 ? field(c.lr_) : field(c.ctr_));
            e.withImmediate(4, kRax, ~3u);
        }
        if (lk(w)) {
            e.memory(0x8D, kRdx, {kR12, int32_t(4 * words)});
            e.store(kRdx, field(c.lr_));
        }
        uint32_t offset = 0;
        uint8_t* past[3] = {};
        unsigned pasts = 0;
        if (!always && !(bo & 4)) {
            e.memory(0xFF, 1, field(c.ctr_));  // dec
            past[pasts++] = e.jumpIf((bo & 2) ? HostEmitter::kNotEqual : HostEmitter::kEqual);
        }
        if (!always && !(bo & 16)) {
            e.memory(0xF7, 0, field(c.cr_));  // test, imm32
            e.u32(1u << (31 - bi));
            past[pasts++] = e.jumpIf((bo & 8) ? HostEmitter::kEqual : HostEmitter::kNotEqual);
        }
        if (toRegister) {
            e.memory(0x8D, kRdx, {kR12, int32_t(4 * words)});
            e.registers(0x39, kRdx, kRax);  // to the word after it, a branch not taken
            past[pasts++] = e.jumpIf(HostEmitter::kEqual);
            leave(1, true);
        } else {
            offset = always ? uint32_t(int32_t((w & 0x03FFFFFCu) << 6) >> 6) : uint32_t(int32_t(int16_t(w & 0xFFFC)));
            if (aa(w)) {
                e.set(kRax, offset);
                e.memory(0x8D, kRdx, {kR12, int32_t(4 * words)});
                e.registers(0x39, kRdx, kRax);
                past[pasts++] = e.jumpIf(HostEmitter::kEqual);
                leave(1);
            } else if (offset != 4) {
                e.memory(0x8D, kRax, {kR12, int32_t(4 * words - 4 + offset)});
                leave(1);
            }
        }
        if (always && !pasts && offset != 4) return;
        for (unsigned k = 0; k < pasts; ++k) HostEmitter::land(past[k], e.at);
        after(words);
        leave(0);
    }

    // its time is by the size of rB, as it was before the product
    void multiply(const TimingOp& op, unsigned words) {
        const uint32_t w = op.word;
        e.load(kRdx, gpr(rB(w)));
        e.registers(0x0FBF, kRcx, kRdx);  // movsx ecx, dx
        e.registers(0x39, kRdx, kRcx);
        e.registers(0x0F90u | HostEmitter::kNotEqual, 0, kRcx);
        e.registers(0x0FB6, kRcx, kRcx);
        if (xo9(w) == 11) {
            e.set(kR8, 2);
            e.registers(0x85, kRdx, kRdx);
            e.registers(0x0F40u | HostEmitter::kSign, kRcx, kR8);
        }
        e.store(kRcx, field(c.hostWay_));
        if (xo10(w) == 235) {
            loadRax(rA(w));
            e.memory(0x0FAF, kRax, gpr(rB(w)));
            result(rD(w));
            record(w);
        } else if (computes(w)) {
            callPure(op);
        } else {
            callWord(c.shared_.word, words - 1);
        }
        after(words);
        to(c.shared_.keyed);
    }

    // --- the shared routines ---

    void callPlaced(uint32_t (*how)(Ppc601*, uint32_t)) {
        stack(true, kFrame);
        state();
        self();
        e.registers(0x0FB6, HostEmitter::kArgument[1], kR11);
        e.call(reinterpret_cast<const void*>(how));
        e.registers(0x85, kRax, kRax);
        uint8_t* const on = e.jumpIf(HostEmitter::kEqual);
        stack(false, kFrame + 8);
        e.move(kRcx, kRax);
        to(c.shared_.out);
        HostEmitter::land(on, e.at);
        stack(false, kFrame);
    }
    void state() {
        e.store(kR12, field(c.blockPc_));
        e.store(kR13, field(c.blockClock_), 8);
        e.store(kR14, field(c.hostBudget_));
        e.store(kR15, field(c.course_), 8);
    }

    // rdx a set's order, r11 the way used: it goes first. rax and rcx are kept
    void touch() {
        e.set64(kR10, 0x0101010101010101ull);
        e.registers(0x0FAF, kR11, kR10, 8);  // the way in every byte
        e.load(kR9, {kRdx, 0}, 8);
        e.registers(0x31, kR11, kR9, 8);  // the way's own byte is 0 now
        e.move(kR8, kR9, 8);
        e.registers(0x29, kR10, kR8, 8);
        e.registers(0xF7, 2, kR9, 8);
        e.registers(0x21, kR9, kR8, 8);
        e.registers(0xC1, 4, kR10, 8);
        e.byte(7);
        e.registers(0x21, kR10, kR8, 8);  // its lowest bit is that byte's top one
        e.memory(0x8D, kR9, {kR8, -1}, 8);
        e.registers(0x31, kR8, kR9, 8);  // that byte and those before it
        e.load(kR8, {kRdx, 0}, 8);
        e.move(kR10, kR8, 8);
        e.registers(0xC1, 4, kR10, 8);
        e.byte(8);
        e.registers(0x88, kR11, kR10);  // mov r10b, r11b
        e.registers(0x21, kR9, kR10, 8);
        e.registers(0xF7, 2, kR9, 8);
        e.registers(0x21, kR9, kR8, 8);
        e.registers(0x09, kR10, kR8, 8);
        e.store(kR8, {kRdx, 0}, 8);
        e.byte(0xC3);
    }

    // eax the address, ecx the value, r11 the word's place
    void writeAccess(unsigned bytes, bool store, bool isSigned) {
        uint8_t* const again = e.at;
        uint8_t* from[7] = {};
        uint8_t* over = nullptr;
        unsigned count = 0;
        auto other = [&](uint8_t condition) { from[count++] = e.jumpIf(condition); };
        if (bytes > 1) {  // over a double word it is another's; else its bytes are in one sector
            e.byte(0xA8);  // test al, imm8
            e.byte(uint8_t(bytes - 1));
            uint8_t* const aligned = e.jumpIf(HostEmitter::kEqual);
            e.memory(0x8D, kRdx, {kRax, int32_t(bytes - 1)});
            e.registers(0x31, kRax, kRdx);
            e.withImmediate(4, kRdx, 8);
            over = e.jumpIf(HostEmitter::kNotEqual);
            HostEmitter::land(aligned, e.at);
        }
        static_assert(sizeof(Reach) == 32 && sizeof(lru_[0]) == 8);
        e.move(kRdx, kRax);
        e.shift(5, kRdx, 5);
        e.move(kR8, kRdx);
        e.withImmediate(4, kR8, kReaches - 1);
        e.shift(4, kR8, 5);
        HostAddress reaches = field(store ? c.storeReaches_ : c.loadReaches_);
        reaches.index = kR8;
        e.memory(0x8D, kR8, reaches, 8);  // lea
        e.memory(0x3B, kRdx, {kR8, offsetof(Reach, sector)});
        other(HostEmitter::kNotEqual);
        e.load(kRdx, field(c.dataMemoGeneration_));
        e.memory(0x3B, kRdx, {kR8, offsetof(Reach, generation)});
        other(HostEmitter::kNotEqual);
        e.memory(0x0FB6, kR9, {kR8, offsetof(Reach, tlbSet)});
        HostAddress stamps = field(c.utlbStamps_);
        stamps.index = kR9;
        stamps.scale = 2;
        e.load(kRdx, stamps);
        e.memory(0x3B, kRdx, {kR8, offsetof(Reach, tlbStamp)});
        other(HostEmitter::kNotEqual);
        e.memory(0x63, kR10, {kR8, offsetof(Reach, line)}, 8);  // movsxd
        e.load(kRdx, {kR8, offsetof(Reach, tag)});
        e.memory(0x3B, kRdx, {kRbx, int32_t(offsetof(CacheLine, tag)), kR10});
        other(HostEmitter::kNotEqual);
        e.memory(0x63, kRdx, {kR8, offsetof(Reach, state)}, 8);
        e.memory(0x80, 7, {kRbx, 0, kRdx});  // cmp byte, imm8
        e.byte(uint8_t(store ? Mesi::M : Mesi::I));
        other(store ? HostEmitter::kNotEqual : HostEmitter::kEqual);
        if (store) {  // words kept decoded are c++'s to change
            e.memory(0x0FB7, kRdx, {kR8, offsetof(Reach, slot)});
            HostAddress slot = field(c.sectorStamps_);
            slot.index = kRdx;
            slot.scale = 2;
            e.memory(0x83, 7, slot);
            e.byte(0);
            other(HostEmitter::kNotEqual);
        }
        // the utlb set's next way, as the hit leaves it
        e.memory(0x8A, kRdx, {kR8, offsetof(Reach, replace)});
        HostAddress replace = field(c.utlbReplace_);
        replace.index = kR9;
        e.memory(0x88, kRdx, replace);
        e.memory(0x0FB6, kR11, {kR8, offsetof(Reach, way)});
        e.move(kRdx, kRax);
        e.withImmediate(4, kRdx, 63);
        e.registers(0x01, kRbx, kR10, 8);
        const HostAddress at{kR10, int32_t(offsetof(CacheLine, data)), kRdx};
        if (store) {
            if (bytes == 4) {
                e.byte(0x0F);  // bswap ecx
                e.byte(0xC9);
            } else if (bytes == 2) {
                e.registers(0xC1, 0, kRcx, 2);  // rol cx, 8
                e.byte(8);
            }
            e.memory(bytes == 1 ? 0x88 : 0x89, kRcx, at, bytes);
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
        // the line its set's newest: the set is within the page
        e.move(kRdx, kRax);
        e.shift(5, kRdx, 3);
        e.withImmediate(4, kRdx, (kCacheSets - 1) << 3);
        HostAddress order = field(c.lru_);
        order.index = kRdx;
        e.memory(0x8D, kRdx, order, 8);
        e.memory(0x38, kR11, {kRdx, 0});  // cmp byte
        toIf(HostEmitter::kNotEqual, c.shared_.touch);
        e.byte(0xC3);
        // a hit not met lately is noted, then made above
        for (unsigned k = 0; k < count; ++k) HostEmitter::land(from[k], e.at);
        stack(true, kFrame);
        e.store(kRax, field(c.slowAddress_));
        e.store(kRcx, field(c.slowValue_));
        e.store(kR11, field(c.slowPlace_));
        self();
        e.move(HostEmitter::kArgument[1], kRax);
        e.set(HostEmitter::kArgument[2], store);
        e.call(reinterpret_cast<const void*>(&hostReach));
        e.move(kRdx, kRax);
        e.load(kRax, field(c.slowAddress_));
        e.load(kRcx, field(c.slowValue_));
        e.load(kR11, field(c.slowPlace_));
        stack(false, kFrame);
        e.registers(0x85, kRdx, kRdx);
        toIf(HostEmitter::kNotEqual, again);
        if (over) HostEmitter::land(over, e.at);
        callPlaced(&hostAccessWord);
        e.load(kRcx, field(c.slowValue_));
        e.load(kRax, field(c.slowAddress_));
        e.byte(0xC3);
    }

    // another page: rax the address, r9 the course there, r10 its clock, rcx the way
    void page() {
        stack(true, kFrame);
        e.store(kRax, field(c.hostPc_));
        e.store(kRcx, field(c.hostWay_));
        e.store(kR9, field(c.hostTarget_), 8);
        e.store(kR10, field(c.hostClock_), 8);
        self();
        e.move(HostEmitter::kArgument[1], kRax);
        e.call(reinterpret_cast<const void*>(&hostPage));
        e.move(kRdx, kRax);
        e.load(kRax, field(c.hostPc_));
        e.load(kRcx, field(c.hostWay_));
        e.load(kR9, field(c.hostTarget_), 8);
        e.load(kR10, field(c.hostClock_), 8);
        stack(false, kFrame);
        e.registers(0x85, kRdx, kRdx);
        e.byte(0xC3);
    }

    // a register's target not the last one's: what followed there from the state now
    void jump() {
        e.load(kRdx, end(1, offsetof(Course::End, after)));
        e.move(kR8, kRax);
        e.shift(5, kR8, 2);
        e.registers(0x31, kRdx, kR8);
        e.withImmediate(4, kR8, kJumps - 1);
        static_assert(sizeof(Course::Next) == 24);
        e.memory(0x8D, kR8, {kR8, 0, kR8, 1}, 8);
        HostAddress jumps = field(c.jumps_);
        jumps.index = kR8;
        jumps.scale = 3;
        e.memory(0x8D, kR8, jumps, 8);
        e.memory(0x3B, kRax, {kR8, offsetof(Course::Next, pc)});
        toIf(HostEmitter::kNotEqual, c.shared_.miss[1]);
        e.memory(0x3B, kRdx, {kR8, offsetof(Course::Next, from)});
        toIf(HostEmitter::kNotEqual, c.shared_.miss[1]);
        e.memory(0x0FB7, kR10, end(1, offsetof(Course::End, clocks)));
        e.registers(0x01, kR13, kR10, 8);
        e.load(kRdx, {kR8, offsetof(Course::Next, from)}, 8);
        e.load(kR9, {kR8, offsetof(Course::Next, course)}, 8);
        e.set(kRcx, 1);
        e.memory(0xFF, 4, target(offsetof(Course, code)));
    }

    void keyed() {
        e.load(kRcx, field(c.hostWay_));
        e.memory(0x8D, kR8, {kRcx, 0, kRcx, 1}, 8);
        HostAddress way = next(0, 0);
        way.index = kR8;
        way.scale = 3;
        e.memory(0x8D, kR8, way, 8);
        e.memory(0x3B, kRax, {kR8, offsetof(Course::Next, pc)});
        toIf(HostEmitter::kNotEqual, c.shared_.missed);
        e.memory(0x0FB7, kR10, {kR8, offsetof(Course::Next, clocks)});
        e.registers(0x01, kR13, kR10, 8);
        e.load(kRdx, {kR8, offsetof(Course::Next, from)}, 8);
        e.load(kR9, {kR8, offsetof(Course::Next, course)}, 8);
        e.memory(0xFF, 4, target(offsetof(Course, code)));
    }
};

// what every block uses, once for the buffer
bool Ppc601::writeHostShared() {
    shared_ = {};
    if (!HostCode::room(kSharedMost)) return false;
    hostEpoch_ = HostCode::epoch();
    uint8_t* const start = HostCode::room(kSharedMost);
    Writer w{{{start}, *this}};
    HostEmitter& e = w.e;
    auto begin = [&] {
        while (reinterpret_cast<uintptr_t>(e.at) & 15) e.byte(0xCC);
        return e.at;
    };
    // in: rbx the registers, rbp the decoded sectors, r12 the block's address, r13 its clock, r14 the
    // words left, r15 its course
    shared_.enter = reinterpret_cast<HostEnter>(begin());
    e.byte(0x53), e.byte(0x55);
    for (uint8_t r : {0x54, 0x55, 0x56, 0x57}) e.byte(0x41), e.byte(r);
    w.stack(true, kFrame);
    e.memory(0x8D, kRbx, {HostEmitter::kArgument[0],
                          int32_t(reinterpret_cast<uint8_t*>(r_.data()) - reinterpret_cast<uint8_t*>(this))}, 8);
    e.move(kRax, HostEmitter::kArgument[1], 8);
    e.set64(kRbp, reinterpret_cast<uint64_t>(decoded_.data()));
    e.load(kR12, w.field(blockPc_));
    e.load(kR13, w.field(blockClock_), 8);
    e.load(kR14, w.field(hostBudget_));
    e.load(kR15, w.field(course_), 8);
    e.byte(0xFF), e.byte(0xE0);  // jmp rax
    // out: ecx why
    shared_.out = begin();
    w.state();
    e.move(kRax, kRcx);
    w.stack(false, kFrame);
    for (uint8_t r : {0x5F, 0x5E, 0x5D, 0x5C}) e.byte(0x41), e.byte(r);
    e.byte(0x5D), e.byte(0x5B), e.byte(0xC3);
    // eax the next address, ecx the way
    shared_.missed = begin();
    e.store(kRax, w.field(hostPc_));
    e.store(kRcx, w.field(hostWay_));
    e.set(kRcx, kHostMiss);
    w.to(shared_.out);
    for (unsigned way = 0; way < shared_.miss.size(); ++way) {
        shared_.miss[way] = begin();
        e.set(kRcx, way);
        w.to(shared_.missed);
    }
    shared_.touch = begin();
    w.touch();
    struct Kind { unsigned bytes; bool store, isSigned; };
    for (const Kind k : {Kind{4, false, false}, {1, false, false}, {2, false, false}, {2, false, true},
                         {4, true, false}, {1, true, false}, {2, true, false}}) {
        shared_.access[hostAccessOf(k.bytes, k.store, k.isSigned)] = begin();
        w.writeAccess(k.bytes, k.store, k.isSigned);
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
    w.callPlaced(&hostWord);
    e.byte(0xC3);
    shared_.page = begin();
    w.page();
    shared_.jump = begin();
    w.jump();
    shared_.keyed = begin();
    w.keyed();
    HostCode::written(start, size_t(e.at - start));
    // no block has code in this buffer
    for (Block& b : blocks_) {
        b.body = nullptr;
        for (Course& c : b.courses) c.code = shared_.missed;
    }
    return true;
}

bool Ppc601::hostReady() { return HostCode::available() && (hostEpoch_ == HostCode::epoch() || writeHostShared()); }

void Ppc601::writeHostBlock(Block& b) {
    const uint64_t epoch = hostEpoch_;
    b.heat = 0;
    uint8_t* const start = HostCode::room(kBlockMost);
    if (!start || HostCode::epoch() != epoch) return;  // emptied: hostReady() begins again
    Writer w{{{start}, *this}};
    HostEmitter& e = w.e;
    const uint32_t physical = b.sector->base + uint32_t(b.ops - b.sector->ops.data()) * 4;
    w.set = (physical >> 6) & (kCacheSets - 1);
    // from another block: eax the address, rcx the way, rdx the state and stamp, r9 the course, r10 its clock
    uint8_t* refused[8] = {};
    unsigned count = 0;
    auto refuse = [&](uint8_t condition) { refused[count++] = e.jumpIf(condition); };
    e.withImmediate(5, kR14, b.words);
    refuse(HostEmitter::kBelow);
    e.memory(0x0FB7, kR8, Writer::target(offsetof(Course, lastBegins)));
    e.registers(0x01, kR10, kR8, 8);
    e.memory(0x3B, kR8, w.field(hostLimit_), 8);
    refuse(HostEmitter::kNotBelow);
    e.memory(0x3B, kRdx, Writer::target(offsetof(Course, from)), 8);
    refuse(HostEmitter::kNotEqual);
    e.load(kR8, Writer::target(offsetof(Course, slot)));
    e.registers(0xC1, 5, kRdx, 8);
    e.byte(32);
    HostAddress slot = w.field(sectorStamps_);
    slot.index = kR8;
    slot.scale = 2;
    e.memory(0x3B, kRdx, slot);
    refuse(HostEmitter::kNotEqual);
    e.memory(0x3B, kRdx, {kRbp, int32_t(reinterpret_cast<const uint8_t*>(&b.sector->stamp) -
                                        reinterpret_cast<const uint8_t*>(decoded_.data()))});
    refuse(HostEmitter::kNotEqual);
    if (b.floats) {  // the precise modes time these another way
        e.memory(0xF7, 0, w.field(msr_));
        e.u32(kFloatModes);
        refuse(HostEmitter::kNotEqual);
    }
    e.move(kR8, kRax);
    e.registers(0x31, kR12, kR8);
    e.withImmediate(7, kR8, kPageOffset + 1);
    uint8_t* const elsewhere = e.jumpIf(HostEmitter::kNotBelow);
    uint8_t* const here = e.at;
    e.load(kRdx, Writer::target(offsetof(Course, page)));
    e.memory(0x3B, kRdx, w.field(fetchPagePhysical_));
    refuse(HostEmitter::kNotEqual);
    e.move(kR12, kRax);
    e.move(kR13, kR10, 8);
    e.move(kR15, kR9, 8);
    uint8_t* const body = e.at;
    w.refetch();
    const unsigned plain = b.words - unsigned(b.keyed);
    for (unsigned i = 0; i < plain; ++i) w.word(b.ops[i], i, i + 1 == b.words);
    const TimingOp& last = b.ops[b.words - 1];
    if (!b.keyed) {
        w.after(b.words);
        w.leave(0);
    } else if (last.isBranch()) {
        w.branch(last.word, b.words);
    } else {
        w.multiply(last, b.words);
    }
    HostEmitter::land(elsewhere, e.at);
    w.callShared(shared_.page);
    w.toIf(HostEmitter::kNotEqual, here);
    for (unsigned k = 0; k < count; ++k) HostEmitter::land(refused[k], e.at);
    e.withImmediate(0, kR14, b.words);
    w.to(shared_.missed);
    w.writeCold();
    HostCode::written(start, size_t(e.at - start));
    b.code = start;
    b.body = body;
    for (Course& c : b.courses) c.code = start;
}

// from this block on, as far as the code goes by itself
uint32_t Ppc601::hostRun(Course& c, const Block& b, uint32_t budget, uint64_t untilCycles) {
    hostMark_ = budget;
    hostBudget_ = budget - b.words;
    hostLimit_ = untilCycles;
    course_ = &c;
    blockPc_ = pc_;
    blockClock_ = timing_.clock;
    return shared_.enter(this, b.body);
}

}  // namespace happymac
