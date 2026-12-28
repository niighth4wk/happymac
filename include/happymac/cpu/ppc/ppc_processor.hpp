// ppc_processor.hpp - what the powerpc cores share: the bus they drive and what instruments read
// references: PowerPC 601 RISC Microprocessor User's Manual (MPC601UM/AD, "601UM") ch. 9;
// MPC603e & EC603e RISC Microprocessors User's Manual ch. 8

#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace happymac {

// a powerpc core as a board's bus and the instruments see it
class PpcProcessor {
public:
    // the processor as bus master, big endian; false is TEA (601UM 8.2.5)
    // steady transactions: the same time at any time, nothing changed but what is compared
    class SteadyTransfers {
    public:
        virtual ~SteadyTransfers() = default;
        static constexpr unsigned kSlots = 2;  // passes held at once
        unsigned long long count = 0;
        virtual void hold(unsigned slot) = 0;        // as a pass begins
        virtual bool same(unsigned slot) const = 0;  // as it was held
        virtual void measure(unsigned slot) = 0;     // the pass just over: its tallies
        virtual void repeat(unsigned slot, unsigned long long passes) = 0;  // that many more counted, not run
    };

    struct Bus {
        std::function<bool(uint32_t address, unsigned bytes, uint64_t& value)> read;
        std::function<bool(uint32_t address, unsigned bytes, uint64_t value)> write;
        // optional: a board cache's look at a sector the processor is about to read in (TC0 says
        // whether it is an instruction fetch); the bytes to take where they differ from memory
        std::function<const uint8_t*(uint32_t sectorBase, bool fetch)> sectorRead;
        // optional: a page of plain memory, kept while *generation holds
        std::function<const uint8_t*(uint32_t page)> readPage;
        // optional: a cache block of plain memory in place, or null where a read is more than that
        std::function<const uint8_t*(uint32_t base)> readBlock;
        const uint32_t* generation = nullptr;
        // optional: where a snoop's push lands; nullptr outside memory
        std::function<uint8_t*(uint32_t physical, unsigned bytes)> snoopMemory;
        // optional: each transaction's start and end (601UM 9.1)
        enum class Transfer : uint8_t { SingleRead, SingleWrite, BurstRead, BurstWrite, AddressOnly };
        std::function<void(Transfer, uint32_t address)> begin, end;
        // optional: brings a batched board up to this instruction
        std::function<void()> sync;
        // optional: an i/o controller interface operation; false is TEA (601UM 9.6)
        std::function<bool(uint32_t segment, uint32_t ea, unsigned bytes)> extendedTransfer;
        // optional: moves when snoopMemory's map of memory changes
        const uint32_t* memoryGeneration = nullptr;
        // optional: the transactions an idle pass may hold
        SteadyTransfers* steady = nullptr;
        // optional: whether the next event is one the processor cannot see, and its clock
        std::function<bool()> nextUnseen;
        std::function<uint64_t(uint64_t until, uint64_t pass)> runUnseen;
    };

    // checkstop (601UM 5.4.2.2), a debug stop (hid1), or not built yet
    enum class State { Running, Checkstop, DebugStop, NotBuilt };

    virtual ~PpcProcessor() = default;

    // --- registers ---
    virtual State state() const = 0;
    virtual const std::string& stopReason() const = 0;
    virtual uint32_t pc() const = 0;
    virtual uint32_t gpr(unsigned n) const = 0;
    virtual uint32_t cr() const = 0;
    virtual uint32_t xer() const = 0;
    virtual uint32_t lr() const = 0;
    virtual uint32_t ctr() const = 0;
    virtual uint32_t msr() const = 0;
    virtual uint32_t srr0() const = 0;
    virtual uint32_t srr1() const = 0;
    virtual uint32_t segment(unsigned n) const = 0;
    virtual bool reservation() const = 0;
    virtual uint64_t fpr(unsigned n) const = 0;
    virtual uint32_t fpscr() const = 0;
    // as mfspr reads it in supervisor state; 0 if absent
    virtual uint32_t spr(unsigned n) const = 0;
    virtual uint64_t instructions() const = 0;
    virtual uint64_t cycles() const = 0;
    virtual uint64_t idleInstructions() const = 0;
    virtual uint64_t stateHash() const = 0;

    // --- instruments ---
    // an instruction as text, as this processor has it
    virtual std::string textOf(uint32_t word, uint32_t address) const = 0;
    // a data address translated touching nothing; translated forces msr[dr]
    virtual bool lookUp(uint32_t ea, uint32_t& physical, bool translated = false) = 0;
    // the caches' bytes laid over bytes read from memory
    virtual void overlayCache(uint32_t physical, unsigned count, uint8_t* bytes) const = 0;
    // memory written behind the processor (an instrument's poke)
    virtual void memoryWritten(uint32_t physical, unsigned bytes) = 0;
    virtual void onInstruction(std::function<void(uint32_t address, uint32_t word)> f) = 0;
    // off: the hook stays in but is not called, and the core runs as fast as without it
    virtual void setInstructionHook(bool on) = 0;
    // each exception taken: vector offset, srr0 and dar
    virtual void onException(std::function<void(uint32_t vector, uint32_t srr0, uint32_t dar)> f) = 0;
};

}  // namespace happymac
