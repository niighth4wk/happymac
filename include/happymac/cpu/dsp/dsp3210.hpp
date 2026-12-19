// dsp3210.hpp - the at&t dsp3210 signal processor
// references: DSP3210 Information Manual (Sept 1991, "IM"); DSP3210 data sheet (March 1993, "DS")

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace happymac {

// the dsp3210 of the quadra 840av and centris 660av
// cau: every CA instruction; branches delayed one; pc reads +8
// dau: raw 40-bit accumulators, DSP32 format, the latencies
// exceptions (IM ch. 7), timer, bio, emr, pcw, on-chip ram
// not built: the serial port and its dma; the boot rom
class Dsp3210 {
public:
    /// The external bus as the DSP masters it: physical addresses, sizes 1,
    /// 2 or 4. `false` is a bus error (BERRN with SRDYN negated, IM 7.5.3.1).
    /// `clocks` is what the access cost, in CKI periods.
    struct Bus {
        std::function<bool(uint32_t address, unsigned bytes, uint32_t& value, unsigned& clocks)> read;
        std::function<bool(uint32_t address, unsigned bytes, uint32_t value, unsigned& clocks)> write;
    };

    Dsp3210();

    void attachBus(Bus bus) { bus_ = std::move(bus); }

    // --- pins ---
    // RESTN, low = reset; its rise latches bio into pcw
    void setResetPin(bool high);
    bool inReset() const { return !restnHigh_; }
    /// IR0N / IR1N levels (active low).
    void setInterruptPin(unsigned n, bool high);
    /// Levels driven onto BIO7-0 from outside; a pin the chip drives as an
    /// output shows its output register instead.
    void setBioInputs(uint8_t levels) { bioInputs_ = levels; }
    /// The BIO pins' levels as the chip drives them, and which it drives.
    uint8_t bioOutputs() const { return bioOut_; }
    uint8_t bioDirections() const { return bioc_; }
    /// Called when a BIO output level or direction changes.
    void onBioChange(std::function<void()> f) { bioChanged_ = std::move(f); }
    // called as IACK0/IACK1 rise; with emr SL, the level
    void onInterruptAcknowledge(std::function<void(unsigned)> f) { iack_ = std::move(f); }
    /// IACK1 and IACK0 as bits 1 and 0.
    uint8_t iackPins() const { return iackPins_; }

    /// Run for up to `clocks` CKI periods; returns the periods used (it may
    /// overshoot by one instruction). An idle chip (reset, waiti, stopped)
    /// uses them all.
    uint64_t run(uint64_t clocks);

    // --- instruments ---
    enum class State { Reset, Running, Waiting, Stopped };
    State state() const;
    /// Nothing will happen until a pin changes: in reset, stopped, or in
    /// `waiti` with no timer that could end it.
    bool sleeping() const {
        return !restnHigh_ || stopped_ ||
               (waiting_ && !pendingInterrupt() && !((tcon_ & 1u) && ((emr_ >> 9) & 1u)));
    }
    uint32_t pc() const { return pc_; }
    uint32_t reg(unsigned n) const { return n < 23 ? r_[n] : 0; }
    uint64_t accumulator(unsigned n) const { return acc_[n & 3]; }
    uint16_t ps() const;
    uint64_t instructions() const { return instructions_; }
    uint64_t externalAccesses() const { return externalAccesses_; }
    unsigned level() const { return unsigned(level_); }
    /// A disassembly of one instruction word at `address`.
    static std::string disassemble(uint32_t word, uint32_t address);
    /// Called before each instruction with its address and word (a trace).
    void onInstruction(std::function<void(uint32_t address, uint32_t word)> f) { trace_ = std::move(f); }
    /// Called with each write to on-chip memory or MMIO (the bus callbacks
    /// see only external accesses).
    void onOnChipWrite(std::function<void(uint32_t address, unsigned bytes, uint32_t value)> f) {
        onChipWrite_ = std::move(f);
    }

    // --- the DSP32 format, for tests ---
    // DSP32 word to double, and back truncating
    static double toDouble(uint32_t dsp32);
    static uint32_t fromDouble(double v);

    static constexpr unsigned kClocksPerInstruction = 4;  ///< "four clock periods" (DS p. 1)

private:
    enum class Level { Base, Interrupt, MaskableError, Error, DoubleError };

    // --- memory ---
    bool readMem(uint32_t a, unsigned bytes, uint32_t& v);
    bool writeMem(uint32_t a, unsigned bytes, uint32_t v);
    bool onChip(uint32_t a, uint32_t& offset) const;
    uint32_t readMmio(uint32_t offset, unsigned bytes);
    void writeMmio(uint32_t offset, unsigned bytes, uint32_t v);

    // --- execution ---
    void step();
    void execute(uint32_t w, uint32_t address);
    void executeCa(uint32_t w, uint32_t address);
    void executeDa(uint32_t w);
    bool condition(unsigned c) const;
    uint32_t readReg(unsigned code, uint32_t address) const;
    void writeReg(unsigned code, uint32_t v);
    void branch(uint32_t target) { npcNext_ = target; branched_ = true; blockInterrupt_ = true; }
    void alu(unsigned f, bool longOp, unsigned rd, uint32_t a, uint32_t b, bool store);
    uint32_t readIo(unsigned code) const;
    void writeIo(unsigned code, unsigned size, uint32_t v);
    void move(uint32_t w, uint32_t address);
    unsigned postModify(unsigned i, unsigned size) const;

    // --- dau ---
    struct Num { int64_t m; int e; };  ///< m * 2^e
    static Num decode40(uint64_t raw);
    uint64_t encode40(__int128 m, int e, bool setFlags);
    uint64_t multiplierView(unsigned n) const;
    bool fetchOperand(unsigned field, unsigned size, uint64_t& raw, bool viewForMultiplier);
    bool fetchMemory(unsigned field, unsigned size, uint32_t& v);
    bool zWrite(unsigned field, unsigned size, uint32_t v);
    void setDauFlags(bool n, bool z, bool v, bool u);
    void special(unsigned g, unsigned n, unsigned y, unsigned z);
    int64_t toInteger(uint64_t raw, int64_t lo, int64_t hi) const;
    uint64_t fromInteger(int64_t v);

    // --- exceptions ---
    void reset();
    void raiseError(unsigned vector);
    void takeInterrupt(unsigned vector);
    unsigned pendingInterrupt() const;
    void advanceTimer(uint64_t clocks);
    void updateIack();
    uint8_t iackPins_ = 0;
    unsigned servicing_ = 0;  ///< the vector of the interrupt being serviced

    Bus bus_;
    std::array<uint32_t, 23> r_{};
    uint32_t pc_ = 0, npc_ = 4, npcNext_ = 0, pcsh_ = 0;
    bool branched_ = false;
    bool blockInterrupt_ = false;
    bool excepted_ = false;  ///< the instruction ended in an error exception
    bool redirected_ = false;  ///< ireturn set pc and npc itself
    uint8_t cauFlags_ = 0;   ///< n z v c in bits 0-3 of ps
    uint8_t dauFlags_ = 0;   ///< N Z U V in bits 4-7, as ps holds them
    std::array<uint8_t, 4> dauFlagHistory_{};  ///< flags as they stood after the last four instructions
    std::array<uint64_t, 4> acc_{};
    std::array<std::array<uint64_t, 4>, 3> accHistory_{};  ///< after the last three instructions
    uint8_t dauc_ = 0, ctr_ = 0;
    unsigned yPointer_ = 0;  ///< the current DA instruction's Y pointer field (zWrite, p = 1111)
    uint16_t emr_ = 0, pcw_ = 0;

    // DA memory writes land four instructions later (IM 4.4.2 item 1).
    struct PendingWrite { uint64_t at; uint32_t address; unsigned bytes; uint32_t value; };
    std::array<PendingWrite, 16> pending_{};
    unsigned pendingCount_ = 0;

    // do loops (IM 4-31)
    bool doActive_ = false;
    uint32_t doTop_ = 0, doEnd_ = 0, doLeft_ = 0;

    // exception state
    Level level_ = Level::Base;
    bool restnHigh_ = false;
    bool waiting_ = false, stopped_ = false, wakeLatent_ = false;
    std::array<bool, 2> irqPin_{true, true};
    bool timerPending_ = false;
    bool executeIrsh_ = false;
    uint32_t irsh_ = 0;
    struct Shadow {
        std::array<uint64_t, 4> acc{};
        uint8_t dauc = 0, cau = 0, dau = 0, ctr = 0;
        bool doActive = false;
        uint32_t doTop = 0, doEnd = 0, doLeft = 0;
    } shadow_;

    // peripherals
    std::array<uint32_t, 1024> ram0_{}, ram1_{};
    uint32_t timer_ = 0xFFFFFFFFu, timerInitial_ = 0xFFFFFFFFu;
    uint64_t timerPrescale_ = 0;
    uint8_t tcon_ = 0, bioc_ = 0, bioReg_ = 0, bioOut_ = 0, bioInputs_ = 0, dmac_ = 0;
    uint32_t ioc_ = 0, idp_ = 0, odp_ = 0;
    uint16_t icnt_ = 0, ocnt_ = 0;

    // accounting
    uint64_t instructions_ = 0, externalAccesses_ = 0;
    uint64_t clocksThisInstruction_ = 0;
    std::function<void()> bioChanged_;
    std::function<void(unsigned)> iack_;
    std::function<void(uint32_t, uint32_t)> trace_;
    std::function<void(uint32_t, unsigned, uint32_t)> onChipWrite_;
};

}  // namespace happymac
