// ppc601.hpp - the powerpc 601 processor core
// references: PowerPC 601 RISC Microprocessor User's Manual (MPC601UM/AD, "601UM")

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "happymac/cpu/ppc/ppc601_jit.hpp"
#include "happymac/cpu/ppc/ppc_processor.hpp"

namespace happymac {

namespace ppc { struct FloatOutcome; }

// machine state register bits; IBM numbering, bit 0 the msb (601UM table 2-9)
namespace msr601 {
constexpr uint32_t bit(unsigned n) { return 1u << (31 - n); }
inline constexpr uint32_t kEE  = bit(16);  ///< external and decrementer exceptions enabled
inline constexpr uint32_t kPR  = bit(17);  ///< user (problem) state
inline constexpr uint32_t kFP  = bit(18);  ///< floating point available
inline constexpr uint32_t kME  = bit(19);  ///< machine check enable
inline constexpr uint32_t kFE0 = bit(20);
inline constexpr uint32_t kSE  = bit(21);  ///< single-step trace
inline constexpr uint32_t kFE1 = bit(23);
inline constexpr uint32_t kEP  = bit(25);  ///< exception prefix: vectors at $FFFn_nnnn
inline constexpr uint32_t kIT  = bit(26);  ///< instruction translation
inline constexpr uint32_t kDT  = bit(27);  ///< data translation
// the bits the 601 has; the rest read zero (601UM table 2-9 note)
inline constexpr uint32_t kImplemented = kEE | kPR | kFP | kME | kFE0 | kSE | kFE1 | kEP | kIT | kDT;
// after a hard reset: ME and EP (601UM table 2-36)
inline constexpr uint32_t kHardReset = kME | kEP;
// what every exception clears (601UM tables 5-9 to 5-22)
inline constexpr uint32_t kClearedByException = kEE | kPR | kFP | kFE0 | kSE | kFE1 | kIT | kDT;
}  // namespace msr601

// integer exception register (601UM 2.2.4)
namespace xer601 {
inline constexpr uint32_t kSO = 1u << 31;
inline constexpr uint32_t kOV = 1u << 30;
inline constexpr uint32_t kCA = 1u << 29;
// bits 16-23 the lscbx compare byte, 25-31 the string byte count
inline constexpr uint32_t kImplemented = kSO | kOV | kCA | 0x0000FF7Fu;
}  // namespace xer601

// exception vector offsets (601UM table 5-2)
enum class Ppc601Vector : uint32_t {
    SystemReset = 0x00100,
    MachineCheck = 0x00200,
    DataAccess = 0x00300,
    InstructionAccess = 0x00400,
    External = 0x00500,
    Alignment = 0x00600,
    Program = 0x00700,
    FloatingPointUnavailable = 0x00800,
    Decrementer = 0x00900,
    IoControllerInterfaceError = 0x00A00,
    SystemCall = 0x00C00,
    RunMode = 0x02000,
};

// srr1 bits a program exception sets (601UM table 5-16)
namespace srr1601 {
inline constexpr uint32_t kFloatingPointEnabled = 1u << (31 - 11);
inline constexpr uint32_t kIllegalInstruction = 1u << (31 - 12);
inline constexpr uint32_t kPrivilegedInstruction = 1u << (31 - 13);
inline constexpr uint32_t kTrap = 1u << (31 - 14);
inline constexpr uint32_t kSubsequentAddress = 1u << (31 - 15);
// an instruction access exception's (601UM table 5-11)
inline constexpr uint32_t kNotFound = 1u << (31 - 1);
inline constexpr uint32_t kProtection = 1u << (31 - 4);
}  // namespace srr1601

// dsisr bits a data access exception sets (601UM table 5-10)
namespace dsisr601 {
inline constexpr uint32_t kNotFound = 1u << (31 - 1);       ///< no htab entry or bat
inline constexpr uint32_t kProtection = 1u << (31 - 4);
inline constexpr uint32_t kIoControllerSegment = 1u << (31 - 5);  ///< lwarx, stwcx., lscbx
inline constexpr uint32_t kStore = 1u << (31 - 6);
inline constexpr uint32_t kDataBreakpoint = 1u << (31 - 9);  ///< hid5 matched (601UM 2.3.3.13.4)
}  // namespace dsisr601

// the powerpc 601: instructions, mmu, unified cache and pipeline timing
class Ppc601 final : public PpcProcessor {
public:
    Ppc601();

    void attachBus(Bus bus) { bus_ = std::move(bus); }

    // HRESET: registers as table 2-36, then fetch from $FFF0_0100
    void hardReset();

    // up to `instructions`; returns how many ran
    uint64_t run(uint64_t instructions);
    // the same, ending at untilCycles or once the board is touched
    uint64_t run(uint64_t instructions, uint64_t untilCycles);
    // the clocks taken when the last instruction began
    uint64_t stepCycles() const { return stepClock_; }
    uint64_t stepsThisRun() const { return stepsThisRun_; }
    // the last instruction reached the bus, rtc or dec
    bool touchedBoard() const { return boardTouched_; }
    // count an exactly repeating idle loop's passes instead of running them
    void setIdlePasses(bool on) { idleOn_ = on; }
    // the faster processor, an experimental fiction: no caches, memory read and
    // written in place, a clock an instruction; results and translation exact
    void setFaster(bool on);
    bool faster() const { return faster_; }
    uint64_t idleInstructions() const override { return idle_.repeated; }
    // run hot words through translated blocks (where the host can), exactly as one at a time
    void setJit(bool on) { jitOn_ = on && Ppc601Jit::available(); }
    bool jit() const { return jitOn_; }
    // whole blocks of words timed together, exactly as one at a time
    void setBlocks(bool on) { blocksOn_ = on; }
    // the blocks as host code, where the host can
    void setHostBlocks(bool on) { hostOn_ = on; }
    uint64_t blockInstructions() const { return blockInstructions_; }
    uint64_t jitInstructions() const { return jitInstructions_; }
    uint64_t jitBlocks() const { return jit_.blocksMade() + fastJit_.blocksMade(); }
    uint64_t jitChanged() const { return jitChanged_ + fastChanged_; }
    // one instruction, or the exception taken in its place
    void step();
    // a hash of the registers software can see, with the instruction and clock counts
    uint64_t stateHash() const override;

    // --- state ---
    State state() const override { return state_; }
    const std::string& stopReason() const override { return stopReason_; }
    uint32_t pc() const override { return pc_; }
    void setPc(uint32_t pc) { pc_ = pc; }
    uint32_t gpr(unsigned n) const override { return r_[n & 31]; }
    void setGpr(unsigned n, uint32_t v) { r_[n & 31] = v; }
    uint32_t cr() const override { return cr_; }
    void setCr(uint32_t v) { cr_ = v; }
    uint32_t xer() const override { return xer_; }
    void setXer(uint32_t v) { xer_ = v & xer601::kImplemented; }
    uint32_t lr() const override { return lr_; }
    void setLr(uint32_t v) { lr_ = v; }
    uint32_t ctr() const override { return ctr_; }
    void setCtr(uint32_t v) { ctr_ = v; }
    uint32_t mq() const { return mq_; }
    uint32_t msr() const override { return msr_; }
    void setMsr(uint32_t v) {
        openTiming();
        msr_ = v & msr601::kImplemented;
        modeChanged();
    }
    uint32_t srr0() const override { return srr0_; }
    uint32_t srr1() const override { return srr1_; }
    uint32_t segment(unsigned n) const override { return sr_[n & 15]; }
    void setSegment(unsigned n, uint32_t v) {
        sr_[n & 15] = v;
        forgetTranslations();
        purgeItlb();  // as mtsr would
    }
    bool reservation() const override { return reserved_; }
    uint64_t fpr(unsigned n) const override { return f_[n & 31]; }
    void setFpr(unsigned n, uint64_t v) { f_[n & 31] = v; }
    uint32_t fpscr() const override { return fpscr_; }
    // as mfspr reads it in supervisor state; 0 if absent
    uint32_t spr(unsigned n) const override;
    uint64_t instructions() const override { return instructions_; }
    // pipeline clocks so far, bus stalls included (601UM ch. 7)
    uint64_t cycles() const override { return timing_.clock; }
    // the board held the processor for its bus tenures
    void stall(uint64_t clocks);
    // the faster processor: a clock an instruction, the pipeline level with it
    void fasterClock() {
        Timing& t = timing_;
        t.ie = t.next = ++t.clock;
    }

    // --- pins ---
    // rising edges on RTC (601UM 8.2.11.4)
    void clockRtc(uint32_t edges);
    // INT, the external interrupt input (601UM 5.4.5)
    void setExternalInterrupt(bool asserted) { externalInterrupt_ = asserted; }
    bool decrementerRequested() const { return decrementerRequest_; }
    // rtc edges before the dec can next request an exception
    uint64_t rtcEdgesBeforeDecrementer() const;
    // another master's transfer, snooped (601UM 4.7.8, table 4-7)
    void snoop(uint32_t physical, unsigned bytes, bool write);
    // the emulator's own: memory written behind the processor (an instrument's poke)
    void memoryWritten(uint32_t physical, unsigned bytes) override {
        for (uint64_t p = physical & ~0xFFFull; p < uint64_t(physical) + bytes; p += 0x1000) notePageWrite(uint32_t(p));
    }
    static constexpr uint32_t kRtcHz = 7'812'500;  // 601UM 8.2.11.4

    // --- instruments ---
    static std::string disassemble(uint32_t word, uint32_t address);
    std::string textOf(uint32_t word, uint32_t address) const override { return disassemble(word, address); }
    void onInstruction(std::function<void(uint32_t address, uint32_t word)> f) override { trace_ = std::move(f); }
    void setInstructionHook(bool on) override { hookOn_ = on; }
    // each exception taken: vector offset, srr0 and dar
    void onException(std::function<void(uint32_t vector, uint32_t srr0, uint32_t dar)> f) override { exceptionTrace_ = std::move(f); }
    // a data address translated touching nothing; translated forces msr[dt]
    bool lookUp(uint32_t ea, uint32_t& physical, bool translated = false) override;
    // the cache's bytes laid over bytes read from memory
    void overlayCache(uint32_t physical, unsigned count, uint8_t* bytes) const override;
    // 'I', 'S', 'E' or 'M', for tests
    char sectorState(uint32_t physical) const;

    // --- special-purpose register numbers (601UM tables 3-40, 3-41) ---
    static constexpr unsigned kSprMq = 0, kSprXer = 1, kSprRtcuRead = 4, kSprRtclRead = 5,
                              kSprDecRead = 6, kSprLr = 8, kSprCtr = 9, kSprDsisr = 18,
                              kSprDar = 19, kSprRtcu = 20, kSprRtcl = 21, kSprDec = 22,
                              kSprSdr1 = 25, kSprSrr0 = 26, kSprSrr1 = 27, kSprSprg0 = 272,
                              kSprEar = 282, kSprPvr = 287, kSprIbat0u = 528,
                              kSprHid0 = 1008, kSprHid1 = 1009, kSprHid2 = 1010,
                              kSprHid5 = 1013, kSprHid15 = 1023;
    // after a hard reset (601UM table 2-36)
    static constexpr uint32_t kPvr = 0x00010001u;
    static constexpr uint32_t kHid0Reset = 0x80010080u;
    // hid0[lm], little-endian mode (601UM table 2-22)
    static constexpr uint32_t kHid0Lm = 0x8u;
    static constexpr uint32_t kResetFetch = 0xFFF00100u;  // 601UM 2.7.1
    // dcbz's block, "an eight-word sector" (601UM ch. 1)
    static constexpr uint32_t kCacheSectorBytes = 32;

private:
    struct Abort {};  // an instruction ended in an exception or a stop

    // --- execution ---
    void execute(uint32_t w);
    // the emulator's own: the commonest words run straight from their decode, past the
    // nested dispatch execute() would take to the same code
    using Run = void (*)(Ppc601&, uint32_t);
    template <auto Member>
    static void call(Ppc601& cpu, uint32_t w) { (cpu.*Member)(w); }
    template <unsigned Major>
    void executeMajor(uint32_t w);
    void executeWord(uint32_t w);
    template <unsigned Bytes, bool Update, bool Signed>
    void runLoadX(uint32_t w);
    template <unsigned Bytes>
    void runStoreX(uint32_t w);
    void runMtcrf(uint32_t w);
    static const Run kRuns[];
    static uint8_t runFor(uint32_t w);
    template <unsigned Bytes, bool Update, bool Signed> void runLoadD(uint32_t w);
    template <unsigned Bytes, bool Update> void runStoreD(uint32_t w);
    void runBclr(uint32_t w);
    void runBcctr(uint32_t w);
    void runOr(uint32_t w);
    void runCmp(uint32_t w);
    void runCmpl(uint32_t w);
    void runAdd(uint32_t w);
    void executeGroup19(uint32_t w);
    void executeGroup31(uint32_t w);
    void powerShift(uint32_t w);   // the 601's POWER shifts with MQ
    void executeLoadStoreD(uint32_t w);
    bool executeLoadStore31(uint32_t w);
    void executeFloatLoadStoreD(uint32_t w);
    void executeFloatLoadStore31(uint32_t w);
    void floatTransfer(unsigned kind, uint32_t ea, unsigned s);
    void executeGroup63(uint32_t w);
    // --- floating-point arithmetic (ppc601_fpu.cpp) ---
    void executeGroup59(uint32_t w);
    void floatArithmetic(uint32_t w, bool singleFormat);
    void floatRoundToSingle(uint32_t w);
    void floatConvertToInteger(uint32_t w, bool towardZero);
    void floatCompare(uint32_t w, bool ordered);
    void finishFloat(unsigned d, const ppc::FloatOutcome& o, bool rc);
    void requireFloatingPoint();

    // --- the fpscr (601UM 2.2.3) ---
    void setFpscr(uint32_t v, uint32_t exceptionsBefore);
    void checkFloatEnabledByMsr();
    void setCr1FromFpscr() { setCrField(1, fpscr_ >> 28); }
    void branchConditional(uint32_t w, uint32_t target);
    bool conditionPasses(unsigned bo, unsigned bi);
    void trap(unsigned to, uint32_t a, uint32_t b);
    void moveFromSpr(uint32_t w);
    void moveToSpr(uint32_t w);
    void setDecrementer(uint32_t v);

    // --- results ---
    void setCr0(uint32_t result);
    void setCrField(unsigned field, unsigned bits) {
        const unsigned shift = 28 - 4 * field;
        cr_ = (cr_ & ~(0xFu << shift)) | ((bits & 0xFu) << shift);
    }
    void setOverflow(bool ov) {
        if (ov) xer_ |= xer601::kOV | xer601::kSO;
        else xer_ &= ~xer601::kOV;
    }
    void setCarry(bool ca) { xer_ = ca ? (xer_ | xer601::kCA) : (xer_ & ~xer601::kCA); }
    bool carry() const { return (xer_ & xer601::kCA) != 0; }

    // --- memory ---
    uint32_t load(uint32_t ea, unsigned bytes);
    void store(uint32_t ea, unsigned bytes, uint32_t value);
    uint64_t readMisaligned(uint32_t ea, unsigned bytes);
    void writeMisaligned(uint32_t ea, unsigned bytes, uint64_t value);
    void checkDataAccess(uint32_t ea, unsigned bytes, bool string = false);
    [[noreturn]] void ioControllerOperation(uint32_t ea, unsigned bytes);
    void checkFloatAccess(uint32_t ea, unsigned bytes);
    // hid5's data address breakpoint, before translation (601UM 2.3.3.13.4)
    void dataBreakpoint(uint32_t ea, unsigned bytes, bool write);
    // hid0[lm]: an aligned access's flipped address bits (601UM table 2-28)
    bool littleEndian() const { return (hid0_ & kHid0Lm) != 0; }
    uint32_t endianFlip(unsigned bytes) const { return littleEndian() && bytes < 8 ? 8u - bytes : 0u; }
    uint64_t loadDouble(uint32_t ea);
    void storeDouble(uint32_t ea, uint64_t value);
    // an instruction fetch, with the word's decode (fetchedOp_)
    uint32_t fetch(uint32_t address) {
        // little-endian: a word's address flips bit 29, after translating the program's (601UM 2.4.6)
        const uint32_t physical = translateFetch(address) ^ endianFlip(4);
        if (!fetchSector_ || fetchSectorChanges_ != cacheChanges_ || (physical & ~(kCacheSectorBytes - 1)) != fetchSectorBase_)
            return fetchPhysical(physical);
        // the sector the last fetch read, while it is still held: a hit, lru touched
        const unsigned set = (physical >> 6) & (kCacheSets - 1);
        if (lru_[set][0] != fetchSectorWay_) touchLine(set, fetchSectorWay_);
        const uint8_t* p = fetchSector_ + (physical & (kCacheSectorBytes - 1));
        const uint32_t w = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        fetchedOp_ = &decodedOp(decoded_[(physical >> 5) & (kDecodedSectors - 1)], physical, w);
        return w;
    }
    uint32_t fetchPhysical(uint32_t physical);
    // one aligned access through the cache as wim says
    uint64_t readPhysical(uint32_t physical, unsigned bytes, uint32_t wim, bool fetch = false);
    void writePhysical(uint32_t physical, unsigned bytes, uint64_t value, uint32_t wim);

    // --- the cache (601UM ch. 4): 64 sets of eight lines, two 32-byte sectors a line ---
    enum class Mesi : uint8_t { I, S, E, M };
    struct CacheLine {
        uint32_t tag = 0;  // pa0-pa19
        std::array<Mesi, 2> state{Mesi::I, Mesi::I};
        std::array<uint8_t, 64> data{};
        bool valid() const { return state[0] != Mesi::I || state[1] != Mesi::I; }
    };
    static constexpr unsigned kCacheSets = 64, kCacheWays = 8;
    // where each line was last found: a guess, its tag checked
    std::array<uint8_t, 4096> wayGuess_{};
    CacheLine* findLine(uint32_t physical, unsigned& way);
    const CacheLine* findLine(uint32_t physical) const;
    void touchLine(unsigned set, unsigned way);
    CacheLine& claimSector(uint32_t physical, Mesi state, bool fill, unsigned& way);
    void fillSector(CacheLine& line, uint32_t physical, Mesi state);
    void pushSector(CacheLine& line, uint32_t sectorBase);
    void pushBytes(const uint8_t* d, uint32_t sectorBase);
    void snoopPush(const uint8_t* d, uint32_t sectorBase);
    void holdCastout(const CacheLine& line, uint32_t sectorBase);
    void releaseCastouts();
    void beginTransfer(Bus::Transfer t, uint32_t physical) {
        touchBoard();
        if (bus_.begin) bus_.begin(t, physical);
    }
    void touchBoard() {
        if (boardTouched_) return;
        boardTouched_ = true;
        if (inBlock_) leaveBlock((pc_ - blockPc_) / 4);
        if (bus_.sync) bus_.sync();
    }
    void endTransfer(Bus::Transfer t, uint32_t physical) { if (bus_.end) bus_.end(t, physical); }
    void addressOnly(uint32_t physical) {
        beginTransfer(Bus::Transfer::AddressOnly, physical);
        endTransfer(Bus::Transfer::AddressOnly, physical);
    }
    void setSector(CacheLine& line, unsigned sector, Mesi state);
    void reloadAdjacent(CacheLine& line, uint32_t physical, bool fetch);
    void leaveCacheFor(uint32_t physical);  // a cache-inhibited access that hits
    void invalidateCache();
    void cacheInstruction(unsigned xo, uint32_t ea);
    bool touchTranslate(uint32_t ea, uint32_t& physical, uint32_t& wim);

    // --- translation (601UM ch. 6) ---
    struct BlockMatch {
        uint32_t physical = 0;
        uint32_t upper = 0;  // the matching batNu: wim, keys, pp
        uint32_t base = 0;   // brpn's address, or'd with the effective address' bits under span
        uint32_t span = 0;   // the block's bytes less one
    };
    // the itlb: four pages or blocks, least recently used replaced (601UM 6.2)
    struct ItlbEntry {
        bool valid = false;
        bool block = false;
        uint32_t ea = 0, span = 0;     // covers the addresses whose bits above span equal ea's
        uint32_t base = 0;             // physical: base | (address & span)
        uint32_t wim = 0;
        uint32_t protection = 0;       // a block's batNu, or a page's pte word 1
        uint32_t sr = 0;               // a page's segment register, for its keys
    };
    static constexpr unsigned kItlbEntries = 4;
    const ItlbEntry* findItlb(uint32_t ea);
    void loadItlb(const ItlbEntry& entry);
    void purgeItlb();
    enum class Access { Load, Store, Dcbz, Fetch };
    // one utlb entry: the vsid, la4-la12 and pte word 1 (601UM figure 6-11)
    struct TlbEntry {
        bool valid = false;
        uint32_t vsid = 0;
        uint32_t tag = 0;
        uint32_t word1 = 0;  // ppn, r, c, wim, pp
    };
    bool matchBlock(uint32_t ea, BlockMatch& match) const;
    static bool accessAllowed(bool key, uint32_t pp, bool write);
    bool blockAllows(uint32_t upper, bool write) const;
    uint32_t ptegAddress(uint32_t vsid, uint32_t ea, bool secondary) const;
    bool searchPageTable(uint32_t vsid, uint32_t ea, uint32_t& pteAddress, uint32_t& word1);
    void writeHistory(uint32_t pteAddress, uint32_t word1, unsigned bytes);
    // --- data pages: a translation's outcome, kept while it holds ---
    // a page of plain memory that raises nothing: its address, wim and utlb set (601UM 6.8.1)
    struct DataMemo {
        uint32_t page = ~0u, generation = 0, tlbStamp = 0;
        uint8_t* host = nullptr;  // the page's bytes in place
        uint32_t physical = 0;    // the page's physical address
        uint8_t wim = 0;
        uint8_t set = 128, replace = 0;  // a page not through the utlb: its last, no set's
        bool utlb = false;
    };
    uint32_t translatePage(uint32_t ea, uint32_t sr, Access access);
    void invalidateTlbSet(uint32_t ea);
    uint32_t translateData(uint32_t ea, Access access);
    uint32_t translateData(uint32_t ea, bool write) {
        DataMemo& m = (write ? storeMemo_ : loadMemo_)[(ea >> 12) & (kDataMemos - 1)];
        if (heldPage(m, ea)) return pagePhysical(m, ea);
        const uint32_t physical = translateData(ea, write ? Access::Store : Access::Load);
        if (!faster_) dataMemoFor(ea, write, m);
        return physical;
    }
    // an access to a page like the last to it, by a utlb hit's or a bat's outcome
    bool heldPage(const DataMemo& m, uint32_t ea) const {
        return m.page == ea >> 12 && m.generation == dataMemoGeneration_ && m.tlbStamp == utlbStamps_[m.set];
    }
    uint32_t pagePhysical(const DataMemo& m, uint32_t ea) {
        if (m.utlb) utlbReplace_[m.set] = m.replace;  // translatePage's hit
        accessWim_ = m.wim;
        return m.physical | (ea & 0xFFFu);
    }
    uint32_t translateFetch(uint32_t ea) {
        // the page the last fetch translated, kept until msr, a bat or a segment changes
        if (fetchPageValid_ && (ea >> 12) == fetchPage_) {
            accessWim_ = fetchPageWim_;
            return fetchPagePhysical_ | (ea & 0xFFFu);
        }
        return translateFetchPage(ea);
    }
    uint32_t translateFetchPage(uint32_t ea);
    bool fetchPageQuiet(uint32_t ea);
    // --- the instruction queue over a translation change (601UM 7.2.1.1, table 2-16) ---
    // a bat's mtspr, mtsr and tlbie purge no queue: the sector's later words were fetched already
    void keepQueue();
    // isync, rfi, mtmsr, hid0-2 and every exception
    void purgeQueue() { queueKept_ = false; }
    // the emulator's own: the last fetch page's and bat data page's translations
    void forgetTranslations() {
        generations_.fill(0);
        modeChanged();
    }
    // the msr alone changed: a data page's translation holds again when its bits are back
    void modeChanged() {
        fetchPageValid_ = false;
        dataBlockValid_ = false;
        chooseDataPages();
    }
    void forgetDataPages() {
        generations_.fill(0);
        chooseDataPages();
    }
    void chooseDataPages() {
        uint32_t& g = generations_[((msr_ & msr601::kDT) ? 1u : 0u) | ((msr_ & msr601::kPR) ? 2u : 0u)];
        if (!g) g = ++lastGeneration_;
        dataMemoGeneration_ = g;
    }
    bool inIoControllerSegment(uint32_t ea) const;  // t=1, not memory-forced
    [[noreturn]] void dataAccess(uint32_t ea, uint32_t dsisrBits, bool write);
    [[noreturn]] void alignment(uint32_t ea);

    // --- exceptions ---
    [[noreturn]] void raise(Ppc601Vector v, uint32_t srr0, uint32_t srr1Bits);
    void enterException(Ppc601Vector v, uint32_t srr0, uint32_t srr1Bits);
    // a taken trap, which system software lives on, without a c++ throw's microseconds
    bool quietTraps_ = false, trapped_ = false;
    [[noreturn]] void program(uint32_t srr1Bit) { raise(Ppc601Vector::Program, pc_, srr1Bit); }
    [[noreturn]] void illegal() { program(srr1601::kIllegalInstruction); }
    [[noreturn]] void privileged() { program(srr1601::kPrivilegedInstruction); }
    [[noreturn]] void notBuilt(const std::string& what);
    [[noreturn]] void transferError();
    // hid1's run modes and msr[se]'s trace, around each instruction (601UM 5.4.12)
    void debugBeforeInstruction();
    void debugAfterInstruction(uint32_t w, uint32_t from);
    [[noreturn]] void debugBreak(uint32_t srr0);
    void requireSupervisor() { if (msr_ & msr601::kPR) privileged(); }
    uint32_t vectorAddress(Ppc601Vector v) const {
        return ((msr_ & msr601::kEP) ? 0xFFF00000u : 0u) | uint32_t(v);
    }

    Bus bus_;
    State state_ = State::Running;
    std::string stopReason_;

    std::array<uint32_t, 32> r_{};
    std::array<uint64_t, 32> f_{};  // ieee doubles, as bits
    uint32_t fpscr_ = 0;
    uint32_t pc_ = kResetFetch, nextPc_ = 0;
    uint32_t word_ = 0;  // the instruction being executed
    // a string's word was already checked against hid5 (the emulator's own)
    bool breakpointChecked_ = false;
    // the fp enabled exception taken once this instruction completes
    uint32_t floatEnabled_ = 0;
    uint32_t cr_ = 0, xer_ = 0, lr_ = 0, ctr_ = 0, mq_ = 0, msr_ = msr601::kHardReset;
    uint32_t srr0_ = 0, srr1_ = 0, dsisr_ = 0, dar_ = 0, sdr1_ = 0, ear_ = 0;
    uint32_t rtcu_ = 0, rtcl_ = 0, dec_ = 0;
    std::array<uint32_t, 4> sprg_{};
    std::array<uint32_t, 8> bat_{};  // ibat0u, ibat0l ... ibat3l
    uint32_t hid0_ = kHid0Reset, hid1_ = 0, hid2_ = 0, hid5_ = 0, hid15_ = 0;
    std::array<uint32_t, 16> sr_{};
    bool fetchPageValid_ = false;
    uint32_t fetchPage_ = 0, fetchPagePhysical_ = 0, fetchPageWim_ = 0;
    // the queue's words fetched before a translation change, up to the sector's end
    bool queueKept_ = false;
    uint32_t queueNext_ = 0, queuePhysical_ = 0, queueWim_ = 0;
    // the last translation's wim bits (601UM 6.3) and address
    uint32_t accessWim_ = 0, lastPhysical_ = 0;
    bool dataBlockValid_ = false;
    uint32_t dataBlockPage_ = 0, dataBlockPhysical_ = 0, dataBlockUpper_ = 0;
    // the bus's answers for physical pages, direct-mapped by the page's low bits
    struct MemoryPage {
        bool valid = false;
        uint32_t page = 0, generation = 0;
        const uint8_t* bytes = nullptr;
    };
    static constexpr unsigned kMemoryPages = 64;
    std::array<MemoryPage, kMemoryPages> memoryPages_{};
    const uint8_t* memoryPage(uint32_t physical);
    // --- the faster processor's memory: each page's bytes, direct-mapped ---
    struct FastPage {
        uint32_t page = ~0u;
        uint8_t* bytes = nullptr;  // nullptr: not plain memory, the bus's
        bool writable = false;     // rom is read in place, written on the bus
    };
    static constexpr unsigned kFastPages = 4096;
    bool faster_ = false;
    mutable bool fasterSettled_ = false;  // see fasterSettled()
    bool fasterSettled() const;
    std::vector<FastPage> fastPages_;
    uint32_t fastGeneration_ = 0, fastMemoryGeneration_ = 0;
    // plain memory at physical, or nullptr for the bus
    uint8_t* fastBytes(uint32_t physical, bool write) {
        const uint32_t page = physical >> 12;
        FastPage& f = fastPages_[page & (kFastPages - 1)];
        if (f.page != page) fastLoad(f, page);
        if (!f.bytes || (write && !f.writable)) return nullptr;
        return f.bytes + (physical & 0xFFFu);
    }
    void fastLoad(FastPage& f, uint32_t page);
    // a batch starts: a changed map forgets every page and the fetch sector
    void fastCheckMap();
    uint32_t fetchFaster(uint32_t physical);
    // 128 two-way sets by la13-la19, and each set's next way (601UM 6.8.1)
    std::array<TlbEntry, 256> utlb_{};
    std::array<uint8_t, 129> utlbReplace_{};  // the last is no set's: the emulator's own
    std::array<uint32_t, 129> utlbStamps_{};  // moved as a set's entries change
    std::array<ItlbEntry, kItlbEntries> itlb_{};
    std::array<uint8_t, kItlbEntries> itlbOrder_{0, 1, 2, 3};  // entries, most recent first
    uint32_t pageWord1_ = 0;  // the pte word 1 the last page translation used
    bool decrementerRequest_ = false, externalInterrupt_ = false;
    bool reserved_ = false;
    uint32_t reservationAddress_ = 0, reservationPhysical_ = 0;
    std::array<CacheLine, kCacheSets * kCacheWays> cache_{};
    // cast-outs held in the write queue while their line reloads (601UM 4.10.1)
    struct Castout {
        bool held = false;
        uint32_t base = 0;
        std::array<uint8_t, 32> data{};
    };
    std::array<Castout, 2> castouts_{};
    std::array<std::array<uint8_t, kCacheWays>, kCacheSets> lru_{};  // ways, most recent first
    // the emulator's own: the sector the last fetch read
    uint32_t cacheChanges_ = 0, fetchSectorChanges_ = 0, fetchSectorBase_ = 0;
    const uint8_t* fetchSector_ = nullptr;
    uint8_t fetchSectorWay_ = 0;
    // the reload in progress is for an instruction fetch (TC0)
    bool fillForFetch_ = false;

    // --- timing (ppc601_timing.cpp): each stage's next free cycle, in processor clocks ---
    struct Timing {
        uint64_t clock = 0;       // the clocks taken so far
        uint64_t ie = 0;          // the integer execute stage free
        uint64_t iwa = 0;         // the integer writeback stage free
        uint64_t next = 0;        // the instruction stream's next IE, after a redirect
        uint64_t lastBe = 0;      // the last branch's BE cycle
        uint64_t unresolved = 0;  // the predicted branch's resolution
        uint64_t fpu = 0;         // the fpu's execute stage free
        uint64_t fpscr = 0;       // the fpscr written by the iu
        // the gprs, an always-0 slot, a write-only slot, the xer, the lr and the ctr
        std::array<uint64_t, 37> gpr{};
        std::array<uint64_t, 32> fpr{};
        std::array<uint64_t, 9> crForBranch{}, crForIu{};  // the fields, then one never read
        // the last three dispatches' id cycles since a redirect, newest first
        uint64_t id1 = 0, id2 = 0, id3 = 0;
        std::array<uint64_t, 3> fpDone{};  // the last three fp instructions' completions
        unsigned fpNext = 0;
        enum class Kind : uint8_t { Other, Branch, Synced, Trap, SlowMtspr } kind = Kind::Other;
        bool slow = false;  // the last word was one of the slow mtsprs
        bool linked = false, backward = false;
        uint8_t branchForm = 0, bo = 0, bi = 0;
    } timing_;
    // how a word runs in a block: by itself; quietly; perhaps raising a float's exception; through
    // memory or the board; or last, its time by its operand, or by the way it branches
    enum class Place : uint8_t { Alone, Within, Float, Memory, FloatMemory, Keyed, Last };
    // the emulator's own: each word's timing decoded once, for the common forms
    struct TimingOp {
        uint32_t word = 0;
        uint8_t form = 0;  // 0: through the full decode
        uint8_t cycles = 0, iwa = 0, use = 0, s1 = 0, s2 = 0, s3 = 0, dst = 0, update = 0, xer = 0, field = 0;
        uint8_t bytes = 0, base = 0, index = 0, flags = 0;
        uint8_t run = 0;  // its entry in kRuns
        Place place = Place::Alone;
        int16_t displacement = 0;
        uint32_t kind = 0;  // the same for words the timing model cannot tell apart
        bool isBranch() const { return form == 2; }
    };
    // the emulator's own: decodes by physical sector, checked against the fetched word
    struct DecodedSector {
        uint32_t base = 1;  // the sector's physical address; 1 matches none
        uint16_t line = 0;  // its index in cache_
        uint32_t stamp = 0;  // names these words; 0 when some may be another sector's
        std::array<uint32_t, kCacheSectorBytes / 4> blocks{};  // from each word, in blocks_
        std::array<TimingOp, kCacheSectorBytes / 4> ops{};
    };
    static constexpr unsigned kDecodedSectors = 8192;
    std::vector<DecodedSector> decoded_{kDecodedSectors};
    TimingOp& decodedOp(DecodedSector& d, uint32_t physical, uint32_t w) {
        TimingOp& op = d.ops[(physical >> 2) & 7u];
        if (op.word != w) {
            decode(op, w);
            d.stamp = 0;
        }
        return op;
    }
    void decode(TimingOp& op, uint32_t w);
    static constexpr size_t kDecodes = 4096;  // words decoded lately, wherever they were
    std::vector<TimingOp> decodes_;
    static Place placeOf(const TimingOp& op, uint32_t w);
    const TimingOp* fetchedOp_ = nullptr;  // the decode of the word fetch() returned
    static TimingOp describeTiming(uint32_t w);
    void timeInstruction(const TimingOp& op);
    void timeSlowly(uint32_t w);
    void timeBranch(bool taken);
    void timeException();
    void timeRaised();
    uint64_t issueInteger(uint64_t ready, unsigned ieCycles, unsigned iwaCycles = 0);
    uint64_t issueFloat(uint64_t ready, unsigned cycles, bool rc);
    void synchronize(unsigned ieCycles, unsigned iwaCycles, unsigned refetch);
    // what a word's time hangs on beyond the pipeline: its operand, the precise modes
    unsigned timingKey(const TimingOp& op) const;
    unsigned timeKey_ = 0;  // the word's being timed
    void stallTiming(uint64_t clocks);
    uint64_t drained() const;
    void dispatched(uint64_t idCycle);
    void redirected();

    uint64_t instructions_ = 0;
    uint64_t stepClock_ = 0, stepsThisRun_ = 0;
    bool boardTouched_ = false;

    // --- blocks and remembered timing (ppc601_blocks.cpp; the emulator's own) ---
    struct Pipe {  // the pipeline relative to its clock
        alignas(8) std::array<int16_t, 100> v{};
    };
    static Pipe pipeOf(const Timing& t);
    void loadTiming();
    void openTiming();
    uint32_t pipeId();
    void findPipe();
    void forgetPipes();
    void timeWord(const TimingOp& op, unsigned key);
    std::vector<Pipe> pipes_;
    std::vector<uint32_t> pipeSlots_;
    uint32_t pipe_ = 0, pipeBase_ = 1;
    bool pipeKnown_ = false;    // pipe_ is the state now
    bool timingStale_ = false;  // only timing_'s clock is: the rest is pipe_'s
    struct Move {  // a kind of word from a state
        uint32_t from = 0, kind = 0, to = 0;
        uint16_t key = 0, clocks = 0;
        Timing::Kind after = Timing::Kind::Other;
    };
    std::vector<Move> moves_;
    struct Settled {
        uint32_t from = 0, to = 0;
        uint64_t by = 0;
    };
    std::vector<Settled> settled_;
    std::map<std::array<uint8_t, 16>, uint32_t> kinds_;
    struct Course {  // a block's words begun in one state
        uint32_t from = 0;
        uint32_t stamp = 0;  // its sector's, 0 once those words are gone; beside from, compared with it
        const uint8_t* code = nullptr;  // the block's host code, begun from another block
        uint32_t slot = 0, page = 0;    // where its words are: in sectorStamps_, and the physical page
        uint32_t block = 0;             // in blocks_
        uint16_t lastBegins = 0;        // the last word, in clocks from the first
        uint8_t way = 0;                // the line's
        std::array<uint16_t, kCacheSectorBytes / 4> clocks{};  // since its start, as each ends
        std::array<uint32_t, kCacheSectorBytes / 4> after{};
        struct End {
            uint32_t after = 0;
            uint16_t clocks = 0;
            uint8_t key = 0;
        };
        std::array<End, 3> ends{};
        // what followed last time, by its last word's key; checked before it is used
        struct Next {
            uint32_t from = 0, stamp = 0;  // that course's
            Course* course = nullptr;
            uint32_t pc = 1;
            uint16_t clocks = 0;  // the way there
        };
        std::array<Next, 3> next{};
    };
    struct Block {
        uint8_t words = 0, oldest = 0, heat = 0;
        bool keyed = false;   // its last word's time is one of a few
        bool floats = false;
        DecodedSector* sector = nullptr;
        const TimingOp* ops = nullptr;
        const uint8_t *code = nullptr, *body = nullptr;  // its host code, and that past the checks
        std::array<Course, 4> courses{};
    };
    enum class Ran : uint8_t { None, Words, Ended };
    Ran runBlocks(uint64_t count, uint64_t untilCycles);
    bool findSector();
    Course* follow(const Course::Next& next);
    void placeCourse(Course& c) const;
    Ran blockRaised(unsigned i, uint64_t untilCycles);
    uint32_t makeBlock(DecodedSector& d, unsigned first);
    Course& makeCourse(Block& b, const TimingOp* ops);
    void timeEnd(Course& c, const TimingOp& op, unsigned key);
    void leaveBlock(unsigned i);
    std::deque<Block> blocks_;  // never moved: courses point at each other
    std::vector<uint32_t> freeBlocks_;
    uint32_t stamps_ = 0;
    // the stamp of the decode that matches each cached sector's bytes, 0 for none
    std::array<uint32_t, 2 * kCacheSets * kCacheWays> sectorStamps_{};
    void bytesChanged(const CacheLine& line, unsigned sector) { sectorStamps_[2 * size_t(&line - cache_.data()) + sector] = 0; }
    DecodedSector* blockSector_ = nullptr;
    const uint32_t* blockStamp_ = nullptr;
    const uint8_t* blockLru_ = nullptr;
    unsigned blockSet_ = 0;
    uint8_t blockWay_ = 0;
    Course* course_ = nullptr;
    uint32_t blockPc_ = 0;
    uint64_t blockClock_ = 0;
    // --- blocks as host code (ppc601_host.cpp; the emulator's own) ---
    template <class Core> friend struct HostWords;
    struct Writer;
    using HostEnter = uint32_t (*)(Ppc601*, const uint8_t*);
    // why the code came back: a way not joined, a word it stopped at, or its run's end
    static constexpr uint32_t kHostMiss = 1, kHostStop = 2, kHostDone = 3;
    static constexpr uint8_t kHostHeat = 8;  // times a block is met before it has code
    struct HostShared {
        std::array<const uint8_t*, 8> access{};
        std::array<std::array<const uint8_t*, 8>, 3> conditions{};
        std::array<const uint8_t*, 2> carry{};
        std::array<const uint8_t*, 3> miss{};
        const uint8_t *word = nullptr, *touch = nullptr, *page = nullptr, *jump = nullptr, *keyed = nullptr;
        const uint8_t *missed = nullptr, *out = nullptr;
        HostEnter enter = nullptr;
    } shared_;
    // where an access to a sector went, kept while its translation and its line hold
    struct Reach {
        uint32_t sector = ~0u, generation = 0, tlbStamp = 0, tag = 0;
        int32_t line = 0, state = 0;  // from r_
        uint16_t slot = 0;
        uint8_t tlbSet = 0, replace = 0, way = 0;
    };
    static constexpr unsigned kReaches = 1024, kJumps = 1024, kNoUtlbSet = 128;
    std::array<Reach, kReaches> loadReaches_{}, storeReaches_{};
    std::array<Course::Next, kJumps> jumps_{};  // what followed a register's branch, by address and state
    uint64_t hostEpoch_ = 0, hostLimit_ = 0, hostClock_ = 0;
    Course* hostTarget_ = nullptr;
    uint32_t hostMark_ = 0, hostBudget_ = 0, hostStop_ = 0, hostPc_ = 0, hostWay_ = 0;
    uint32_t slowValue_ = 0, slowAddress_ = 0, slowPlace_ = 0;
    Ran hostRan_ = Ran::None;
    bool hostOn_ = true;
    bool writeHostShared();
    bool hostReady();
    void writeHostBlock(Block& b);
    uint32_t hostRun(Course& c, const Block& b, uint32_t budget, uint64_t untilCycles);
    void hostCount(unsigned words);
    static uint32_t hostReach(Ppc601* cpu, uint32_t ea, uint32_t store);
    static uint32_t hostWord(Ppc601* cpu, uint32_t i);
    static uint32_t hostAccessWord(Ppc601* cpu, uint32_t i);
    static uint32_t hostPage(Ppc601* cpu, uint32_t pc);
    bool blocksOn_ = true, inBlock_ = false;
    uint64_t blockInstructions_ = 0;

    // --- idle passes (ppc601_idle.cpp; the emulator's own) ---
    enum class IdlePhase : uint8_t { Waiting, Seeking, Recording };
    // a head is tried after this many steps, doubled while none proves
    static constexpr unsigned kIdleFirstWait = 4096, kIdleLongestWait = 1u << 20;
    static constexpr unsigned kIdlePassLimit = 20000;  // a longer pass is not an idle loop's
    static constexpr unsigned kIdleTries = 3, kIdleFruitless = 8;
    struct Idle {
        IdlePhase phase = IdlePhase::Waiting;
        unsigned countdown = kIdleFirstWait, wait = kIdleFirstWait, stride = 1;
        uint32_t head = 0;
        unsigned tries = 0, fruitless = 0;
        uint64_t steps = 0, startClock = 0, startInstructions = 0, repeated = 0;
        uint32_t cacheChanges = 0, tlbWrites = 0;
        bool cacheWritten = false;  // a store changed a cached byte or a sector's state
        // the pass comes back to image, so it repeats
        bool proven = false;
        uint64_t passClocks = 0, passSteps = 0, passInstructions = 0;
        std::vector<uint8_t> image, scratch;
        // a counter pass: one cached word, and the registers carrying it, raised alike each pass
        struct Traced {
            uint32_t word = 0, physical = 0;
            uint8_t bytes = 0, accesses = 0;
        };
        std::vector<Traced> trace;  // this pass's instructions, from its head, while short
        bool tracing = false;       // instructions go into the trace
        bool traced = false;        // the trace began at the head and holds every instruction
        unsigned writes = 0;  // cached words a store changed: 0, or 1 at writtenAt
        uint32_t writtenAt = 0, writtenFrom = 0;
        uint8_t writtenBytes = 0;
        // the proven pass counts: the word's address, its value at the head's image, its registers
        bool counter = false;
        uint32_t counterAt = 0, counterBase = 0, counterStep = 0, counterRegisters = 0;
    } idle_;
    static constexpr size_t kIdleCounterSteps = 64;  // a longer pass is not traced
    bool idleOn_ = true;
    uint32_t tlbWrites_ = 0;  // utlb entries written or invalidated
    bool idleRecording() const { return idle_.phase == IdlePhase::Recording || idle_.proven; }
    void idleNoteInstruction(uint32_t word) {
        if (idle_.trace.size() < kIdleCounterSteps) idle_.trace.push_back({word, 0, 0, 0});
        else idle_.tracing = idle_.traced = false;
    }
    void idleNoteAccess(uint32_t physical, unsigned bytes) {
        if (!idle_.tracing || idle_.trace.empty()) return;
        Idle::Traced& t = idle_.trace.back();
        t.physical = physical;
        t.bytes = uint8_t(bytes);
        ++t.accesses;
    }
    void idleNoteWrite(uint32_t physical, unsigned bytes, const uint8_t* before);
    void idleShiftTiming(uint64_t by);
    void idleNewPass();
    bool idleCounterPass();
    bool idleCounterHolds() const;
    // the counter word: in its cache line, or in memory with the faster processor
    uint8_t* idleWord(uint32_t at) const;
    bool idleShifted(uint32_t mask, uint32_t by) const;
    uint32_t imageGpr(unsigned r) const;
    void idleImage(std::vector<uint8_t>& image) const;
    void idleBegin();
    void idleGiveUp();
    void idleRunBegins();
    void idleLook(uint64_t count, uint64_t untilCycles);
    void idleRepeat(uint64_t n);
    std::function<void(uint32_t, uint32_t)> trace_;
    bool hookOn_ = true;
    bool hooked() const { return hookOn_ && trace_; }
    std::function<void(uint32_t, uint32_t, uint32_t)> exceptionTrace_;

    // --- translated blocks (ppc601_jit.cpp; the emulator's own) ---
    // a word's status: go on, leave the block (run() goes on), or end the run
    static constexpr uint32_t kJitLeave = 1, kJitStop = 2;
    static constexpr uint32_t kFastNext = 3;  // a fast block's taken branch: fastRun() goes on
    // jitRun(): no block ran, one ran, or one ended the run (kJitStop)
    static constexpr uint32_t kJitNone = 0, kJitRan = 1;
    static uint32_t jitStepFor(Ppc601* cpu, uint32_t physical, uint32_t word) { return cpu->jitStep(physical, word); }
    uint32_t jitStep(uint32_t physical, uint32_t word);
    uint32_t jitRun();
    unsigned jitWords(uint32_t physical, uint32_t* words) const;
    Ppc601Jit jit_{&Ppc601::jitStepFor};
    bool jitOn_ = false;
    uint64_t jitCount_ = 0, jitUntil_ = 0;  // this run's limits, for the blocks' words
    uint32_t jitPage_ = 0, jitStart_ = 0;   // the page and first word of the block running
    uint64_t jitInstructions_ = 0, jitChanged_ = 0;
    std::exception_ptr jitFailure_;

    // --- the faster processor's blocks (ppc601_fast_blocks.cpp) ---
    // the block at pc, made once its first word is hot; kJitNone to step instead
    uint32_t fastRun();
    Ppc601Jit::Block fastMake(uint32_t physical, const uint8_t* bytes);
    Ppc601Jit::FastWord fastForm(uint32_t w) const;
    // the words a block counted inline: what step() would have counted for them
    void fastCount(unsigned words) {
        instructions_ += words;
        timing_.clock += words;
        timing_.ie = timing_.next = timing_.clock;
        stepClock_ = timing_.clock - 1;
        stepsThisRun_ += words;
        jitInstructions_ += words;
        if (idleOn_) idle_.countdown -= words;
    }
    // after a called word: go on only while nothing step() checks has changed
    uint32_t fastAfter(unsigned index);
    uint32_t fastCall(uint32_t w, uint32_t info);
    uint32_t fastPure(uint32_t w, uint32_t info);
    uint32_t fastEnd(uint32_t info);
    static uint32_t fastCallFor(Ppc601* cpu, uint32_t w, uint32_t info) { return cpu->fastCall(w, info); }
    static uint32_t fastPureFor(Ppc601* cpu, uint32_t w, uint32_t info) { return cpu->fastPure(w, info); }
    static uint32_t fastEndFor(Ppc601* cpu, uint32_t info) { return cpu->fastEnd(info); }
    Ppc601Jit fastJit_{nullptr};
    uint32_t fastPc_ = 0, fastPhysical_ = 0;  // the running block's first word
    unsigned fastWords_ = 0;                  // and its length
    uint32_t fastStoreAt_ = 1;                // the last plain-memory store's physical address
    uint32_t fastLastWord_ = 0;               // the running block's last word
    uint64_t fastChanged_ = 0;
    // the words before a block's memory word and it, taken back after a call counted them
    void fastUncount(unsigned words) {
        instructions_ -= words;
        timing_.clock -= words;
        timing_.ie = timing_.next = timing_.clock;
        stepsThisRun_ -= words;
        jitInstructions_ -= words;
        if (idleOn_) idle_.countdown += words;
    }
    uint32_t fastMemory(uint32_t w, uint32_t info);
    uint32_t fastBranch(uint32_t w, uint32_t info);
    static uint32_t fastBranchFor(Ppc601* cpu, uint32_t w, uint32_t info) { return cpu->fastBranch(w, info); }
    static uint32_t fastMemoryFor(Ppc601* cpu, uint32_t w, uint32_t info) { return cpu->fastMemory(w, info); }

    static constexpr unsigned kDataMemos = 256;
    bool dataMemoFor(uint32_t ea, bool write, DataMemo& memo);
    std::array<DataMemo, kDataMemos> loadMemo_{}, storeMemo_{};
    uint32_t dataMemoGeneration_ = 1, lastGeneration_ = 1;  // moved by forgetTranslations and the memory map
    std::array<uint32_t, 4> generations_{};                 // each msr[dt] and msr[pr]'s, 0 once forgotten

    // --- writes to memory, counted by page (hashed), so a block checks its words only after one ---
    static constexpr unsigned kWriteSlots = 4096;
    std::array<uint32_t, kWriteSlots> pageWrites_{};
    uint32_t& pageWrites(uint32_t physical) { return pageWrites_[(physical >> 12) & (kWriteSlots - 1)]; }
    void notePageWrite(uint32_t physical) { ++pageWrites(physical); }
    void noteEveryPageWritten() {
        for (uint32_t& n : pageWrites_) ++n;
    }
};

}  // namespace happymac
