// dsp3210.cpp - the at&t dsp3210 signal processor
// references: DSP3210 Information Manual (Sept 1991, "IM"); DSP3210 data sheet (March 1993, "DS")

#include "happymac/cpu/dsp/dsp3210.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace happymac {

namespace {

// ps (IM Table 10-4): CAU n z v c in bits 0-3, DAU N Z U V in 4-7, then
// ibf obe sy fb ir0 ir1 in 8-13.
enum : uint8_t { kCauN = 1, kCauZ = 2, kCauV = 4, kCauC = 8 };
enum : uint8_t { kDauN = 0x10, kDauZ = 0x20, kDauU = 0x40, kDauV = 0x80 };
// pcw (IM Table 10-8)
constexpr uint16_t kPcwResetValue = 0x038F;  // pcw[9-0] "0x38f" (IM Table 7-4)
constexpr uint16_t kPcwBigEndian = 1u << 8;      // B/LN
constexpr uint16_t kPcwComputerMode = 1u << 10;  // C/PN
constexpr uint16_t kPcwWriteLock = 1u << 13;     // BRC: "when written with a one, modification of the pcw is disabled"
// emr (IM Table 7-2)
constexpr uint16_t kEmrAddressError = 1u << 4, kEmrOverflow = 1u << 5, kEmrNan = 1u << 6;
constexpr uint16_t kEmrExt0 = 1u << 8, kEmrTimer = 1u << 9, kEmrExt1 = 1u << 15;
// exception vectors (IM Figure 7-5)
enum : unsigned {
    kVecReset = 0, kVecBusError = 1, kVecIllegal = 2, kVecAddress = 4, kVecOverflow = 5, kVecNan = 6,
    kVecExt0 = 8, kVecTimer = 9, kVecExt1 = 15
};
// The on-chip resources: DS Figure 8. Base 0x50030000 in processor mode
// (C/PN = 0), 0 in computer mode.
constexpr uint32_t kOnChipProcessorBase = 0x50030000u;
constexpr uint32_t kOnChipSize = 0x10000u;
constexpr uint32_t kBootRomEnd = 0x400, kMmioEnd = 0x800, kRam1 = 0xE000, kRam0 = 0xF000;
// CAU register codes (IM Table 10-2)
constexpr unsigned kCodePc = 15, kCodeMinus = 22, kCodePlus = 23, kCodeSp = 25, kCodePcsh = 30;
// IO register codes (IM Table 10-2, "R")
constexpr unsigned kIoPs = 0, kIoEmr = 8, kIoSpc = 10, kIoPcw = 12, kIoDauc = 14, kIoCtr = 15;
// The SIO's idle status: nothing received, the output buffer empty.
constexpr uint16_t kPsIdleSio = 1u << 9;

int regIndex(unsigned code) {
    if (code >= 1 && code <= 14) return int(code);
    if (code >= 17 && code <= 21) return int(code) - 2;   // r15-r19
    if (code >= 24 && code <= 26) return int(code) - 4;   // r20-r22
    return -1;
}

int32_t sext16(uint32_t v) { return int32_t(int16_t(uint16_t(v))); }
int32_t sext8(uint32_t v) { return int32_t(int8_t(uint8_t(v))); }

unsigned bitLength(unsigned __int128 v) {
    unsigned n = 0;
    while (v >> 64) { v >>= 64; n += 64; }
    uint64_t lo = uint64_t(v);
    return lo ? n + 64u - unsigned(__builtin_clzll(lo)) : n;
}

// to the DSP32 40-bit mantissa, truncating (IM 8-11); false for zero
bool normalize(__int128& m, int& e) {
    if (m == 0) return false;
    const unsigned len = bitLength(m < 0 ? (unsigned __int128)(~m) : (unsigned __int128)m);
    const int shift = int(len) - 32;
    if (shift > 0) {
        m >>= shift;
        e += shift;
    } else if (shift < 0) {
        m = (__int128)((unsigned __int128)m << unsigned(-shift));
        e += shift;
    }
    return true;
}

/// The 40-bit raw word for a normalized mantissa and DSP exponent field.
uint64_t pack40(__int128 m, unsigned exponent) {
    const uint32_t field = m < 0 ? uint32_t(int64_t(m + ((__int128)1 << 32))) | 0x80000000u
                                 : uint32_t(int64_t(m - ((__int128)1 << 31)));
    return (uint64_t(field) << 8) | (exponent & 0xFFu);
}

constexpr uint64_t kMaxPositive40 = 0x7FFFFFFFFFull;  // 0x7fffffff with guard: the most positive
constexpr uint64_t kMaxNegative40 = 0x80000000FFull;  // "0x800000ff": the most negative

uint32_t raw40ToWord(uint64_t raw) {
    // Guard bits (15-8) truncated: "If the result ... is written to memory,
    // its guard bits are truncated" (IM 8-11).
    return (uint32_t(raw >> 16) << 8) | uint32_t(raw & 0xFF);
}
uint64_t wordToRaw40(uint32_t w) { return (uint64_t(w >> 8) << 16) | (w & 0xFFu); }

}  // namespace

Dsp3210::Dsp3210() { reset(); restnHigh_ = false; }

// --- dsp32 format ---

Dsp3210::Num Dsp3210::decode40(uint64_t raw) {
    // IM 3-8: "N = M * 2^(e-128)"; a zero exponent is zero ("dirty zero ...
    // treated the same as zero").
    const unsigned ex = unsigned(raw & 0xFF);
    if (ex == 0) return {0, 0};
    const uint32_t field = uint32_t(raw >> 8);
    const int64_t f = field & 0x7FFFFFFF;
    const int64_t m = (field & 0x80000000u) ? f - (int64_t(1) << 32) : f + (int64_t(1) << 31);
    return {m, int(ex) - 128 - 31};
}

double Dsp3210::toDouble(uint32_t w) {
    const Num n = decode40(wordToRaw40(w));
    return std::ldexp(double(n.m), n.e);
}

uint32_t Dsp3210::fromDouble(double v) {
    if (v == 0.0 || !std::isfinite(v)) return 0;
    int ex = 0;
    std::frexp(v, &ex);
    __int128 m = (__int128)std::floor(std::ldexp(v, 40 - ex));
    int e = ex - 40;
    if (!normalize(m, e)) return 0;
    const int field = e + 128 + 31;
    if (field > 255) return raw40ToWord(v > 0 ? kMaxPositive40 : kMaxNegative40);
    if (field < 1) return 0;
    return raw40ToWord(pack40(m, unsigned(field)));
}

uint64_t Dsp3210::encode40(__int128 m, int e, bool setFlags) {
    if (!normalize(m, e)) {
        if (setFlags) setDauFlags(false, true, false, false);
        return 0;
    }
    const int field = e + 128 + 31;
    if (field > 255) {
        // overflow: the format's extreme (result unstated)
        if (setFlags) setDauFlags(m < 0, false, true, false);
        return m < 0 ? kMaxNegative40 : kMaxPositive40;
    }
    if (field < 1) {
        if (setFlags) setDauFlags(false, true, false, true);
        return 0;
    }
    if (setFlags) setDauFlags(m < 0, false, false, false);
    return pack40(m, unsigned(field));
}

void Dsp3210::setDauFlags(bool n, bool z, bool v, bool u) {
    dauFlags_ = uint8_t((n ? kDauN : 0) | (z ? kDauZ : 0) | (u ? kDauU : 0) | (v ? kDauV : 0));
    // ctr (IM Table 10-6): N0 now, N-1..N-5 the earlier flag-setting
    // instructions'.
    ctr_ = uint8_t(((ctr_ << 1) & 0x3E) | (n ? 1 : 0));
    if ((v || u) && (emr_ & kEmrOverflow)) raiseError(kVecOverflow);
}

uint64_t Dsp3210::multiplierView(unsigned n) const {
    // IM 4.4.2 item 2: an accumulator used as a multiplier input "is
    // established no sooner than three instructions prior".
    return accHistory_[2][n & 3];
}

// --- pins, reset ---

void Dsp3210::setResetPin(bool high) {
    if (high == restnHigh_) return;
    restnHigh_ = high;
    if (!high) {
        // "All BIO pins are immediately put in the high-impedance state"
        // (IM 7.5.4.1).
        const uint8_t was = bioc_;
        bioc_ = 0;
        iackPins_ = 0;
        waiting_ = stopped_ = false;
        if (was && bioChanged_) bioChanged_();
        return;
    }
    reset();
}

void Dsp3210::setInterruptPin(unsigned n, bool high) {
    if (n < 2) irqPin_[n] = high;
}

void Dsp3210::reset() {
    // IM Table 7-4. pcw[10-13] take bio[7-4] "on the rising edge of RESTN".
    const uint8_t pins = bioInputs_;
    pcw_ = uint16_t(kPcwResetValue | (((pins >> 7) & 1u) << 10) | (((pins >> 6) & 1u) << 11) |
                    (((pins >> 5) & 1u) << 12) | (((pins >> 4) & 1u) << 13));
    const uint32_t previous = npc_;
    r_[22] = 0;  // evtp
    dauc_ = 0;
    emr_ = 0;
    tcon_ = 0;
    timer_ = timerInitial_ = 0xFFFFFFFFu;
    timerPrescale_ = 0;
    ioc_ = 0;
    dmac_ = 0;
    const bool bioWas = bioc_ != 0 || bioReg_ != 0;
    bioc_ = 0;
    bioReg_ = 0;
    bioOut_ = 0;
    level_ = Level::Base;
    servicing_ = 0;
    iackPins_ = 0;
    waiting_ = stopped_ = wakeLatent_ = executeIrsh_ = false;
    doActive_ = false;
    timerPending_ = false;
    pendingCount_ = 0;
    accHistory_.fill(acc_);
    dauFlagHistory_.fill(dauFlags_);
    // The reset sequence: "call evtp + 0 (r20)" and "nop" (IM 7.5.4).
    r_[20] = previous;
    pc_ = 0;
    npc_ = 4;
    blockInterrupt_ = true;
    if (bioWas && bioChanged_) bioChanged_();
}

Dsp3210::State Dsp3210::state() const {
    if (!restnHigh_) return State::Reset;
    if (stopped_) return State::Stopped;
    if (waiting_) return State::Waiting;
    return State::Running;
}

uint16_t Dsp3210::ps() const {
    return uint16_t(cauFlags_ | dauFlags_ | kPsIdleSio | (irqPin_[0] ? 1u << 12 : 0) |
                    (irqPin_[1] ? 1u << 13 : 0));
}

// --- memory ---

bool Dsp3210::onChip(uint32_t a, uint32_t& offset) const {
    const uint32_t base = (pcw_ & kPcwComputerMode) ? 0u : kOnChipProcessorBase;
    if (a - base >= kOnChipSize) return false;
    offset = a - base;
    return true;
}

namespace {
/// Extract `bytes` at byte offset `lane` of a 32-bit word in the byte order
/// pcw[8] selects (IM Figure 3-3).
unsigned laneShift(uint32_t a, unsigned bytes, bool bigEndian) {
    const unsigned lane = a & 3u & ~(bytes - 1u);
    return bigEndian ? 8u * (4u - lane - bytes) : 8u * lane;
}
uint32_t sizeMask(unsigned bytes) { return bytes >= 4 ? 0xFFFFFFFFu : (1u << (8u * bytes)) - 1u; }
}  // namespace

bool Dsp3210::readMem(uint32_t a, unsigned bytes, uint32_t& v) {
    if ((bytes == 4 && (a & 3)) || (bytes == 2 && (a & 1))) {
        // "An address error occurs when a 32-bit word is addressed with an
        // address not divisible by 4" (IM 7.5.3.3).
        raiseError(kVecAddress);
        a &= ~(bytes - 1u);
    }
    const bool big = pcw_ & kPcwBigEndian;
    uint32_t off = 0;
    if (onChip(a, off)) {
        uint32_t word = 0;
        if (off >= kRam0) word = ram0_[(off - kRam0) >> 2];
        else if (off >= kRam1 && off < kRam1 + 0x1000) word = ram1_[(off - kRam1) >> 2];
        else if (off >= kBootRomEnd && off < kMmioEnd) word = readMmio(off & ~3u, 4);
        // boot rom and reserved region read 0
        v = (word >> laneShift(off, bytes, big)) & sizeMask(bytes);
        return true;
    }
    // External memory: the AV boards' bus is big-endian; a little-endian DSP
    // would put a byte on the other lane.
    const uint32_t ext = big ? a : (bytes == 1 ? a ^ 3u : bytes == 2 ? a ^ 2u : a);
    unsigned clocks = 0;
    ++externalAccesses_;
    const bool ok = bus_.read ? bus_.read(ext, bytes, v, clocks) : false;
    clocksThisInstruction_ += clocks;
    if (!ok) {
        v = 0;
        raiseError(kVecBusError);
        return false;
    }
    v &= sizeMask(bytes);
    return true;
}

bool Dsp3210::writeMem(uint32_t a, unsigned bytes, uint32_t v) {
    if ((bytes == 4 && (a & 3)) || (bytes == 2 && (a & 1))) {
        raiseError(kVecAddress);
        a &= ~(bytes - 1u);
    }
    v &= sizeMask(bytes);
    const bool big = pcw_ & kPcwBigEndian;
    uint32_t off = 0;
    if (onChip(a, off)) {
        if (onChipWrite_) onChipWrite_(a, bytes, v);
        const unsigned shift = laneShift(off, bytes, big);
        const uint32_t mask = sizeMask(bytes) << shift;
        auto merge = [&](uint32_t& word) { word = (word & ~mask) | (v << shift); };
        if (off >= kRam0) merge(ram0_[(off - kRam0) >> 2]);
        else if (off >= kRam1 && off < kRam1 + 0x1000) merge(ram1_[(off - kRam1) >> 2]);
        else if (off >= kBootRomEnd && off < kMmioEnd) {
            uint32_t word = readMmio(off & ~3u, 4);
            merge(word);
            writeMmio(off & ~3u, bytes, word);
        }
        return true;
    }
    const uint32_t ext = big ? a : (bytes == 1 ? a ^ 3u : bytes == 2 ? a ^ 2u : a);
    unsigned clocks = 0;
    ++externalAccesses_;
    const bool ok = bus_.write ? bus_.write(ext, bytes, v, clocks) : false;
    clocksThisInstruction_ += clocks;
    if (!ok) {
        raiseError(kVecBusError);
        return false;
    }
    return true;
}

// MMIO (IM Figure 3-5): each register's word, with an 8- or 16-bit register
// in the word's low bits (the big-endian addresses 0x413, 0x41B, 0x41E, 0x42A,
// 0x42E, 0x433 are those bits' lanes; the little-endian ones the word's own).
uint32_t Dsp3210::readMmio(uint32_t offset, unsigned) {
    switch (offset) {
    case 0x404: return 0;  // ibuf: nothing received
    case 0x40C: return ioc_;
    case 0x410: return tcon_;
    case 0x414: return timer_;
    case 0x418: return bioc_;
    case 0x41C: {
        // bio (IM Table 10-13): "bit 0 Bio pin value, bit 1 Bio output
        // register value", per pin.
        uint32_t v = 0;
        for (unsigned n = 0; n < 8; ++n) {
            const bool out = (bioc_ >> n) & 1u;
            const unsigned pin = out ? (bioReg_ >> n) & 1u : (bioInputs_ >> n) & 1u;
            v |= (pin | (((bioReg_ >> n) & 1u) << 1)) << (2 * n);
        }
        return v;
    }
    case 0x420: return idp_;
    case 0x424: return odp_;
    case 0x428: return icnt_;
    case 0x42C: return ocnt_;
    case 0x430: return dmac_;
    default: return 0;
    }
}

void Dsp3210::writeMmio(uint32_t offset, unsigned, uint32_t v) {
    switch (offset) {
    case 0x408: break;  // obuf: the serial port moves no data
    case 0x40C: ioc_ = v & 0x00FFFFFFu; break;
    case 0x410: tcon_ = uint8_t(v); break;
    case 0x414: timer_ = timerInitial_ = v; timerPrescale_ = 0; break;
    case 0x418: {
        const uint8_t was = bioc_;
        bioc_ = uint8_t(v);
        if (was != bioc_ && bioChanged_) bioChanged_();
        break;
    }
    case 0x41C: {
        // Two bits per pin: "00 keep, 01 clear, 10 set, 11 complement" the
        // output register (IM Table 10-13).
        const uint8_t was = bioReg_;
        for (unsigned n = 0; n < 8; ++n) {
            switch ((v >> (2 * n)) & 3u) {
            case 1: bioReg_ &= uint8_t(~(1u << n)); break;
            case 2: bioReg_ |= uint8_t(1u << n); break;
            case 3: bioReg_ ^= uint8_t(1u << n); break;
            default: break;
            }
        }
        bioOut_ = bioReg_;
        if (was != bioReg_ && bioChanged_) bioChanged_();
        break;
    }
    case 0x420: idp_ = v; break;
    case 0x424: odp_ = v; break;
    case 0x428: icnt_ = uint16_t(v); break;
    case 0x42C: ocnt_ = uint16_t(v); break;
    case 0x430: dmac_ = uint8_t(v); break;
    default: break;
    }
}

void Dsp3210::advanceTimer(uint64_t clocks) {
    // tcon (IM Table 10-11): E/HN bit 0, R/SN bit 1, SRC bits 7-5 (000
    // CKI/2, 001 CKI/4; the BIO0 edge sources count nothing here, as nothing
    // drives BIO0).
    if (!(tcon_ & 1u)) return;
    const unsigned src = (tcon_ >> 5) & 7u;
    const unsigned divide = src == 0 ? 2 : src == 1 ? 4 : 0;
    if (!divide) return;
    timerPrescale_ += clocks;
    uint64_t ticks = timerPrescale_ / divide;
    timerPrescale_ %= divide;
    while (ticks) {
        if (timer_ == 0) {
            if (!(tcon_ & 2u)) return;
            timer_ = timerInitial_;
            if (timer_ == 0) return;
        }
        const uint64_t step = std::min<uint64_t>(ticks, timer_);
        timer_ -= uint32_t(step);
        ticks -= step;
        if (timer_ == 0) {
            timerPending_ = true;  // "TIMER counted to zero" (IM Table 7-2)
            if (tcon_ & 2u) timer_ = timerInitial_;
            else return;
        }
    }
}

// --- run ---

uint64_t Dsp3210::run(uint64_t clocks) {
    uint64_t used = 0;
    while (used < clocks) {
        if (!restnHigh_ || stopped_) return clocks;
        if (waiting_ && !pendingInterrupt()) {
            // waiti: nothing runs until an interrupt (IM 7.4). A timer
            // reaching zero within the slice wakes it at the slice's end.
            advanceTimer(clocks - used);
            if (!pendingInterrupt()) return clocks;
            used = clocks;
            break;
        }
        clocksThisInstruction_ = 0;
        step();
        const uint64_t c = std::max<uint64_t>(kClocksPerInstruction, clocksThisInstruction_);
        used += c;
        advanceTimer(c);
    }
    return used;
}

unsigned Dsp3210::pendingInterrupt() const {
    // Single-level interrupts, EXT0 highest, EXT1 lowest (IM Table 7-2);
    // the request pins are active low.
    if ((emr_ & kEmrExt0) && !irqPin_[0]) return kVecExt0;
    if ((emr_ & kEmrTimer) && timerPending_) return kVecTimer;
    if ((emr_ & kEmrExt1) && !irqPin_[1]) return kVecExt1;
    return 0;
}

void Dsp3210::step() {
    // DA memory writes issued four instructions ago land now.
    if (pendingCount_) {
        unsigned kept = 0;
        for (unsigned i = 0; i < pendingCount_; ++i) {
            const PendingWrite p = pending_[i];
            if (p.at <= instructions_) writeMem(p.address, p.bytes, p.value);
            else pending_[kept++] = p;
        }
        pendingCount_ = kept;
    }

    if (waiting_) {
        // "When any unmasked interrupt exception is detected, the processor
        // exits the wait-for-interrupt mode and executes the instruction
        // following the waiti instruction before branching" (IM 7.4).
        waiting_ = false;
        wakeLatent_ = true;
    } else if (!wakeLatent_ && !blockInterrupt_ && level_ == Level::Base) {
        if (const unsigned v = pendingInterrupt()) {
            takeInterrupt(v);
            return;
        }
    }
    blockInterrupt_ = false;
    wakeLatent_ = false;

    const uint32_t address = pc_;
    uint32_t word = 0;
    excepted_ = false;
    if (executeIrsh_) {
        word = irsh_;
        executeIrsh_ = false;
    } else if (!readMem(address, 4, word)) {
        ++instructions_;
        return;  // the bus error has been taken
    }
    if (trace_) trace_(address, word);
    npcNext_ = npc_ + 4;
    branched_ = false;
    redirected_ = false;
    execute(word, address);
    if (!excepted_ && !redirected_) {
        if (doActive_ && !branched_ && address == doEnd_) {
            if (--doLeft_ > 0) {
                pc_ = doTop_;
                npc_ = doTop_ + 4;
            } else {
                doActive_ = false;
                pc_ = npc_;
                npc_ = npcNext_;
            }
        } else {
            pc_ = npc_;
            npc_ = npcNext_;
        }
    }
    for (unsigned i = 2; i > 0; --i) accHistory_[i] = accHistory_[i - 1];
    accHistory_[0] = acc_;
    for (unsigned i = 3; i > 0; --i) dauFlagHistory_[i] = dauFlagHistory_[i - 1];
    dauFlagHistory_[0] = dauFlags_;
    ++instructions_;
}

void Dsp3210::takeInterrupt(unsigned vector) {
    // shadow state, save pc, mask interrupts, go to evtp + offset (IM 7.5.1)
    shadow_.acc = acc_;
    shadow_.dauc = dauc_;
    shadow_.cau = cauFlags_;
    shadow_.dau = dauFlags_;
    shadow_.ctr = ctr_;
    shadow_.doActive = doActive_;
    shadow_.doTop = doTop_;
    shadow_.doEnd = doEnd_;
    shadow_.doLeft = doLeft_;
    uint32_t word = 0;
    if (executeIrsh_) word = irsh_;
    else {
        uint32_t off = 0;
        if (onChip(pc_, off) || bus_.read) {
            const bool keep = excepted_;
            readMem(pc_, 4, word);
            excepted_ = keep;
        }
    }
    irsh_ = word;
    executeIrsh_ = false;
    pcsh_ = npc_;
    doActive_ = false;
    level_ = Level::Interrupt;
    if (vector == kVecTimer) timerPending_ = false;
    pc_ = r_[22] + 8u * vector;
    npc_ = pc_ + 4;
    clocksThisInstruction_ += 2 * kClocksPerInstruction;
    instructions_ += 2;
    servicing_ = vector;
    updateIack();
}

void Dsp3210::updateIack() {
    uint8_t pins = 0;
    if (emr_ & 1u) {
        // SL: "select processor level to be visible on IACK[1-0]" (IM Table 7-2)
        switch (level_) {
        case Level::Base: pins = 0; break;
        case Level::Interrupt: pins = 1; break;
        case Level::MaskableError: case Level::Error: pins = 2; break;
        case Level::DoubleError: pins = 3; break;
        }
    } else if (level_ == Level::DoubleError) {
        pins = 3;  // "IACK0 and IACK1 both asserted" (IM 7.5.2.1)
    } else if (level_ == Level::Interrupt) {
        if (servicing_ == kVecExt0) pins = 1;
        else if (servicing_ == kVecExt1) pins = 2;
    }
    const uint8_t rose = uint8_t(pins & ~iackPins_);
    iackPins_ = pins;
    if (iack_) {
        if (rose & 1u) iack_(0);
        if (rose & 2u) iack_(1);
    }
}

void Dsp3210::raiseError(unsigned vector) {
    const bool maskable = vector >= kVecAddress;
    if (maskable) {
        const uint16_t bit = uint16_t(1u << vector);
        if (!(emr_ & bit)) return;
        // "If during error exception processing of a maskable error or
        // non-maskable error another maskable error is detected, the
        // processor will ignore it" (IM 7.5.2.1).
        if (level_ == Level::MaskableError || level_ == Level::Error) return;
    } else if (level_ == Level::Error) {
        // A non-maskable error in a non-maskable error level: "double error
        // exception ... can only be left by asserting the RESTN pin".
        level_ = Level::DoubleError;
        stopped_ = true;
        excepted_ = true;
        updateIack();
        return;
    }
    // IM 7.5.2 and Table 7-3: abort, end do loops, disable DMA and the timer,
    // "call evtp + offset (r20)" with r20 the prefetched instruction's pc.
    doActive_ = false;
    waiting_ = false;
    tcon_ &= uint8_t(~1u);
    dmac_ &= uint8_t(~0x11u);
    pcw_ &= uint16_t(~kPcwWriteLock);
    r_[20] = npc_;
    pc_ = r_[22] + 8u * vector;
    npc_ = pc_ + 4;
    level_ = maskable ? Level::MaskableError : Level::Error;
    excepted_ = true;
    clocksThisInstruction_ += 2 * kClocksPerInstruction;
    updateIack();
}

// --- registers ---

uint32_t Dsp3210::readReg(unsigned code, uint32_t address) const {
    if (code == kCodePc) return address + 8;  // the rom's start-up stub needs pc + 8
    if (code == kCodeMinus) return 0xFFFFFFFFu;
    if (code == kCodePlus) return 1;
    if (code == kCodePcsh) return level_ == Level::Interrupt ? pcsh_ : address + 8;
    const int i = regIndex(code);
    return i < 0 ? 0 : r_[unsigned(i)];
}

void Dsp3210::writeReg(unsigned code, uint32_t v) {
    if (code == kCodePcsh) {
        pcsh_ = v;
        return;
    }
    const int i = regIndex(code);
    if (i > 0) r_[unsigned(i)] = v;
}

bool Dsp3210::condition(unsigned c) const {
    const uint8_t f = cauFlags_;
    const bool n = f & kCauN, z = f & kCauZ, v = f & kCauV, cy = f & kCauC;
    // DAU conditions see the flags of a DA instruction "no sooner than four
    // instructions prior to the test" (IM 4.4.2 item 4).
    const uint8_t d = dauFlagHistory_[3];
    const bool N = d & kDauN, Z = d & kDauZ, U = d & kDauU, V = d & kDauV;
    switch (c) {
    case 0: return false;
    case 1: return true;
    case 2: return !n;
    case 3: return n;
    case 4: return !z;
    case 5: return z;
    case 6: return !v;
    case 7: return v;
    case 8: return !cy;
    case 9: return cy;
    case 10: return !(n ^ v);
    case 11: return n ^ v;
    case 12: return !(z || (n ^ v));
    case 13: return z || (n ^ v);
    case 14: return !(cy || z);
    case 15: return cy || z;
    case 16: return !U;
    case 17: return U;
    case 18: return !N;
    case 19: return N;
    case 20: return !Z;
    case 21: return Z;
    case 22: return !V;
    case 23: return V;
    case 24: return !(N || Z);
    case 25: return N || Z;
    case 32: return true;   // ibe: nothing received
    case 33: return false;  // ibf
    case 34: return false;  // obf
    case 35: return true;   // obe
    case 40: return true;   // syc: SY low
    case 41: return false;
    case 42: return true;   // fbc
    case 43: return false;
    case 44: return !irqPin_[0];
    case 45: return irqPin_[0];
    case 46: return !irqPin_[1];
    case 47: return irqPin_[1];
    default: return false;
    }
}

uint32_t Dsp3210::readIo(unsigned code) const {
    switch (code) {
    case kIoPs: return ps();
    case kIoEmr: return emr_;
    case kIoPcw: return pcw_;
    case kIoDauc: return dauc_;
    case kIoCtr: return ctr_;
    default: return 0;
    }
}

void Dsp3210::writeIo(unsigned code, unsigned size, uint32_t v) {
    // "When the destination is an IO register, only the number of IO register
    // bits specified by the size of the transfer are affected" (IM 4-10).
    const uint32_t mask = sizeMask(size);
    auto merge = [&](uint32_t old) { return (old & ~mask) | (v & mask); };
    switch (code) {
    case kIoPs: {
        const uint32_t p = merge(ps());
        cauFlags_ = uint8_t(p & 0x0F);
        dauFlags_ = uint8_t(p & 0xF0);
        break;
    }
    case kIoEmr: emr_ = uint16_t(merge(emr_)); updateIack(); break;
    case kIoPcw:
        if (!(pcw_ & kPcwWriteLock)) pcw_ = uint16_t(merge(pcw_));
        break;
    case kIoDauc: dauc_ = uint8_t(merge(dauc_) & 0x7F); break;
    case kIoCtr: ctr_ = uint8_t(merge(ctr_) & 0x3F); break;
    case kIoSpc:
        if (size == 1) {
            // sftrst, "spc=(byte)r0": "changes the processor level to the
            // base level" (IM 4-72, 7-9).
            level_ = Level::Base;
            servicing_ = 0;
            updateIack();
        } else if (size == 4) {
            // waiti, "spc=(long)r0": "If an interrupt is pending when the
            // waiti instruction is executed, the waiti instruction is
            // ignored" (IM 4-85).
            if (!pendingInterrupt()) waiting_ = true;
        }
        break;
    default: break;
    }
}

unsigned Dsp3210::postModify(unsigned i, unsigned size) const {
    // DA X/Y/Z fields (IM Table 10-3): 000 none, 001-101 r15-r19, 110 minus
    // the operand's size, 111 plus it.
    if (i == 0) return 0;
    if (i <= 5) return r_[15 + i - 1];
    return i == 6 ? uint32_t(-int32_t(size)) : size;
}

// --- ca ---

void Dsp3210::alu(unsigned f, bool longOp, unsigned rd, uint32_t a, uint32_t b, bool store) {
    // IM Table 10-2 "F"; flags per IM Table 4-1 (16-bit operations take n
    // from bit 15 and sign-extend the result from bit 15, IM 4-21).
    const unsigned width = longOp ? 32 : 16;
    const uint64_t mask = longOp ? 0xFFFFFFFFull : 0xFFFFull;
    const uint64_t sign = longOp ? 0x80000000ull : 0x8000ull;
    const uint64_t A = a & mask, B = b & mask;
    const bool carryIn = cauFlags_ & kCauC;
    uint64_t r = 0;
    bool c = false, v = false;
    bool zeroExtend = false;
    switch (f) {
    case 0x0:  // +
        r = A + B;
        c = (r >> width) & 1u;
        v = (~(A ^ B) & (A ^ r) & sign) != 0;
        break;
    case 0x2:  // reverse subtract: b - a
    case 0x4:  // subtract: a - b
    case 0x7: {  // compare
        const uint64_t x = f == 0x2 ? B : A, y = f == 0x2 ? A : B;
        r = x - y;
        c = y > x;  // borrow: "-rS ... c = 0 for rS = 0x00000000" (IM 4-83)
        v = ((x ^ y) & (x ^ r) & sign) != 0;
        if (f == 0x7) store = false;
        break;
    }
    case 0x3: {  // # carry reverse add: "the carry propagating from MSB to LSB" (IM 4-24)
        auto reverse = [width](uint64_t x) {
            uint64_t y = 0;
            for (unsigned i = 0; i < width; ++i) y |= ((x >> i) & 1u) << (width - 1 - i);
            return y;
        };
        const uint64_t s = reverse(A) + reverse(B);
        c = (s >> width) & 1u;
        r = reverse(s & mask);
        break;
    }
    case 0x1: r = A << (B & 31u); zeroExtend = true; break;           // <<n
    case 0xC: r = A >> (B & 31u); zeroExtend = true; break;           // >>n logical
    case 0xD: {                                                         // $>>n arithmetic
        const int64_t s = longOp ? int64_t(int32_t(uint32_t(A))) : int64_t(int16_t(uint16_t(A)));
        r = uint64_t(s >> (B & 31u));
        break;
    }
    case 0x9:  // >>>1: rotate right through carry (IM 4-67)
        r = (A >> 1) | (carryIn ? sign : 0);
        c = A & 1u;
        break;
    case 0xB:  // <<<1: rotate left through carry (IM 4-66)
        r = (A << 1) | (carryIn ? 1u : 0u);
        c = (A & sign) != 0;
        v = ((A ^ (A << 1)) & sign) != 0;
        break;
    case 0x6: r = A & ~B; break;  // &~
    case 0x8: r = A ^ B; break;
    case 0xA: r = A | B; break;
    case 0xE: r = A & B; break;
    case 0xF: r = A & B; store = false; break;  // bit test
    default: return;  // 0101 reserved
    }
    r &= mask;
    uint8_t flags = 0;
    if (r & sign) flags |= kCauN;
    if (r == 0) flags |= kCauZ;
    if (v) flags |= kCauV;
    if (c) flags |= kCauC;
    cauFlags_ = flags;
    if (!store) return;
    uint32_t result = uint32_t(r);
    if (!longOp && !zeroExtend) result = uint32_t(sext16(result));
    writeReg(rd, result);
}

void Dsp3210::execute(uint32_t w, uint32_t address) {
    const unsigned op = w >> 26;
    // "Seven of the 64 possible opcodes are defined to be illegal" (IM
    // 7.5.3.2).
    switch (op) {
    case 0x00: case 0x01: case 0x02: case 0x0F: case 0x16: case 0x17: case 0x22:
        raiseError(kVecIllegal);
        return;
    default: break;
    }
    const unsigned top3 = w >> 29;
    if (top3 >= 1 && top3 <= 3) executeDa(w);
    else executeCa(w, address);
}

void Dsp3210::executeCa(uint32_t w, uint32_t address) {
    const unsigned op = w >> 26;
    const bool bit25 = (w >> 25) & 1u;
    const uint32_t n16 = w & 0xFFFFu;
    const uint32_t sn16 = uint32_t(sext16(n16));
    const unsigned f21 = (w >> 21) & 0x1Fu, f16 = (w >> 16) & 0x1Fu;
    switch (op) {
    case 0x20: case 0x21: {
        // 0b/1b: if (C) goto rB + N; return is goto rM; ireturn is "if(true)
        // goto pcsh" (IM 4-58).
        const unsigned c = (w >> 21) & 0x3Fu;
        if (f16 == kCodePcsh && c == 1 && level_ == Level::Interrupt) {
            acc_ = shadow_.acc;
            dauc_ = shadow_.dauc;
            cauFlags_ = shadow_.cau;
            dauFlags_ = shadow_.dau;
            ctr_ = shadow_.ctr;
            doActive_ = shadow_.doActive;
            doTop_ = shadow_.doTop;
            doEnd_ = shadow_.doEnd;
            doLeft_ = shadow_.doLeft;
            level_ = Level::Base;
            servicing_ = 0;
            updateIack();
            // "the instruction following the ireturn in memory is not
            // executed. The instruction that was fetched prior to the
            // interrupt is executed in its place."
            executeIrsh_ = true;
            pc_ = pcsh_ - 4;
            npc_ = pcsh_;
            redirected_ = true;
            blockInterrupt_ = true;
            return;
        }
        if (condition(c)) branch(readReg(f16, address) + sn16);
        return;
    }
    case 0x03: {
        // 3a: if (rM-- >= 0) goto rB + N (IM 4-49).
        const uint32_t v = readReg(f21, address);
        writeReg(f21, v - 1);
        if (int32_t(v) >= 0) branch(readReg(f16, address) + sn16);
        return;
    }
    case 0x23: {
        // 3b/3c: do K, {L, rM}: "the next K + 1 instructions L + 1 (or rM + 1)
        // times" (IM 4-31). No latency.
        const unsigned k = (w >> 11) & 0x7Fu;
        const uint32_t count = bit25 ? (readReg(w & 0x1Fu, address) & 0x7FFu) : (w & 0x7FFu);
        doActive_ = true;
        doTop_ = address + 4;
        doEnd_ = address + 4 * (k + 1);
        doLeft_ = count + 1;
        return;
    }
    case 0x04: {
        // 4a: call rB + N (rM); rM written before the latent one
        const uint32_t target = readReg(f16, address) + sn16;
        writeReg(f21, address + 8);
        branch(target);
        return;
    }
    case 0x24: {
        // 4b: rD = (long) rS <<| N: "Shift 16-bit immediate left 16 places
        // and OR" (IM Table 4-8), nz, v = c = 0.
        const uint32_t r = (n16 << 16) | readReg(f16, address);
        cauFlags_ = uint8_t((r & 0x80000000u ? kCauN : 0) | (r == 0 ? kCauZ : 0));
        writeReg(f21, r);
        return;
    }
    case 0x05: case 0x25:
        // 5a/5b: rD = rS3 + N.
        alu(0x0, op == 0x25, f21, readReg(f16, address), sn16, true);
        return;
    case 0x06: case 0x26: {
        const bool longOp = op == 0x26;
        const unsigned f = (w >> 21) & 0xFu, rd = f16;
        if (bit25) {
            // 6c/6d: rD = rD op N.
            alu(f, longOp, rd, readReg(rd, address), sn16, true);
        } else {
            // 6a/6b: [if (C)] rD = rS1 op rS2.
            const unsigned c = (w >> 5) & 0x3Fu;
            if (!condition(c)) return;
            // rS2 codes 10110/10111 are "-n"/"+n" (IM Table 10-2): 1 in
            // "rD1 = rS {+,-}1" ("rD1 is r0-r20 and r22"), and 4 in "sp =
            // (long) sp {++,--}", "by 4" (IM 4-10), the stack pointer r21.
            const unsigned s2 = w & 0x1Fu;
            uint32_t b = readReg(s2, address);
            if (rd == kCodeSp && (s2 == kCodeMinus || s2 == kCodePlus)) {
                b = s2 == kCodeMinus ? uint32_t(-4) : 4u;
                blockInterrupt_ = true;  // "Interrupts are disabled for one instruction cycle"
            }
            alu(f, longOp, rd, readReg((w >> 11) & 0x1Fu, address), b, true);
        }
        return;
    }
    case 0x07:
        if (!bit25) { move(w, address); return; }
        raiseError(kVecIllegal);
        return;
    case 0x27:
        move(w, address);
        return;
    default: break;
    }
    switch (w >> 29) {
    case 5: {
        // 8a: goto rB + M (M = Ne || N, 24 bits).
        const uint32_t m = (((w >> 21) & 0xFFu) << 16) | n16;
        branch(readReg(f16, address) + m);
        return;
    }
    case 6:
        // 8b: rD = (ushort24) M; no flags (IM Table 4-9).
        writeReg(f16, (((w >> 21) & 0xFFu) << 16) | n16);
        return;
    case 7: {
        // 8c: call M (rM).
        const uint32_t m = (((w >> 21) & 0xFFu) << 16) | n16;
        writeReg(f16, address + 8);
        branch(m);
        return;
    }
    default: break;
    }
    raiseError(kVecIllegal);
}

void Dsp3210::move(uint32_t w, uint32_t address) {
    // Formats 7a-7d (IM Table 10-1), sizes W (Table 10-2): 000 unsigned
    // byte, 001 signed byte, 010 unsigned short, 011 short, 100 high byte,
    // 111 long.
    const bool toMemory = (w >> 24) & 1u;  // T: 1 "data moved from a register"
    const unsigned wsize = (w >> 21) & 7u;
    const unsigned bytes = wsize <= 1 || wsize == 4 ? 1 : wsize <= 3 ? 2 : 4;
    if (wsize == 5 || wsize == 6) { raiseError(kVecIllegal); return; }
    const unsigned rh = (w >> 16) & 0x1Fu;
    const bool format7a = (w >> 31) == 0;
    const bool format7d = ((w >> 25) & 1u) && !format7a;
    const bool ioRegister = !format7a && !format7d && ((w >> 10) & 1u);

    auto extend = [wsize](uint32_t v) -> uint32_t {
        switch (wsize) {
        case 0: return v & 0xFFu;
        case 1: return uint32_t(sext8(v));
        case 2: return v & 0xFFFFu;
        case 3: return uint32_t(sext16(v));
        case 4: return (v & 0xFFu) << 8;  // "(hbyte) put the byte in bits 15-8"
        default: return v;
        }
    };
    auto narrow = [wsize](uint32_t v) -> uint32_t {
        switch (wsize) {
        case 0: case 1: return v & 0xFFu;
        case 4: return (v >> 8) & 0xFFu;
        case 2: case 3: return v & 0xFFFFu;
        default: return v;
        }
    };
    auto loadFlags = [this](uint32_t v) {
        cauFlags_ = uint8_t((v & 0x80000000u ? kCauN : 0) | (v == 0 ? kCauZ : 0));
    };

    if (ioRegister) {
        // 7b: register <-> IO register.
        const unsigned ior = w & 0x1Fu;
        if (toMemory) writeIo(ior, bytes, readReg(rh, address));
        else writeReg(rh, extend(readIo(ior)));
        blockInterrupt_ = true;
        return;
    }
    uint32_t ea = 0;
    if (format7a) {
        // "*L ... concatenated with the upper 16-bits representing the
        // location of on-chip memory resources (0x0000 or 0x5003, based on
        // pcw[10])" (IM 4-59).
        ea = ((pcw_ & kPcwComputerMode) ? 0u : kOnChipProcessorBase) | (w & 0xFFFFu);
    } else {
        ea = readReg((w >> 11) & 0x1Fu, address);
    }
    if (toMemory) {
        const uint32_t v = format7d ? readIo(rh) : readReg(rh, address);
        writeMem(ea, bytes, narrow(v));
    } else {
        uint32_t v = 0;
        if (!readMem(ea, bytes, v)) return;
        if (format7d) writeIo(rh, bytes, v);
        else {
            const uint32_t x = extend(v);
            writeReg(rh, x);
            loadFlags(x);
        }
        // "This instruction disables interrupts for one instruction cycle"
        blockInterrupt_ = true;
    }
    if (!format7a) {
        const unsigned rp = (w >> 11) & 0x1Fu, ri = w & 0x1Fu;
        uint32_t step = 0;
        if (ri == kCodeMinus) step = uint32_t(-int32_t(bytes));
        else if (ri == kCodePlus) step = bytes;
        else if (ri != 0) step = readReg(ri, address);
        if (step) writeReg(rp, readReg(rp, address) + step);
    }
}

// --- da ---

bool Dsp3210::fetchMemory(unsigned field, unsigned size, uint32_t& v) {
    const unsigned p = field >> 3, i = field & 7u;
    if (p == 0 || p == 15) return false;
    const uint32_t a = r_[p];
    const bool ok = readMem(a, size, v);
    r_[p] = a + postModify(i, size);
    return ok;
}

bool Dsp3210::fetchOperand(unsigned field, unsigned size, uint64_t& raw, bool forMultiplier) {
    const unsigned p = field >> 3, i = field & 7u;
    if (p == 0) {
        raw = i < 4 ? (forMultiplier ? multiplierView(i) : acc_[i]) : 0;
        return true;
    }
    uint32_t v = 0;
    const bool ok = fetchMemory(field, size, v);
    raw = wordToRaw40(v);
    return ok;
}

bool Dsp3210::zWrite(unsigned field, unsigned size, uint32_t v) {
    unsigned p = field >> 3;
    const unsigned i = field & 7u;
    // z pointer 1111: y's pointer register (derived from VCOS)
    // the table says "not allowed"; apple's dsp code depends on it
    if (p == 15) p = yPointer_;
    if (p == 0 || p == 15) return true;  // 0000111: "no write"
    const uint32_t a = r_[p];
    r_[p] = a + postModify(i, size);
    // "the value written is not available to be read from that location
    // until four instructions later" (IM 4.4.2 item 1).
    if (pendingCount_ < pending_.size())
        pending_[pendingCount_++] = PendingWrite{instructions_ + 4, a, size, v};
    else
        writeMem(a, size, v);
    return true;
}

namespace {
struct Product { __int128 m; int e; };
/// A multiplier input: "If an accumulator is input to the multiplier, its
/// guard bits are first truncated" (IM 8-10); 24-bit mantissa.
Product multiplierInput(int64_t m, int e) { return {(__int128)(m >> 8), e + 8}; }
}  // namespace

void Dsp3210::executeDa(uint32_t w) {
    yPointer_ = ((w >> 7) & 0x7Fu) >> 3;  // for a Z field of p = 1111 (zWrite)
    if ((w >> 27) == 0x0F) {
        special((w >> 23) & 0xFu, (w >> 21) & 3u, (w >> 7) & 0x7Fu, w & 0x7Fu);
        return;
    }
    const unsigned format = w >> 29;
    const unsigned m = (w >> 26) & 7u;
    const bool negateAdder = (w >> 24) & 1u, negateProduct = (w >> 23) & 1u;
    const unsigned n = (w >> 21) & 3u, xf = (w >> 14) & 0x7Fu, yf = (w >> 7) & 0x7Fu, zf = w & 0x7Fu;

    auto constant = [](unsigned code, Num& out) {
        if (code == 4) { out = {0, 0}; return true; }                        // 0.0
        if (code == 5) { out = {int64_t(1) << 31, -31}; return true; }        // 1.0
        return false;
    };

    Num mulA{}, mulB{}, adder{};
    uint64_t rawX = 0, rawY = 0;
    uint32_t zValue = 0;
    bool zIsResult = true;
    if (format == 1 && m == 6) {
        // Format 4, FADD-TAP: aN = [-](Z = Y) {+,-} X, X through the
        // multiplier with 1.0 (IM 4-35: "[-] Y {+,-} 1.0 * X").
        if (!fetchOperand(xf, 4, rawX, true)) return;
        if (!fetchOperand(yf, 4, rawY, false)) return;
        mulA = {int64_t(1) << 31, -31};
        mulB = decode40(rawX);
        adder = decode40(rawY);
        zValue = raw40ToWord(rawY);
        zIsResult = false;
    } else if (format == 1) {
        // Format 1: aN = [-]Y {+,-} aM * X, aM or a constant into the
        // multiplier, Y the adder input (IM 4-37 and following).
        if (!constant(m, mulA)) mulA = decode40(multiplierView(m));
        if (!fetchOperand(xf, 4, rawX, true)) return;
        if (!fetchOperand(yf, 4, rawY, false)) return;
        mulB = decode40(rawX);
        adder = decode40(rawY);
    } else {
        // Formats 2 and 3: aN = [-]aM {+,-} Y * X; format 2 writes Y to Z
        // (FMULT-ACC-TAP), format 3 the result.
        if (!fetchOperand(xf, 4, rawX, true)) return;
        if (!fetchOperand(yf, 4, rawY, true)) return;
        mulA = decode40(rawY);
        mulB = decode40(rawX);
        if (!constant(m, adder)) adder = decode40(acc_[m & 3u]);
        if (format == 2) {
            zValue = raw40ToWord(rawY);
            zIsResult = false;
        }
    }

    // The product: 24-bit by 24-bit, "Truncate 14 LSBs" (IM Figure 8-9).
    const Product pa = multiplierInput(mulA.m, mulA.e), pb = multiplierInput(mulB.m, mulB.e);
    __int128 pm = pa.m * pb.m;
    int pe = pa.e + pb.e;
    pm >>= 14;
    pe += 14;
    if (negateProduct) pm = -pm;
    __int128 am = adder.m;
    int ae = adder.e;
    if (negateAdder) am = -am;
    // The adder: the full 40-bit operand and the product, normalized
    // (IM 8-11). Exact sum, then truncation to the accumulator's 31 fraction
    // bits; a term more than 90 binary places below the other is lost.
    __int128 sum = 0;
    int se = 0;
    if (pm == 0) { sum = am; se = ae; }
    else if (am == 0) { sum = pm; se = pe; }
    else {
        se = std::min(ae, pe);
        const int da = ae - se, dp = pe - se;
        if (da > 90) { sum = pm; se = pe; }
        else if (dp > 90) { sum = am; se = ae; }
        else sum = (am << da) + (pm << dp);
    }
    const uint64_t result = encode40(sum, se, true);
    acc_[n] = result;
    if (zIsResult) zValue = raw40ToWord(result);
    zWrite(zf, 4, zValue);
}

int64_t Dsp3210::toInteger(uint64_t raw, int64_t lo, int64_t hi) const {
    // rounding: dauc[5-4]; table 10-5 wins over 4-56
    const Num v = decode40(raw);
    if (v.m == 0) return 0;
    int64_t q = 0;
    if (v.e >= 0) {
        if (v.e > 30) return v.m < 0 ? lo : hi;
        const __int128 big = (__int128)v.m << v.e;
        if (big < lo) return lo;
        if (big > hi) return hi;
        return int64_t(big);
    }
    const int shift = -v.e;
    if (shift >= 63) {
        q = v.m < 0 ? -1 : 0;
        const unsigned mode = (dauc_ >> 4) & 3u;
        if ((mode & 1u) == 0) q = 0;                // the half bit is beyond: rounds to 0
        else if (mode == 3) q = 0;                  // towards zero
    } else {
        q = v.m >> shift;
        const int64_t frac = v.m & ((int64_t(1) << shift) - 1);
        const bool half = (v.m >> (shift - 1)) & 1;
        const unsigned mode = (dauc_ >> 4) & 3u;
        if ((mode & 1u) == 0) q += half ? 1 : 0;
        else if (mode == 3 && v.m < 0 && frac) q += 1;
    }
    return std::clamp(q, lo, hi);
}

uint64_t Dsp3210::fromInteger(int64_t v) { return encode40((__int128)v, 0, true); }

namespace {
// companding (IM 8.2.4.2); mu-law all bits inverted
void muLawDecode(uint8_t b, bool& negative, __int128& m, int& e) {
    const unsigned c = uint8_t(~b);
    negative = (c >> 7) & 1u;
    const unsigned N = (c >> 4) & 7u, M = c & 15u;
    // (16.5 + M) * 2^N - 16.5, in halves
    m = ((__int128)(33 + 2 * M) << N) - 33;
    e = -1;
}
void aLawDecode(uint8_t b, bool& negative, __int128& m, int& e) {
    const unsigned c = b ^ 0x55u;
    negative = !((b >> 7) & 1u);
    const unsigned N = (c >> 4) & 7u, M = c & 15u;
    if (N == 0) { m = 1 + 2 * M; e = 0; }               // (0.5 + M) * 2
    else { m = (__int128)(33 + 2 * M) << N; e = -1; }   // (16.5 + M) * 2^N
}
uint8_t muLawEncode(double v) {
    const bool negative = v < 0;
    const double x = std::fabs(v) + 16.5;
    unsigned N = 0;
    while (N < 7 && x >= 16.5 * double(1u << (N + 1))) ++N;
    int M = int(std::floor(x / double(1u << N) - 16.5));
    M = std::clamp(M, 0, 15);
    return uint8_t(~((negative ? 0x80u : 0u) | (N << 4) | unsigned(M)));
}
uint8_t aLawEncode(double v) {
    const bool negative = v < 0;
    const double t = std::fabs(v);
    unsigned N = 0;
    int M = 0;
    if (t < 33.0) {
        M = std::clamp(int(std::floor(t / 2.0 - 0.5)), 0, 15);
    } else {
        N = 1;
        while (N < 7 && t >= 16.5 * double(1u << (N + 1))) ++N;
        M = std::clamp(int(std::floor(t / double(1u << N) - 16.5)), 0, 15);
    }
    const unsigned c = (N << 4) | unsigned(M);
    return uint8_t((c ^ 0x55u) | (negative ? 0u : 0x80u));
}
}  // namespace

void Dsp3210::special(unsigned g, unsigned n, unsigned yf, unsigned zf) {
    // Format 5 (IM Table 10-3 "G").
    switch (g) {
    case 0x0: {  // ic: companded or linear byte to float (NZ, V = U = 0)
        uint32_t b = 0;
        if ((yf >> 3) == 0) b = uint32_t(acc_[yf & 3u] >> 32) & 0xFFu;  // "the most significant byte"
        else if (!fetchMemory(yf, 1, b)) return;
        __int128 m = 0;
        int e = 0;
        bool negative = false;
        if (dauc_ & 4u) { m = b; e = 0; }                        // x1xx unsigned linear
        else if (dauc_ & 1u) aLawDecode(uint8_t(b), negative, m, e);
        else muLawDecode(uint8_t(b), negative, m, e);
        if (negative) m = -m;
        acc_[n] = encode40(m, e, true);
        zWrite(zf, 4, raw40ToWord(acc_[n]));
        return;
    }
    case 0x1: {  // oc: float to a byte in the accumulator's top byte; no flags
        uint64_t raw = 0;
        if (!fetchOperand(yf, 4, raw, false)) return;
        const Num v = decode40(raw);
        const double d = std::ldexp(double(v.m), v.e);
        uint8_t out = 0;
        if (dauc_ & 8u) out = uint8_t(toInteger(raw, 0, 255));   // 1xxx unsigned linear
        else if (dauc_ & 2u) out = aLawEncode(d);
        else out = muLawEncode(d);
        acc_[n] = uint64_t(out) << 32;
        zWrite(zf, 1, out);
        return;
    }
    case 0x2: case 0x8: {  // float16, float32: integer to float (NZ00)
        const unsigned size = g == 0x2 ? 2 : 4;
        int64_t value = 0;
        if ((yf >> 3) == 0) {
            const uint64_t a = acc_[yf & 3u];
            value = size == 2 ? sext16(uint32_t(a >> 24)) : int32_t(uint32_t(a >> 8));
        } else {
            uint32_t v = 0;
            if (!fetchMemory(yf, size, v)) return;
            value = size == 2 ? sext16(v) : int32_t(v);
        }
        acc_[n] = fromInteger(value);
        zWrite(zf, 4, raw40ToWord(acc_[n]));
        return;
    }
    case 0x3: case 0x9: {  // int16, int32: float to integer, saturated; no flags
        uint64_t raw = 0;
        if (!fetchOperand(yf, 4, raw, false)) return;
        if (g == 0x3) {
            const int64_t v = toInteger(raw, -32768, 32767);
            // "stored in the upper 16 bits of an accumulator ... The lower
            // portion of aN contains unpredictable data" (IM 4-56): here 0.
            acc_[n] = (uint64_t(uint16_t(v)) << 24);
            zWrite(zf, 2, uint16_t(v));
        } else {
            const int64_t v = toInteger(raw, INT32_MIN, INT32_MAX);
            acc_[n] = uint64_t(uint32_t(v)) << 8;
            zWrite(zf, 4, uint32_t(v));
        }
        return;
    }
    case 0x4: {  // round: 40 to 32 bits, to nearest, ties up (IM 4-68)
        uint64_t raw = 0;
        if (!fetchOperand(yf, 4, raw, false)) return;
        const Num v = decode40(raw);
        if (v.m == 0) { acc_[n] = encode40(0, 0, true); }
        else {
            const __int128 m24 = ((__int128)v.m + 128) >> 8;
            acc_[n] = encode40(m24 << 8, v.e, true);
        }
        zWrite(zf, 4, raw40ToWord(acc_[n]));
        return;
    }
    case 0x5: case 0x6: case 0x7: {  // ifalt, ifaeq, ifagt
        uint64_t raw = 0;
        if (!fetchOperand(yf, 4, raw, false)) return;
        // "the result of the most recent DA instruction" (IM 4-52): no latency.
        const bool N = dauFlags_ & kDauN, Z = dauFlags_ & kDauZ;
        const bool take = g == 0x5 ? N : g == 0x6 ? Z : !(N || Z);
        if (take) acc_[n] = raw;
        // dauc[6] COND: 0 the Z write happens anyway ("the previous value of
        // aN is stored"), 1 only with the assignment.
        if (take || !(dauc_ & 0x40u)) zWrite(zf, 4, raw40ToWord(acc_[n]));
        else zWrite(0x07, 4, 0);
        return;
    }
    case 0xC: {  // ieee: DSP32 to IEEE 754 single (IM 4-51, 8-12); no flags
        uint64_t raw = 0;
        if (!fetchOperand(yf, 4, raw, false)) return;
        const Num v = decode40(wordToRaw40(raw40ToWord(raw)));
        uint32_t out = 0;
        if (v.m != 0) {
            const bool negative = v.m < 0;
            uint64_t mag = uint64_t(negative ? -v.m : v.m) >> 8;  // 24 bits (25 for -2.0)
            int e = v.e + 8;
            while (mag >= (uint64_t(1) << 24)) { mag >>= 1; ++e; }
            const int exponent = e + 23 + 127;
            if (exponent >= 255) out = (negative ? 0x80000000u : 0) | 0x7F7FFFFFu;
            else if (exponent > 0) out = (negative ? 0x80000000u : 0) | (uint32_t(exponent) << 23) |
                                         uint32_t(mag & 0x7FFFFFu);
        }
        acc_[n] = uint64_t(out) << 8;
        zWrite(zf, 4, out);
        return;
    }
    case 0xD: {  // dsp: IEEE to DSP32 (IM 4-33); Y "can not come from an accumulator"
        uint32_t w = 0;
        if ((yf >> 3) == 0) w = raw40ToWord(acc_[yf & 3u]);
        else if (!fetchMemory(yf, 4, w)) return;
        const bool negative = w >> 31;
        const unsigned e = (w >> 23) & 0xFFu;
        const uint32_t f = w & 0x7FFFFFu;
        if (e == 255) {
            acc_[n] = negative ? wordToRaw40(0x800000FFu) : wordToRaw40(0x7FFFFFFFu);
            setDauFlags(negative, false, true, false);
            if (f) raiseError(kVecNan);
        } else if (e == 0) {
            acc_[n] = 0;
            setDauFlags(false, true, false, f != 0);
        } else {
            __int128 m = (__int128)((uint64_t(1) << 23) | f);
            if (negative) m = -m;
            acc_[n] = encode40(m, int(e) - 150, true);
        }
        zWrite(zf, 4, raw40ToWord(acc_[n]));
        return;
    }
    case 0xE: {  // seed: "inverting all bits of Y, except the sign bit" (IM 4-69)
        uint64_t raw = 0;
        if (!fetchOperand(yf, 4, raw, false)) return;
        const uint32_t word = raw40ToWord(raw) ^ 0x7FFFFFFFu;
        acc_[n] = wordToRaw40(word);
        const Num v = decode40(acc_[n]);
        setDauFlags(v.m < 0, v.m == 0, false, (word & 0xFF) == 0 && v.m == 0);
        zWrite(zf, 4, word);
        return;
    }
    default:
        raiseError(kVecIllegal);
        return;
    }
}

// --- disassembly ---

namespace {
const char* regName(unsigned code) {
    static const char* names[32] = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10",
                                    "r11", "r12", "r13", "r14", "pc", "?16", "r15", "r16", "r17", "r18",
                                    "r19", "-1", "+1", "r20", "r21", "r22", "?27", "?28", "?29", "pcsh",
                                    "?31"};
    return names[code & 31u];
}
const char* condName(unsigned c) {
    static const char* names[64] = {
        "false", "true", "pl", "mi", "ne", "eq", "vc", "vs", "cc", "cs", "ge", "lt", "gt", "le", "hi", "ls",
        "auc", "aus", "age", "alt", "ane", "aeq", "avc", "avs", "agt", "ale", "?26", "?27", "?28", "?29",
        "?30", "?31", "ibe", "ibf", "obf", "obe", "?36", "?37", "?38", "?39", "syc", "sys", "fbc", "fbs",
        "ir0c", "ir0s", "ir1c", "ir1s", "?", "?", "?", "?", "?", "?", "?", "?", "?", "?", "?", "?", "?",
        "?", "?", "?"};
    return names[c & 63u];
}
const char* ioName(unsigned code) {
    switch (code) {
    case 0: return "ps";
    case 8: return "emr";
    case 10: return "spc";
    case 12: return "pcw";
    case 14: return "dauc";
    case 15: return "ctr";
    default: return "ior?";
    }
}
std::string daField(unsigned f) {
    const unsigned p = f >> 3, i = f & 7u;
    char buf[32];
    if (p == 0) {
        if (i < 4) std::snprintf(buf, sizeof buf, "a%u", i);
        else std::snprintf(buf, sizeof buf, i == 7 ? "-" : "?");
        return buf;
    }
    static const char* mods[8] = {"", "++r15", "++r16", "++r17", "++r18", "++r19", "--", "++"};
    if (p == 15) std::snprintf(buf, sizeof buf, "*rY%s", mods[i]);  // Y's pointer (zWrite)
    else std::snprintf(buf, sizeof buf, "*r%u%s", p, mods[i]);
    return buf;
}
const char* aluOp(unsigned f) {
    static const char* ops[16] = {"+", "<<", "rsub", "#", "-", "?", "&~", "cmp", "^", ">>>1", "|", "<<<1",
                                  ">>", "$>>", "&", "test"};
    return ops[f & 15u];
}
}  // namespace

std::string Dsp3210::disassemble(uint32_t w, uint32_t address) {
    char buf[128];
    const unsigned op = w >> 26;
    const unsigned f21 = (w >> 21) & 0x1Fu, f16 = (w >> 16) & 0x1Fu;
    const int n = sext16(w & 0xFFFFu);
    const unsigned top3 = w >> 29;
    switch (op) {
    case 0x00: case 0x01: case 0x02: case 0x0F: case 0x16: case 0x17: case 0x22:
        std::snprintf(buf, sizeof buf, "illegal $%08X", w);
        return buf;
    default: break;
    }
    if (top3 >= 1 && top3 <= 3) {
        if ((w >> 27) == 0x0F) {
            static const char* g[16] = {"ic", "oc", "float16", "int16", "round", "ifalt", "ifaeq", "ifagt",
                                        "float32", "int32", "?10", "?11", "ieee", "dsp", "seed", "?15"};
            std::snprintf(buf, sizeof buf, "%s = a%u = %s(%s)", daField(w & 0x7F).c_str(), (w >> 21) & 3u,
                          g[(w >> 23) & 15u], daField((w >> 7) & 0x7F).c_str());
            return buf;
        }
        const unsigned m = (w >> 26) & 7u;
        const char* fs = ((w >> 24) & 1u) ? "-" : "";
        const char* ss = ((w >> 23) & 1u) ? "-" : "+";
        const unsigned an = (w >> 21) & 3u;
        const std::string x = daField((w >> 14) & 0x7F), y = daField((w >> 7) & 0x7F), z = daField(w & 0x7F);
        const char* mn = m == 4 ? "0.0" : m == 5 ? "1.0" : m < 4 ? (const char*[]){"a0", "a1", "a2", "a3"}[m] : "?";
        if (top3 == 1 && m == 6)
            std::snprintf(buf, sizeof buf, "a%u = %s(%s = %s) %s %s", an, fs, z.c_str(), y.c_str(), ss, x.c_str());
        else if (top3 == 1)
            std::snprintf(buf, sizeof buf, "%s = a%u = %s%s %s %s * %s", z.c_str(), an, fs, y.c_str(), ss, mn,
                          x.c_str());
        else if (top3 == 2)
            std::snprintf(buf, sizeof buf, "a%u = %s%s %s (%s = %s) * %s", an, fs, mn, ss, z.c_str(), y.c_str(),
                          x.c_str());
        else
            std::snprintf(buf, sizeof buf, "%s = a%u = %s%s %s %s * %s", z.c_str(), an, fs, mn, ss, y.c_str(),
                          x.c_str());
        return buf;
    }
    switch (op) {
    case 0x20: case 0x21: {
        const unsigned c = (w >> 21) & 0x3Fu;
        if (f16 == kCodePcsh && c == 1) return "ireturn";
        std::snprintf(buf, sizeof buf, "if (%s) goto %s%+d  ; $%08X", condName(c), regName(f16), n,
                      f16 == kCodePc ? address + 8 + uint32_t(n) : uint32_t(n));
        return buf;
    }
    case 0x03:
        std::snprintf(buf, sizeof buf, "if (%s-- >= 0) goto %s%+d", regName(f21), regName(f16), n);
        return buf;
    case 0x23:
        if ((w >> 25) & 1u)
            std::snprintf(buf, sizeof buf, "do %u, %s", ((w >> 11) & 0x7Fu), regName(w & 0x1F));
        else
            std::snprintf(buf, sizeof buf, "do %u, %u", ((w >> 11) & 0x7Fu), w & 0x7FFu);
        return buf;
    case 0x04:
        std::snprintf(buf, sizeof buf, "call %s%+d (%s)", regName(f16), n, regName(f21));
        return buf;
    case 0x24:
        std::snprintf(buf, sizeof buf, "%s = %s <<| $%04X", regName(f21), regName(f16), w & 0xFFFFu);
        return buf;
    case 0x05: case 0x25:
        std::snprintf(buf, sizeof buf, "%s = %s%s %+d", regName(f21), op == 0x05 ? "(short) " : "", regName(f16), n);
        return buf;
    case 0x06: case 0x26: {
        const char* sz = op == 0x06 ? "(short) " : "";
        const unsigned f = (w >> 21) & 0xFu;
        if ((w >> 25) & 1u)
            std::snprintf(buf, sizeof buf, "%s = %s%s %s %d", regName(f16), sz, regName(f16), aluOp(f), n);
        else {
            const unsigned c = (w >> 5) & 0x3Fu;
            char cond[24] = "";
            if (c != 1) std::snprintf(cond, sizeof cond, "if (%s) ", condName(c));
            std::snprintf(buf, sizeof buf, "%s%s = %s%s %s %s", cond, regName(f16), sz, regName((w >> 11) & 0x1F),
                          aluOp(f), regName(w & 0x1F));
        }
        return buf;
    }
    case 0x07: case 0x27: {
        static const char* ws[8] = {"byte", "char", "ushort", "short", "hbyte", "?5", "?6", "long"};
        const bool t = (w >> 24) & 1u;
        const char* sz = ws[(w >> 21) & 7u];
        if ((w >> 31) == 0) {
            if (t) std::snprintf(buf, sizeof buf, "*$%04X = (%s) %s", w & 0xFFFFu, sz, regName(f16));
            else std::snprintf(buf, sizeof buf, "%s = (%s) *$%04X", regName(f16), sz, w & 0xFFFFu);
            return buf;
        }
        const bool d = (w >> 25) & 1u;
        if (!d && ((w >> 10) & 1u)) {
            if (t) std::snprintf(buf, sizeof buf, "%s = (%s) %s", ioName(w & 0x1F), sz, regName(f16));
            else std::snprintf(buf, sizeof buf, "%s = (%s) %s", regName(f16), sz, ioName(w & 0x1F));
            return buf;
        }
        const unsigned ri = w & 0x1Fu;
        char mem[24];
        std::snprintf(mem, sizeof mem, "*%s%s%s", regName((w >> 11) & 0x1F),
                      ri == 0 ? "" : ri == kCodePlus ? "++" : ri == kCodeMinus ? "--" : "++",
                      (ri == 0 || ri == kCodePlus || ri == kCodeMinus) ? "" : regName(ri));
        const char* reg = d ? ioName(f16) : regName(f16);
        if (t) std::snprintf(buf, sizeof buf, "%s = (%s) %s", mem, sz, reg);
        else std::snprintf(buf, sizeof buf, "%s = (%s) %s", reg, sz, mem);
        return buf;
    }
    default: break;
    }
    const uint32_t m24 = (((w >> 21) & 0xFFu) << 16) | (w & 0xFFFFu);
    switch (top3) {
    case 5: std::snprintf(buf, sizeof buf, "goto %s + $%06X", regName(f16), m24); return buf;
    case 6: std::snprintf(buf, sizeof buf, "%s = $%06X", regName(f16), m24); return buf;
    case 7: std::snprintf(buf, sizeof buf, "call $%06X (%s)", m24, regName(f16)); return buf;
    default: break;
    }
    std::snprintf(buf, sizeof buf, "? $%08X", w);
    return buf;
}

}  // namespace happymac
