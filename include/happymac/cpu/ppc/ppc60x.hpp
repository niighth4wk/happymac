// ppc60x.hpp - what the powerpc 603 and 604 cores share; a model gives each its own sizes and timing
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD rev. 1, "603UM"),
// with appendix C, the PowerPC 603 supplement; PowerPC 604 RISC Microprocessor User's Manual
// (MPC604UM/AD, "604UM"); PowerPC Microprocessor Family: The Programming Environments (32-bit) ("PEM")

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "happymac/cpu/ppc/backside_cache.hpp"
#include "happymac/cpu/ppc/ppc_processor.hpp"

namespace happymac {

namespace ppc { struct FloatOutcome; }

// machine state register bits; IBM numbering (603UM table 4-5, 604UM table 4-3)
namespace msr60x {
constexpr uint32_t bit(unsigned n) { return 1u << (31 - n); }
inline constexpr uint32_t kPOW = bit(13), kTGPR = bit(14), kILE = bit(15), kEE = bit(16), kPR = bit(17),
                          kFP = bit(18), kME = bit(19), kFE0 = bit(20), kSE = bit(21), kBE = bit(22),
                          kFE1 = bit(23), kIP = bit(25), kIR = bit(26), kDR = bit(27), kPM = bit(29),
                          kRI = bit(30), kLE = bit(31);
// after a hard reset (603UM table 4-8)
inline constexpr uint32_t kHardReset = kIP;
// what an exception keeps: ILE, ME and IP (603UM table 4-7)
inline constexpr uint32_t kKeptByException = kILE | kME | kIP;
// the bits srr1 takes from the msr: 5-9 and 16-31 (603UM 4.2.2)
inline constexpr uint32_t kSaved = 0x07C0FFFFu;
}  // namespace msr60x

// exception vector offsets (603UM table 4-2, 604UM table 4-2)
enum class Ppc60xVector : uint32_t {
    SystemReset = 0x00100,
    MachineCheck = 0x00200,
    DataStorage = 0x00300,
    InstructionStorage = 0x00400,
    External = 0x00500,
    Alignment = 0x00600,
    Program = 0x00700,
    FloatingPointUnavailable = 0x00800,
    Decrementer = 0x00900,
    SystemCall = 0x00C00,
    Trace = 0x00D00,
    PerformanceMonitor = 0x00F00,
    InstructionTlbMiss = 0x01000,
    DataLoadTlbMiss = 0x01100,
    DataStoreTlbMiss = 0x01200,
    InstructionBreakpoint = 0x01300,
    SystemManagement = 0x01400,
};

// the least recently used of four, first in two-bit fields; after one is used it is last
constexpr uint8_t lruAfter(uint8_t order, unsigned way) {
    unsigned out = 0, at = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned w = (order >> (2 * i)) & 3u;
        if (w != way) out |= w << (2 * at++);
    }
    return uint8_t(out | way << 6);
}
inline constexpr auto kLruAfter = [] {
    std::array<std::array<uint8_t, 4>, 256> t{};
    for (unsigned order = 0; order < 256; ++order)
        for (unsigned way = 0; way < 4; ++way) t[order][way] = lruAfter(uint8_t(order), way);
    return t;
}();

// the 750's seven tree bits for eight ways: each points away from the way last used (750UM table 3-3)
constexpr uint8_t treeAfter(unsigned bits, unsigned way) {
    const unsigned half = way >> 2, pair = way >> 1;
    auto put = [&](unsigned at, bool on) { bits = (bits & ~(1u << at)) | unsigned(on) << at; };
    put(0, half == 0);
    put(1 + half, (pair & 1u) == 0);
    put(3 + pair, (way & 1u) == 0);
    return uint8_t(bits);
}
constexpr uint8_t treeVictim(unsigned bits) {
    const unsigned half = bits & 1u, pair = half * 2 + (bits >> (1 + half) & 1u);
    return uint8_t(pair * 2 + (bits >> (3 + pair) & 1u));
}
// the ways from the one replaced next, each branch of the tree from the side it points to: turned
// about so, two trees that replace alike look alike
constexpr uint8_t treeWay(unsigned bits, unsigned k) {
    const unsigned half = (bits ^ k >> 2) & 1u, pair = half * 2 + ((bits >> (1 + half) ^ k >> 1) & 1u);
    return uint8_t(pair * 2 + ((bits >> (3 + pair) ^ k) & 1u));
}
inline constexpr auto kTreeAfter = [] {
    std::array<std::array<uint8_t, 8>, 128> t{};
    for (unsigned bits = 0; bits < 128; ++bits)
        for (unsigned way = 0; way < 8; ++way) t[bits][way] = treeAfter(bits, way);
    return t;
}();

// a powerpc 603, 604 or 750: instructions, two mmus, two caches, pipeline timing
template <class Model>
class Ppc60x final : public PpcProcessor {
public:
    Ppc60x();
    static constexpr bool k604 = Model::k604, k604e = Model::k604e, k603e = Model::k603e, k603ev = Model::k603ev, k750 = Model::k750;
    // the 604 and 750 search the page table themselves, and count events
    static constexpr bool kSearches = k604 || k750;
    // misaligned little-endian accesses in hardware (604eUM 2.2.4, 750UM 2.3.4.3.7, 603eUM 1.3.1.2)
    static constexpr bool kMisalignedLittle = k604e || k603ev || k750;

    void attachBus(Bus bus) { bus_ = std::move(bus); }
    // the time base and decrementer step once every four bus clocks (603UM 2.1.1)
    void setClocksPerTimeBase(uint32_t clocks);

    // HRESET: registers as table 4-8, then fetch from $FFF0_0100
    void hardReset();
    // SRESET: the system reset exception, everything else kept (603UM 4.5.1.2)
    void softReset();
    // up to `instructions`, ending at untilCycles or once the board is touched
    uint64_t run(uint64_t instructions, uint64_t untilCycles);
    void step();
    // the clocks taken when the last instruction began
    uint64_t stepCycles() const { return stepClock_; }
    uint64_t stepsThisRun() const { return stepsThisRun_; }
    // the board held the processor for its bus tenures
    void stall(uint64_t clocks);
    // the clock at which the decrementer next requests an exception
    uint64_t decrementerAt() const;
    // the experimental faster processor: a clock an instruction, no waits for the pipeline
    void setFaster(bool on);
    bool faster() const { return faster_; }
    // the experimental estimated timing: blocks take a fixed count of clocks, and no cache is modelled
    void setEstimated(bool on);
    bool estimated() const { return estimated_; }
    uint64_t estimatedInstructions() const { return estimatedRan_; }  // run by that mode's code
    // the 750's sram, before power-on
    void fitBacksideCache(size_t bytes) requires(Model::k750) { l2_.fit(bytes); }
    const BacksideCache& backsideCache() const requires(Model::k750) { return l2_; }

    // --- pins ---
    // INT (603UM 4.5.5)
    void setExternalInterrupt(bool asserted) { externalInterrupt_ = asserted; }
    // PLL_CFG0-3, which hid1 shows on a 603e (603UM table 2-3)
    // another part of the same core: its version register
    void setVersion(uint32_t pvr) { version_ = pvr; }
    void setClockConfiguration(unsigned pins) { hid1_ = uint32_t(pins & 15u) << 28; }
    // another master's transfer, snooped by the data cache (603UM 3.6.7)
    void snoop(uint32_t physical, unsigned bytes, bool write);

    // --- state ---
    State state() const override { return state_; }
    const std::string& stopReason() const override { return stopReason_; }
    uint32_t pc() const override { return pc_; }
    void setPc(uint32_t pc) { pc_ = pc; fetchLine_ = nullptr; }
    uint32_t gpr(unsigned n) const override { return r_[n & 31]; }
    void setGpr(unsigned n, uint32_t v) { r_[n & 31] = v; }
    uint32_t cr() const override { return cr_; }
    uint32_t xer() const override { return xer_; }
    uint32_t lr() const override { return lr_; }
    uint32_t ctr() const override { return ctr_; }
    uint32_t msr() const override { return msr_; }
    void setMsr(uint32_t v);
    uint32_t srr0() const override { return srr0_; }
    uint32_t srr1() const override { return srr1_; }
    uint32_t segment(unsigned n) const override { return sr_[n & 15]; }
    void setSegment(unsigned n, uint32_t v) {
        if (direct_ && sr_[n & 15] == v) return;
        sr_[n & 15] = v;
        forgetTranslations();
    }
    bool reservation() const override { return reserved_; }
    uint64_t fpr(unsigned n) const override { return f_[n & 31]; }
    uint32_t fpscr() const override { return fpscr_; }
    uint32_t spr(unsigned n) const override;
    void setSpr(unsigned n, uint32_t v);
    uint64_t instructions() const override { return instructions_; }
    uint64_t cycles() const override { return t_.clock; }
    uint64_t idleInstructions() const override { return idle_.repeated; }
    uint64_t stateHash() const override;
    uint64_t replacementHash() const;  // the caches' and tlbs' next victims
    void setIdlePasses(bool on) { idleOn_ = on; }
    // runs of words with their timing remembered (exact); off to compare against
    void setBlocks(bool on) { blocksOn_ = on; }
    // blocks run often become host code (exact too)
    void setTranslated(bool on) { codeOn_ = on; }
    // whether translated blocks go on to one another
    void setChained(bool on) { nodesOn_ = on; }

    // --- instruments ---
    static std::string disassemble(uint32_t word, uint32_t address);
    std::string textOf(uint32_t word, uint32_t address) const override { return disassemble(word, address); }
    bool lookUp(uint32_t ea, uint32_t& physical, bool translated = false) override;
    void overlayCache(uint32_t physical, unsigned count, uint8_t* bytes) const override;
    void memoryWritten(uint32_t physical, unsigned bytes) override;
    void onInstruction(std::function<void(uint32_t, uint32_t)> f) override { trace_ = std::move(f); }
    void setInstructionHook(bool on) override { hookOn_ = on; }
    void onException(std::function<void(uint32_t, uint32_t, uint32_t)> f) override { exceptionTrace_ = std::move(f); }

    // --- special-purpose register numbers (603UM figure 2-1) ---
    static constexpr unsigned kSprXer = 1, kSprLr = 8, kSprCtr = 9, kSprDsisr = 18, kSprDar = 19, kSprDec = 22,
                              kSprSdr1 = 25, kSprSrr0 = 26, kSprSrr1 = 27, kSprSprg0 = 272, kSprEar = 282,
                              kSprTbl = 284, kSprTbu = 285, kSprPvr = 287, kSprIbat0u = 528, kSprDbat0u = 536,
                              kSprDmiss = 976, kSprDcmp = 977, kSprHash1 = 978, kSprHash2 = 979,
                              kSprImiss = 980, kSprIcmp = 981, kSprRpa = 982, kSprHid0 = 1008, kSprHid1 = 1009,
                              kSprIabr = 1010,
                              // the 604's own (604UM figure 2-1)
                              kSprMmcr0 = 952, kSprPmc1 = 953, kSprPmc2 = 954, kSprSia = 955, kSprSda = 959,
                              kSprMmcr1 = 956, kSprPmc3 = 957, kSprPmc4 = 958,  // the 604e's
                              // the 750's: a user's copies, its second-level cache, fetch throttle and thermometer
                              kSprUmmcr0 = 936, kSprUsda = 943, kSprL2cr = 1017, kSprIctc = 1019, kSprThrm1 = 1020,
                              kSprThrm3 = 1022,
                              kSprDabr = 1013, kSprPir = 1023;
    static constexpr uint32_t kPvr = Model::kPvr;
    static constexpr uint32_t kResetFetch = 0xFFF00100u;  // 603UM 4.5.1
    static constexpr uint32_t kLineBytes = 32;

private:
    struct Abort {};  // an instruction ended in an exception or a stop

    // --- decode: each word's code and timing, found once ---
    using Run = void (*)(Ppc60x&, uint32_t);
    // system: the 603's system register unit, the 604's multiple-cycle integer unit;
    // condition: what the 604's branch unit runs that is no branch
    enum class Unit : uint8_t { Integer, Load, Float, System, Branch, Condition };
    enum Flags : uint8_t {
        kSerial = 1,          // completion serialized (603UM 6.3.3.2)
        kDispatchSerial = 2,  // and nothing dispatched until it retires
        kRefetch = 4,         // and the queue fetched again
        kAlone = 8,           // retires only from the last completion entry
        kMultiply = 16,       // its clocks go by rB (multiplyClocks)
        kEither = 32,         // the 603e's system register unit may take it
        // the 604's
        kEarly = 32,    // completes in its last execute cycle (604UM 6.2.1.1.4)
        kCrLate = 64,   // cr a cycle after the register (604UM 6.7)
        kUnpiped = 128  // waits for the unit to empty (604UM table 6-2)
    };
    // registers the scoreboard follows: the gprs, one always ready, then cr, xer, lr, ctr, fprs
    static constexpr uint8_t kNone = 32, kCr = 33, kXer = 34, kLr = 35, kCtr = 36, kFpr = 40;
    static constexpr uint8_t kCrField = 72;  // the 604 renames each cr field (604UM 6.4.6.1)
    static constexpr unsigned kTracked = Model::kTracked;
    struct Op {
        uint32_t word = 0;
        uint32_t kind = 0;  // the number its timing goes by: alike for words timed alike
        Run run = nullptr;
        Unit unit = Unit::Integer;
        uint8_t latency = 1, throughput = 1, flags = 0;
        std::array<uint8_t, 4> from{kNone, kNone, kNone, kNone};
        std::array<uint8_t, 3> to{kNone, kNone, kNone};
    };
    static constexpr unsigned kOps = 8192;
    static Op decode(uint32_t w);
    static void retime(Op& op, uint32_t w);  // the model's own unit and clocks for a decoded word
    uint32_t kindOf(const Op& op);
    static Op decode19(uint32_t w);
    static Op decode31(uint32_t w);
    static Op decodeFloat(uint32_t w);
    static Op illegalOp();
    template <unsigned Bytes, bool Signed, bool Update, bool Indexed> static Op loadOp(uint32_t w);
    template <unsigned Bytes, bool Update, bool Indexed> static Op storeOp(uint32_t w);
    template <unsigned Kind, bool Update, bool Indexed> static Op floatMemoryOp(uint32_t w);
    // (rA|0) + d or rB; an update form's rA is always a register
    template <bool Update, bool Indexed> uint32_t address(uint32_t w) const {
        const unsigned a = (w >> 16) & 31;
        return (Update || a ? r_[a] : 0u) + (Indexed ? r_[(w >> 11) & 31] : uint32_t(int32_t(int16_t(w))));
    }
    const Op& opFor(uint32_t w) {
        Op& op = ops_[(w ^ (w >> 13) ^ (w >> 21)) & (kOps - 1)];
        if (op.word != w || !op.run) {
            op = decode(w);
            retime(op, w);
            op.kind = kindOf(op);
        }
        return op;
    }

    // --- results ---
    void setCrField(unsigned field, unsigned bits) {
        const unsigned shift = 28 - 4 * field;
        cr_ = (cr_ & ~(0xFu << shift)) | ((bits & 0xFu) << shift);
    }
    void setCr0(uint32_t v) { setCrField(0, (v >> 31 ? 8u : v ? 4u : 2u) | (xer_ >> 31)); }
    void setCarry(bool on) { xer_ = on ? xer_ | kCa : xer_ & ~kCa; }
    void setOverflow(bool on) { xer_ = on ? xer_ | kSo | kOv : xer_ & ~kOv; }
    uint32_t carry() const { return (xer_ & kCa) ? 1u : 0u; }
    static constexpr uint32_t kSo = 1u << 31, kOv = 1u << 30, kCa = 1u << 29;
    void addForm(uint32_t w, uint32_t x, uint32_t y, uint32_t carryIn, bool setsCa);
    void logic(uint32_t w, uint32_t v) { r_[(w >> 16) & 31] = v; if (w & 1) setCr0(v); }
    void divide(uint32_t w, bool isSigned);
    void trapIf(uint32_t w, uint32_t a, uint32_t b);
    bool conditionPasses(unsigned bo, unsigned bi);
    void branchTo(uint32_t w, uint32_t target, bool taken);

    // --- floating point ---
    void requireFloat() { if (!(msr_ & msr60x::kFP)) raise(Ppc60xVector::FloatingPointUnavailable, pc_, 0); }
    void setFpscr(uint32_t v, uint32_t before);
    void finishFloat(uint32_t w, const ppc::FloatOutcome& o);
    void floatControl(uint32_t w);
    void floatEstimate(uint32_t w, bool reciprocal);
    void checkFloatEnabledByMsr();
    void setCr1() { setCrField(1, fpscr_ >> 28); }

    // --- memory ---
    bool littleEndian() const { return (msr_ & msr60x::kLE) != 0; }
    uint32_t load(uint32_t ea, unsigned bytes);
    void store(uint32_t ea, unsigned bytes, uint32_t v);
    // one aligned access; false once a tlb miss has left the word
    bool loadWord(uint32_t ea, unsigned bytes, uint32_t& v);
    bool storeWord(uint32_t ea, unsigned bytes, uint32_t v);
    uint64_t loadDouble(uint32_t ea);
    void storeDouble(uint32_t ea, uint64_t v);
    void loadString(uint32_t w, uint32_t ea, unsigned count);
    void storeString(uint32_t w, uint32_t ea, unsigned count);
    void checkFloatAccess(uint32_t ea, unsigned bytes);
    enum class Access { Load, Store };
    struct Where {
        uint32_t physical = 0;
        uint32_t wimg = 0;
    };
    template <bool Quiet = false> Where translateData(uint32_t ea, Access access);
    // quiet: a tlb miss sets left_ instead of throwing
    template <bool Quiet = false> Where translateDataSlowly(uint32_t ea, Access access);
    uint64_t readData(Where at, unsigned bytes);
    void writeData(Where at, unsigned bytes, uint64_t v);
    void cacheControl(uint32_t w, uint32_t ea);
    uint64_t busRead(uint32_t physical, unsigned bytes);
    void busWrite(uint32_t physical, unsigned bytes, uint64_t v);
    [[noreturn]] void directStore(uint32_t ea, unsigned bytes);
    void refuseDirectStore(uint32_t ea, bool write);

    // --- translation (603UM ch. 5, 604UM ch. 5): two-way sets each for instructions and data ---
    struct TlbEntry {
        bool valid = false;
        uint32_t vsid = 0;
        uint32_t tag = 0;    // ea4 to the bit above the set's
        uint32_t word1 = 0;  // rpn, c, wimg, pp
        bool operator==(const TlbEntry&) const = default;
    };
    static constexpr unsigned kTlbSets = Model::kTlbSets, kTlbWays = 2;
    static unsigned tlbSet(uint32_t ea) { return (ea >> 12) & (kTlbSets - 1); }
    static uint32_t tlbTag(uint32_t ea) { return (ea & 0x0FFFFFFFu) >> 12 >> Model::kTlbSetBits; }
    struct Tlb {
        std::array<std::array<TlbEntry, kTlbWays>, kTlbSets> sets{};
        std::array<uint8_t, kTlbSets> oldest{};  // the way least recently used
        // the emulator's own: a set's stamp moves when an entry of it changes; the last stands for no entry
        std::array<uint32_t, kTlbSets + 1> stamps{};
    };
    static constexpr uint8_t kNoSet = uint8_t(kTlbSets);
    static bool matchBat(const std::array<uint32_t, 8>& bats, uint32_t ea, bool user, uint32_t& physical, uint32_t& lower);
    void tlbMiss(uint32_t ea, bool fetch, bool isLoad, unsigned way);
    void loadTlb(Tlb& tlb, uint32_t ea, uint32_t compare);
    unsigned searchTable(Tlb& tlb, uint32_t ea, bool store);
    uint32_t hashAddress(uint32_t vsid, uint32_t ea, bool secondary) const;
    uint32_t translateFetch(uint32_t ea, uint32_t& wimg);
    // a segment, a bat or a cache's enable changed: nothing kept holds
    void forgetTranslations();
    // the mode's own number: what was kept in one holds again when it comes back
    void translateAnew() {
        translations_ = translationsBase_ | (msr_ & msr60x::kIR ? 1u : 0u) | (msr_ & msr60x::kDR ? 2u : 0u) |
                        (msr_ & msr60x::kPR ? 4u : 0u) | (littleEndian() ? 8u : 0u);
        fetchLine_ = nullptr;
        fetchPageValid_ = false;
    }
    void tlbChanged(Tlb& tlb, unsigned set) {
        ++tlb.stamps[set];
        ++contents_;
        fetchLine_ = nullptr;
        fetchPageValid_ = false;
    }

    // --- the caches (603UM C.1.5, 604UM 3.1): 128 sets of 32-byte blocks each ---
    enum class Mei : uint8_t { I, E, M, S };  // only the 604 shares
    struct Line {
        uint32_t tag = ~0u;
        Mei state = Mei::I;
        alignas(8) std::array<uint8_t, kLineBytes> data{};
    };
    static constexpr unsigned kSets = Model::kSets, kWays = Model::kWays;
    static unsigned setOf(uint32_t physical) { return (physical >> 5) & (kSets - 1); }
    struct Cache {
        std::array<std::array<Line, kWays>, kSets> sets{};
        std::array<uint8_t, kSets> oldest{};  // of two the way itself, of four their order, of eight a tree
        void use(unsigned set, unsigned way) {
            if constexpr (kWays == 2) oldest[set] = uint8_t(way ^ 1u);
            else if constexpr (kWays == 4) oldest[set] = kLruAfter[oldest[set]][way];
            else oldest[set] = kTreeAfter[oldest[set]][way];
        }
        unsigned victim(unsigned set) const {
            if constexpr (kWays == 8) {
                // an invalid way first (750UM 3.5.1)
                for (unsigned w = 0; w < kWays; ++w)
                    if (sets[set][w].state == Mei::I) return w;
                return treeVictim(oldest[set]);
            }
            return kWays == 2 ? oldest[set] : oldest[set] & 3u;
        }
        // a20-a26 the set, pa0-pa19 the tag (603UM C.1.5)
        Line* find(uint32_t physical, unsigned& way) {
            auto& set = sets[(physical >> 5) & (kSets - 1)];
            const uint32_t tag = physical >> 12;
            for (way = 0; way < kWays; ++way)
                if (set[way].tag == tag && set[way].state != Mei::I) return &set[way];
            return nullptr;
        }
        void invalidate();
    };
    void fillLine(Line& line, uint32_t physical, bool fetch);
    void fillFromBoard(Line& line, uint32_t physical, bool fetch);
    void castOut(const Line& line, uint32_t base);
    void flushBeyond(uint32_t base, bool keep);
    void waitForL2();
    void pushLine(const Line& line, uint32_t base);
    void leaveCache(uint32_t physical);
    void announce(uint32_t physical);
    void touchBlock(uint32_t ea);
    uint32_t fetch();
    const Op& fetchOp(uint32_t& w);
    bool fetchHeld();
    void holdLine(const Line& line, uint32_t physical, unsigned set, unsigned way);
    uint32_t fetchSlowly(uint32_t physical, uint32_t wimg);

    // --- exceptions ---
    // the exception itself; left_ tells who called that the word is over
    void enter(Ppc60xVector v, uint32_t srr0, uint32_t srr1Bits);
    [[noreturn]] void raise(Ppc60xVector v, uint32_t srr0, uint32_t srr1Bits) {
        enter(v, srr0, srr1Bits);
        throw Abort{};
    }
    // the common ones without a c++ throw, which costs microseconds
    void leave(Ppc60xVector v, uint32_t srr0, uint32_t srr1Bits) {
        enter(v, srr0, srr1Bits);
        left_ = true;
    }
    bool left_ = false;  // an exception ended the word: whoever runs words looks, and clears it
    [[noreturn]] void program(uint32_t bits) { raise(Ppc60xVector::Program, pc_, bits); }
    [[noreturn]] void illegal() { program(kIllegal); }
    [[noreturn]] void alignment(uint32_t ea);
    [[noreturn]] void dataStorage(uint32_t ea, uint32_t bits, bool write);
    void noteDataStorage(uint32_t ea, uint32_t bits, bool write);
    [[noreturn]] void transferError();
    [[noreturn]] void notBuilt(const std::string& what);
    void checkDataBreakpoint(uint32_t ea, Access access);
    uint32_t traceBits(uint32_t w, bool taken) const;
    void supervisor() { if (msr_ & msr60x::kPR) program(kPrivileged); }
    // srr1's program exception bits (PEM table 6-9)
    static constexpr uint32_t kFloatEnabled = 1u << 20, kIllegal = 1u << 19, kPrivileged = 1u << 18,
                              kTrap = 1u << 17, kNextAddress = 1u << 16;
    static constexpr uint32_t kMsrImplemented =
        msr60x::kPOW | (kSearches ? msr60x::kPM : msr60x::kTGPR) | msr60x::kILE | msr60x::kEE | msr60x::kPR | msr60x::kFP | msr60x::kME |
        msr60x::kFE0 | msr60x::kSE | msr60x::kBE | msr60x::kFE1 | msr60x::kIP | msr60x::kIR | msr60x::kDR |
        msr60x::kRI | msr60x::kLE;
    void enterPowerMode();
    static bool readable(unsigned n);
    static bool writable(unsigned n);
    void setHid0(uint32_t v);
    void setPerformanceMonitor(unsigned n, uint32_t v);
    uint32_t performanceCount(unsigned n) const;
    void moveFromSpr(uint32_t w);
    void moveToSpr(uint32_t w);

    // --- time base and decrementer, from the processor's own clock ---
    uint64_t timeBase() const { return t_.clock / clocksPerTick_ + timeBaseOffset_; }
    void setTimeBase(uint64_t v) { timeBaseOffset_ = v - t_.clock / clocksPerTick_; }
    uint32_t decrementer() const { return decrementerOffset_ - uint32_t(t_.clock / clocksPerTick_); }
    void setDecrementer(uint32_t v);
    void findDecrementerRequest();

    // --- timing (603UM ch. 6, 604UM ch. 6): when each stage and register is next free, in clocks ---
    using Timing = typename Model::Timing;
    Timing t_;
    void timeOp(const Op& op, uint32_t w);
    unsigned multiplyClocks(uint32_t w) const;
    // key: whether the branch at pc was taken, and what the fetcher had guessed
    unsigned branchKey(uint32_t w, bool taken);
    void timeBranch(const Op& op, uint32_t w, unsigned key);
    void settle(uint64_t at);  // every stage free no sooner than `at`
    void settleTiming(uint64_t at);
    void touchBoard() {
        ++idleChanges_;
        reachBoard();
    }
    void reachBoard() {
        if (boardTouched_) return;
        boardTouched_ = true;
        if (inBlock_) leaveBlock();
        if (bus_.sync) bus_.sync();
    }

    Bus bus_;
    State state_ = State::Running;
    std::string stopReason_;
    // what the host code reads most, near the registers for its short offsets
    struct Pace;
    uint64_t blockClock_ = 0;
    uint64_t contents_ = 0;  // moves with every change to the caches, the tlbs and the branch tables
    const Pace* pace_ = nullptr;  // the running node's
    uint32_t chainKey_ = 0;
    uint32_t translations_ = 16, translationsBase_ = 16;  // a kept translation holds only under its number
    uint32_t pc_ = kResetFetch, nextPc_ = 0, word_ = 0;
    uint32_t cr_ = 0, xer_ = 0, lr_ = 0, ctr_ = 0, msr_ = msr60x::kHardReset;
    std::array<uint32_t, 32> r_{};
    std::array<uint32_t, 4> hidden_{};  // the other copy of r0-r3 (msr[tgpr])
    std::array<uint64_t, 32> f_{};
    uint32_t fpscr_ = 0, floatEnabled_ = 0;
    uint32_t srr0_ = 0, srr1_ = 0, dsisr_ = 0, dar_ = 0, sdr1_ = 0, ear_ = 0, hid0_ = 0, hid1_ = 0, iabr_ = 0, version_ = kPvr;
    uint32_t dmiss_ = 0, dcmp_ = 0, hash1_ = 0, hash2_ = 0, imiss_ = 0, icmp_ = 0, rpa_ = 0;
    // the 604's: breakpoint, identity and performance monitor
    uint32_t dabr_ = 0, pir_ = 0, mmcr0_ = 0, mmcr1_ = 0, sia_ = 0, sda_ = 0;
    static constexpr unsigned kCounters = Model::kCounters;
    std::array<uint32_t, kCounters> pmc_{};  // as they stood at pmcFrom_
    std::array<uint64_t, kCounters> pmcFrom_{};
    struct Notes;
    uint32_t eventOf(unsigned counter) const;
    // the 750's own
    struct NoL2 {};
    std::conditional_t<k750, BacksideCache, NoL2> l2_;
    uint64_t l2BusyUntil_ = 0;  // a global invalidate's end
    uint32_t l2Wait_ = 0;       // clocks the word now running waits for the sram
    uint32_t ictc_ = 0;
    std::array<uint32_t, 3> thrm_{};
    uint32_t sprOf750(unsigned n) const;
    uint32_t amountOf750(unsigned counter, uint32_t event, const Op& op, uint32_t w, const Notes& was, bool completed, uint32_t clocks,
                         uint32_t edges, bool late) const;
    static int counterOf(unsigned spr);  // -1 for none
    // what the 604's counters may count, noted as it happens
    struct Notes {
        uint32_t fetchMisses = 0, dataMisses = 0, itlbMisses = 0, dtlbMisses = 0, mispredicted = 0, targetHits = 0;
        uint32_t l2Hits = 0, l2FetchMisses = 0, l2DataMisses = 0, l2Castouts = 0, castOuts = 0;
        uint32_t snoops = 0, snoopHits = 0, stored = 0;
        uint32_t missed = 0, missClocks = 0;  // an instruction's own misses, table searches left out
    };
    Notes notes_;
    uint32_t operand_ = 0;       // the last operand's address while accessesWatched_
    unsigned unitUsed_ = 0;      // the unit the last timed word went to
    unsigned lateBy_ = 0;        // the stage that put the fetcher right after the last timed branch
    bool monitored_ = false;     // each instruction's events are counted
    bool raised_ = false;        // the word ended in an exception
    bool monitorSignalled_ = false, monitorRequest_ = false;
    bool accessesWatched_ = false;  // a data breakpoint, or the monitor
    void watchAccesses();
    void stepOnce();
    void countedStep();
    void countEvents(const Op& op, uint32_t w, uint32_t pc, uint32_t msr, uint64_t timeBaseWas, const Notes& was, bool completed);
    typename Model::Predictor predictor_;
    std::array<uint32_t, 4> sprg_{};
    std::array<uint32_t, 8> ibat_{}, dbat_{};  // upper, lower, four times
    std::array<uint32_t, 16> sr_{};
    Tlb itlb_, dtlb_;
    Cache icache_, dcache_;
    bool reserved_ = false;
    uint32_t reservedLine_ = 0;
    bool externalInterrupt_ = false, decrementerRequest_ = false;
    bool sleeping_ = false;  // doze, nap or sleep, until an interrupt (603UM 9.2)
    uint32_t clocksPerTick_ = 8;
    uint64_t timeBaseOffset_ = 0, decrementerClock_ = ~0ull;
    uint32_t decrementerOffset_ = 0xFFFFFFFFu;

    // --- the emulator's own ---
    bool faster_ = false;
    struct Page {
        uint32_t page = ~0u, translations = 0, stamp = 0;
        uint32_t physical = 0;
        uint8_t wimg = 0, set = 0, way = 0;
        bool loads = false, stores = false, paged = false;
    };
    static constexpr unsigned kPages = 64;
    std::array<Page, kPages> pages_{};
    bool fetchPageValid_ = false, fetchPaged_ = false;
    uint32_t fetchPage_ = 0, fetchPhysical_ = 0, fetchWimg_ = 0;
    uint8_t fetchSet_ = 0, fetchWay_ = 0;
    static constexpr unsigned kFetchPages = 32;
    std::array<Page, kFetchPages> fetchPages_{};  // as pages_, for fetches that raise nothing
    bool recallFetchPage();
    const uint8_t* fetchLine_ = nullptr;  // the block the last fetch read
    uint32_t fetchLineAt_ = 0;            // its effective address
    std::array<Op, kOps> ops_{};
    uint64_t instructions_ = 0, stepClock_ = 0, stepsThisRun_ = 0, stepsBefore_ = 0;  // before: in the runs already over
    bool boardTouched_ = false;

    // --- runs of words, their timing remembered (ppc60x_blocks.hpp) ---
    // the pipeline relative to its clock, numbered: t_ but for its clock may be stale while pipe_ is known
    struct Pipe {
        std::array<int16_t, Model::kPipeWords> v{};
    };
    static Pipe pipeOf(const Timing& t);
    uint32_t pipeId();
    void findPipe();
    void loadTiming();
    void forgetPipes();
    std::vector<Pipe> pipes_;
    std::vector<uint32_t> pipeSlots_;
    uint32_t pipeBase_ = 1, pipe_ = 0;  // 0 names no state
    bool pipeKnown_ = false, timingStale_ = false;
    struct Settled {
        uint32_t from = 0, to = 0;
        uint64_t by = 0;
    };
    std::vector<Settled> settled_;
    using HostBlock = uint32_t (*)(Ppc60x*);  // 0, or the word that ended the run plus one
    // what a run of words did from one state: the clocks to each word's end, and the state there
    static constexpr unsigned kLineWords = kLineBytes / 4, kCourses = Model::kCourses;
    struct alignas(64) Course {  // a line of the host's cache
        static constexpr unsigned kOutcomes = 4;
        uint32_t after = 0;
        uint32_t next = 0, nextCourse = 0;      // the block it went on to last, and its course
        uint16_t lastBegins = 0, bodyEnds = 0;  // clocks from the block's: the last word, and all but a branch
        std::array<uint32_t, kOutcomes> branchAfter{};  // the ways its branch went; 0 until seen
        std::array<uint16_t, kOutcomes> branchClocks{};
        std::array<uint8_t, kOutcomes> branchKeys{};
        uint8_t oldestOutcome = 0;
    };
    struct alignas(64) Block {
        HostBlock code = nullptr;  // the words as host code, once run often enough
        uint32_t last = 0;         // the last word
        uint8_t words : 4 = 0;
        uint8_t branch : 1 = 0;               // the last word is one
        uint8_t jumps : 1 = 0, modal : 1 = 0;  // or an rfi; or it or an mtmsr
        uint8_t timed = 0;  // the words that read the clock
        uint8_t heat = 0, oldest = 0;
        bool varies = false;  // the last word's time goes by its operand
        std::array<uint32_t, kCourses> from{};    // the state each course began in
        std::array<Course, kCourses> courses{};
    };
    static_assert(offsetof(Block, courses) == 64);  // a whole run touches this line and its course's
    // the clocks to each word's end and the state there, for a run cut short
    struct Details {
        std::array<std::array<uint16_t, kLineWords>, kCourses> clocks{};
        std::array<std::array<uint32_t, kLineWords>, kCourses> after{};
        uint32_t serial = 0;  // the block's own, never used again
    };
    // the courses a block had no room for
    struct alignas(64) Shelved {
        Course course;
        uint32_t serial = 0, from = 0;
        std::array<uint16_t, kLineWords> clocks{};
        std::array<uint32_t, kLineWords> after{};
    };
    std::vector<Shelved> shelf_;
    uint32_t serials_ = 0;
    static size_t shelfAt(uint32_t serial, uint32_t from);
    // what a word of one kind does to a state, for a key of what else its time depends on
    struct Move {
        uint32_t from = 0, kind = 0, to = 0;
        uint16_t key = 0, clocks = 0;
    };
    std::vector<Move> moves_;
    std::map<std::array<uint8_t, 11>, uint32_t> kinds_;
    // one cache block of code: its words decoded, and a run from each
    struct alignas(64) Code {
        uint32_t physical = ~0u, stamp = 0;  // bit 31 set: as a little-endian fetch reads it
        // the word at place i: little-endian mode takes the other of its pair (PEM 3.1.4.3)
        uint32_t word(unsigned i) const {
            uint32_t v;
            std::memcpy(&v, bytes.data() + 4 * (i ^ (physical & 1u)), 4);
            return __builtin_bswap32(v);
        }
        std::array<uint8_t, kLineBytes> bytes{};
        alignas(64) std::array<uint32_t, kLineWords> nodes{};  // in nodes_, the last made for each word
        std::array<uint32_t, kLineWords> blocks{};             // in blocks_, 0 for none yet
        std::array<Op, kLineWords> ops{};
    };
    std::vector<Block> blocks_;
    std::vector<Details> details_;  // alongside
    std::vector<uint32_t> freeBlocks_;
    static constexpr unsigned kCodes = 65536, kCodeWays = 4;
    uint32_t codeVictim_ = 0;
    std::vector<Code> codes_;
    std::vector<uint32_t> codeTags_;  // their blocks, close together
    void expectCode(const Code& code) const;
    size_t codePlaces(uint32_t base) const { return ((base >> 5 ^ base >> 16) & (kCodes / kCodeWays - 1)) * kCodeWays; }
    Code* fetchCode_ = nullptr;  // fetchLine_'s
    std::array<std::array<uint32_t, kWays>, kSets> lineStamps_{};  // the code each cached block was checked against
    uint32_t stamps_ = 0;
    void invalidateCode() {
        icache_.invalidate();
        for (auto& set : lineStamps_) set.fill(0);
        if (direct_) allCodeChanged();
    }
    // timed: within, and it reads the clock; jump and mode: last, and they change the msr;
    // varies: last, and its time goes by its operand
    enum class Place : uint8_t { Within, Timed, Varies, Last, Jump, Mode, Alone };
    enum class Ran : uint8_t { None, Words, Ended };
    static Place placeOf(const Op& op, uint32_t w);
    const Op& opAt(Code& code, unsigned i);
    uint32_t makeBlock(Code& code, unsigned first);
    unsigned makeCourse(Block& b, Details& d, const Op* ops);
    bool endWord(uint32_t pc);
    void takeBranch(Course& c, const Op& op, uint32_t w);
    void takeMultiply(Course& c, const Op& op);
    void takeOutcome(Course& c, const Op& op, uint32_t w, unsigned key);
    void leaveBlock();
    void timeWord(const Op& op, uint32_t w, unsigned key);
    Ran runBlock(uint64_t count, uint64_t untilCycles);
    bool blocksOn_ = true, inBlock_ = false;
    uint32_t blockPc_ = 0;
    // the running block's words, clocks and states
    const Op* runOps_ = nullptr;
    const uint16_t* runClocks_ = nullptr;
    const uint32_t* runAfter_ = nullptr;
    // a block fetched from the cache, kept while it and the translation stand
    struct Fetched {
        uint32_t block = ~0u, translations = 0;  // the address over 32
        Line* line = nullptr;
        Code* code = nullptr;
        uint32_t stamp = 0, tlbStamp = 0;
        uint8_t set = 0, way = 0, tlbSet = kNoSet, tlbValue = 0;
    };
    static constexpr unsigned kFetched = 1024;
    std::array<Fetched, kFetched> fetched_{};

    // --- blocks as host code (ppc60x_translate.hpp) ---
    // a load or store that hit: where its bytes are and what else it leaves
    struct Reach {
        uint32_t block = ~0u, translations = 0;  // the address over 32
        int32_t line = 0;                        // the cache's, as an offset from r_
        uint32_t tag = 0, tlbStamp = 0;
        int32_t tlbOldest = 0, cacheOldest = 0;  // the replacement orders, likewise
        uint8_t tlbSet = kNoSet, tlbValue = 0, way = 0;
    };
    static constexpr unsigned kReaches = 1024;
    static constexpr uint8_t kHot = 32;  // entries before a block is worth translating
    std::array<Reach, kReaches> loadReaches_{}, storeReaches_{};
    uint8_t unusedOldest_ = 0;
    bool codeOn_ = true;
    uint64_t codeEpoch_ = 0;
    template <class Core> friend struct HostWords;
    struct Writer;
    static uint32_t codeWord(Ppc60x* c, uint32_t w, uint32_t i, Run run);
    static uint32_t codeAccess(Ppc60x* c, uint32_t w, uint32_t i, Run run);
    void noteAccess(uint32_t ea, bool store);
    static uint32_t codeTimed(Ppc60x* c, uint32_t w, uint32_t i, Run run);
    const Op& placedOp(uint32_t i) const;
    static uint32_t placedWord(Ppc60x* c, uint32_t i);
    static uint32_t placedTimed(Ppc60x* c, uint32_t i);
    static uint32_t placedAccess(Ppc60x* c, uint32_t i);
    uint32_t slowValue_ = 0, slowAddress_ = 0;
    // routines the blocks share, at the buffer's start
    struct Shared {
        std::array<std::array<const uint8_t*, 8>, 2> access{};  // the second set little-endian
        std::array<std::array<const uint8_t*, 8>, 3> conditions{};
        std::array<const uint8_t*, 2> carry{};
        const uint8_t* word = nullptr;
        const uint8_t* timed = nullptr;
    };
    Shared shared_{};
    void writeShared();
    bool translate(Block& b, const Op* ops);
    void lookAtCode();

    // --- host code from block to block (ppc60x_chain.hpp) ---
    // where a cache block of code was last fetched from
    struct Held {
        uint32_t block = 0, stamp = 0, translations = 0, tlbStamp = 0;
        uint8_t way = 0, tlbValue = 0, tlbSet = 0, mode = 0;
        bool used = false;
    };
    static constexpr unsigned kHelds = 1u << 14, kJumps = 65536, kKeys = k604 ? 16 : 8;
    static constexpr unsigned kPacesMost = 65536;
    static constexpr uint32_t kAnyKey = 0xFF;
    // a block's host code, one for all the states it is begun in
    struct Node {
        uint32_t pc = 0, stamp = 0, held = 0;
        uint32_t sibling = 0;  // another for the same word: another address, mode or content
        uint32_t paces = 0;    // the last made of its states
        uint32_t target = 0;   // the branch's
        uint16_t set = 0;
        uint8_t words = 0;
        bool branch = false, varies = false;
        const uint8_t* entry = nullptr;   // from another cache block
        const uint8_t* inLine = nullptr;  // from the same one
        const Op* ops = nullptr;
        const Code* code = nullptr;
    };
    // a node's clocks when begun in one state. the code reads its times here, and where each way out leads
    struct alignas(64) Pace {
        const uint8_t* entry = nullptr;
        const uint8_t* inLine = nullptr;
        uint16_t lastBegins = 0, bodyEnds = 0;
        uint32_t node = 0;
        struct Out {
            uint32_t next = 0;  // the next pace's offset, or for a branch to a register the state it leaves
            uint32_t clocks = 0;
        };
        std::array<Out, kKeys> out{};
        std::array<uint16_t, kLineWords> clocks{};
        uint32_t from = 0, sibling = 0, bodyAfter = 0;
    };
    struct Jump {  // the last pace an address and a state led to
        uint32_t pc = 1, pipe = 0, pace = 0;
    };
    // what the code reaches from one register
    struct ChainData {
        std::array<Pace, kPacesMost> paces;  // offsets count from here; the first ones stand for ways not met yet
        std::array<Held, kHelds> held;
        alignas(64) std::array<Jump, kJumps> jumps;
        std::array<uint8_t, 2048> after;  // the replacement order after a use
    };
    using HostChain = uint32_t (*)(Ppc60x*, const Pace*);
    static constexpr uint8_t kChainFrame = 40;
    static constexpr uint32_t kChainAt = 0x100, kChainOutcome = 0x200, kChainRefused = 0x300;
    struct Chain {
        HostChain enter = nullptr;
        const uint8_t* refused = nullptr;     // a node that may not begin
        const uint8_t* byRegister = nullptr;  // on to ecx in state edx
        const uint8_t* outcome = nullptr;     // a way out not met yet, chainKey_ its key
        const uint8_t* unmet = nullptr;       // the same from a pace that stands for it
        const uint8_t* unmetOffset = nullptr;
        const uint8_t* any = nullptr;         // a branch to the word after it
        std::array<std::array<const uint8_t*, 4>, 2> guess{};  // by taken, then whether the history and the targets are asked
        const uint8_t* key = nullptr;         // a 604's guess by the interpreter
        const uint8_t* stopped = nullptr;
    };
    Chain chain_{};
    Shared chainShared_{};
    struct ChainWriter;
    std::vector<Node> nodes_;
    struct NodeSlot {
        uint32_t pc = 1, from = 0, stamp = 0, index = 0;
    };
    struct alignas(64) NodeSlots {  // a line of the host's cache
        std::array<NodeSlot, 4> at{};
    };
    std::vector<NodeSlots> nodeSlots_;
    uint32_t nodeVictim_ = 0;
    std::vector<uint8_t> nodeHeat_;
    std::vector<Op> heldOps_;  // their words
    std::unique_ptr<ChainData> chainData_;
    std::vector<std::array<uint32_t, kLineWords>> paceAfters_;  // the state each word leaves
    uint32_t paceCount_ = 0;
    unsigned helds_ = 0;
    bool nodesOn_ = true, nodesStale_ = true, jumpWanted_ = false;
    typename Pace::Out* chainSite_ = nullptr;  // to lead to the pace at chainPc_ in state chainPipe_
    uint32_t chainClocks_ = 0;  // what it takes
    const Pace* chainPace_ = nullptr;  // the one refused
    uint32_t chainPc_ = 0, chainPipe_ = 0;
    uint32_t chainBudget_ = 0, chainMark_ = 0;
    uint64_t chainLimit_ = 0, chainClock_ = 0;
    static size_t nodeSlot(uint32_t pc, uint32_t from, uint32_t stamp);
    uint32_t nodeHere();
    void keepSlot(uint32_t pc, uint32_t from, uint32_t stamp, uint32_t index);
    static uint32_t jumpSlot(uint32_t from);
    void dropNodes();
    uint32_t heldAt();
    void openNode();
    template <uint32_t (*How)(Ppc60x*, uint32_t)> static uint32_t nodeWord(Ppc60x* c, uint32_t i);
    static uint32_t nodeTarget(Ppc60x* c, uint32_t pc);
    static uint32_t nodeKey(Ppc60x* c, uint32_t w, uint32_t pc);
    void writeChain();
    uint32_t makeNode(const Block& b, const Details& d, unsigned k, const Op* ops);
    void finishOutcome();
    void timeOutcome(const Op& op, uint32_t w, unsigned key);
    bool writeNode(Node& n, const Block& b, const Op* ops);
    bool runNodes(uint32_t first, uint64_t count, uint64_t untilCycles, bool& left);

    // --- the experimental estimated timing (ppc60x_estimate.hpp) ---
    // while direct_, the caches are empty and every access goes straight to memory
    bool estimated_ = false, direct_ = false;
    struct Estimate {  // a block's code
        uint32_t pc = 0, sibling = 0;  // another begun at the same physical word
        uint32_t words = 0;            // in estimateWords_, what it was made from
        uint32_t stamp = 0;
        const uint8_t* code = nullptr;
        uint8_t count = 0;
        uint8_t mode = 0;  // made for this estimateMode
    };
    struct CodePage {
        std::array<uint32_t, 1024> first{};  // the blocks begun at each word
        std::array<uint64_t, 2> lines{};     // the cache blocks they were made from
        std::vector<uint32_t> blocks, exits;
        uint32_t stamp = 0;
    };
    struct Site {  // a word the interpreter runs
        uint32_t pc = 0, word = 0;
        Run run = nullptr;
        uint16_t clocks = 0;  // the block's from here on
        uint8_t words = 0;    // after it
        uint8_t access = 0;   // 1 a load, 2 a store
    };
    struct QuickPage {
        uint32_t page = 1, unused = 0;
        uint64_t host = 0;  // what is added to an address
    };
    struct QuickJump {
        uint32_t pc = 1, key = 0;
        const uint8_t* code = nullptr;
    };
    static constexpr unsigned kQuickPages = 1024, kQuickJumps = 65536, kQuickExits = 262144, kEstimatesMost = 262144;
    static constexpr uint8_t kQuickFrame = 40;
    struct QuickData {
        std::array<std::array<QuickPage, kQuickPages>, 16> loads, stores;  // by the mode in translations_
        std::array<QuickJump, kQuickJumps> jumps;
        std::array<const uint8_t*, kQuickExits> exits;
    };
    struct QuickRoutines {
        void (*enter)(Ppc60x*, const uint8_t*) = nullptr;
        const uint8_t *stop = nullptr, *unmet = nullptr, *jump = nullptr, *site = nullptr;
    };
    struct QuickWriter;
    QuickRoutines quickRoutines_{};
    std::unique_ptr<QuickData> quick_;
    std::array<uint32_t, 16> quickOwners_{};  // the translations each mode's pages hold under
    std::vector<Estimate> estimates_{1};
    std::vector<uint32_t> estimateWords_;
    std::vector<Site> sites_;
    std::unordered_map<uint32_t, CodePage> codePages_;
    const uint8_t* quickPages_ = nullptr;
    uint32_t quickExits_ = 0, quickExit_ = 0, quickExitPc_ = 0, quickExitKey_ = 0;
    uint32_t quickKey_ = 0;  // what a jump holds under: the translations, and whether floating point is on
    uint32_t quickWords_ = 0, quickMemory_ = 0, codeStamp_ = 1;
    int32_t quickLeft_ = 0;
    uint64_t quickEnd_ = 0, estimatedRan_ = 0;
    bool quickStopped_ = false, quickStop_ = false;
    bool mayBeDirect() const;
    void enterDirect();
    void leaveDirect();
    void dropEstimates();
    uint8_t* plainMemory(uint32_t physical, unsigned bytes) const;
    const uint8_t* plainBytes(uint32_t physical, unsigned bytes) const;
    void noteQuick(uint32_t ea, bool store);
    void codeChanged(uint32_t physical);
    void allCodeChanged();
    static uint32_t siteWord(Ppc60x* c, uint32_t n);
    unsigned estimateOf(const Op& op, uint32_t w) const;
    // the msr bits a block's code has in it: byte order, user mode, floating point
    uint8_t estimateMode() const {
        return uint8_t((msr_ & msr60x::kLE ? 1u : 0u) | (msr_ & msr60x::kPR ? 2u : 0u) | (msr_ & msr60x::kFP ? 4u : 0u));
    }
    uint32_t estimateHere();
    void writeQuickRoutines();
    Ran runEstimated(uint64_t count, uint64_t untilCycles);

    // --- idle passes (ppc60x_idle.hpp): an idle loop's passes counted instead of run ---
    enum class IdlePhase : uint8_t { Waiting, Seeking, Returning, Recording };
    // a head is tried after this many steps, doubled while none proves
    static constexpr unsigned kIdleFirstWait = 4096, kIdleLongestWait = 1u << 20;
    // a pass is looked for within a window of steps, doubled from a new head while none is found
    static constexpr unsigned kIdleFirstWindow = 256, kIdleLastWindow = 32768;
    static constexpr unsigned kIdleTries = 4, kIdleFruitless = 8;
    static constexpr unsigned kIdleMostFills = 4096;  // more in a pass are not kept
    static constexpr unsigned kIdleMostPushes = 64;  // nor more cast out
    // comparing the caches costs about this many steps' work
    static constexpr unsigned kIdleWorthwhile = 2048;
    // what the caches, the branch tables and the tlbs hold, compared only when it changed
    struct Contents {
        Cache code, data;
        typename Model::Predictor predictor;
        uint64_t beyond = 0;  // the 750's second level
        Tlb codePages, dataPages;
    };
    static bool sameLines(const Cache& a, const Cache& b);
    static bool samePages(const Tlb& a, const Tlb& b);
    bool sameContents(const Contents& held) const;
    // a pass that comes back to its image, so it repeats
    struct Pass {
        struct Fill {
            uint32_t base;
            std::array<uint8_t, kLineBytes> data;
        };
        uint32_t head = 0;
        bool proven = false;
        bool contents = false;  // it changes them and puts them back
        bool transfers = false;
        uint64_t clocks = 0, steps = 0, instructions = 0;
        std::vector<uint8_t> image;
        std::vector<Contents> held;
        std::vector<Fill> fills;       // the lines it brought in or cast out, as memory had them when it began
        std::vector<uint32_t> pushed;  // those cast out
    };
    struct Idle {
        IdlePhase phase = IdlePhase::Waiting;
        unsigned countdown = kIdleFirstWait, wait = kIdleFirstWait, stride = 1;
        uint32_t changes = 0, writes = 0;
        uint64_t pushes = 0;
        unsigned tries = 0, fruitless = 0, window = kIdleFirstWindow;
        uint64_t startSteps = 0, startClock = 0, startInstructions = 0, repeated = 0;
        uint64_t contents = 0, transfers = 0;
        // the pass being looked for or repeated, and the one before it, which an interruption ended
        std::array<Pass, SteadyTransfers::kSlots> passes;
        unsigned at = 0;
        Pass& pass() { return passes[at]; }
        Pass& kept() { return passes[at ^ 1u]; }
        std::vector<uint8_t> scratch;
    } idle_;
    bool idleOn_ = true;
    // moves with every change neither the image nor the contents show: a clock read, the board
    uint32_t idleChanges_ = 0;
    // steady transactions made, and other masters' writes to memory
    uint64_t steadyTransfers_ = 0;
    uint32_t memoryWrites_ = 0;
    uint64_t pushes_ = 0;  // lines cast out
    // a transaction begins: steady, or a change
    void beginTransfer(Bus::Transfer t, uint32_t physical) {
        const unsigned long long was = bus_.steady ? bus_.steady->count : 0;
        if (bus_.begin) bus_.begin(t, physical);
        if (bus_.steady && bus_.steady->count != was) ++steadyTransfers_, ++contents_;
        else ++idleChanges_;
    }
    bool idleSame();
    bool idleBack();
    void idleFilled(uint32_t base, const uint8_t* memory);
    void idlePushed(uint32_t base, const uint8_t* memory);
    bool idleMemory(const Pass& pass) const;
    void idleSync();
    void idleLeave();
    uint64_t stepsSoFar() const { return stepsBefore_ + stepsThisRun_; }
    void idleImage(std::vector<uint8_t>& image);
    void idleBegin();
    void idleGiveUp();
    void idleRunBegins();
    void idleLook(uint64_t count, uint64_t untilCycles);
    void idleRepeat(uint64_t n);
    std::function<void(uint32_t, uint32_t)> trace_;
    bool hookOn_ = true;
    bool hooked() const { return hookOn_ && trace_; }
    std::function<void(uint32_t, uint32_t, uint32_t)> exceptionTrace_;
};

}  // namespace happymac
