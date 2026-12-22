// ppc601_jit.hpp - the 601's translated blocks: host code made from runs of guest words
// references: none (the emulator's own; the exactness contract is the interpreter's)
//
// a block is host code for up to kMaxWords consecutive words of one page, made once
// and kept by the physical address of its first word. the exact 601's blocks call back
// into the 601 for each word; the faster processor's run register words inline and
// call the 601 for the rest, so neither can do anything its interpreter would not

#pragma once

#include <cstdint>
#include <vector>

namespace happymac {

class Ppc601;

class Ppc601Jit {
public:
    // a block's entry: runs words until one returns non-zero, and returns that
    using Block = uint32_t (*)(Ppc601*);
    // each word's call: the 601, the word's physical address, the word it was made from
    using Step = uint32_t (*)(Ppc601*, uint32_t physical, uint32_t word);

    static constexpr unsigned kMaxWords = 64;
    // the status a block returns after its last word, so run() looks again
    static constexpr uint32_t kEnded = 0xFFu;

    explicit Ppc601Jit(Step step) : step_(step) {}

    // false where no host code can be made (another processor, or no executable memory)
    static bool available();

    Block find(uint32_t physical);
    // counts an entry to a word without a block: true when it is hot enough for one
    bool hot(uint32_t physical);
    Block make(uint32_t physical, const uint32_t* words, unsigned count);
    void forget(uint32_t physical);
    // empties the process's code buffer: every 601's blocks go
    static void clear();

    uint64_t blocksMade() const { return blocksMade_; }
    static uint64_t clears();

    // --- the faster processor's blocks: words inline in host code, or calls ---
    // how one word runs
    enum class Form : uint8_t {
        Call,           // the word with step()'s bookkeeping, through `call`
        Pure,           // a word that only reads and writes registers, through `pure`
        Memory,         // a d-form load or store, through `memory`: counted as inline words
        Branch,         // bc, b, bclr, bcctr, through `branch`: counts the words before it, as a call
        AddImmediate,   // d = (a ? r[a] : 0) + immediate: addi, addis
        OrImmediate,    // d = r[a] | immediate: ori, oris
        XorImmediate,   // d = r[a] ^ immediate: xori, xoris
        RotateMask,     // d = rotl(r[a], shift) & immediate: rlwinm
        Or, And, Xor, Add,
        SubtractFrom,   // d = r[b] - r[a]
        Nor,            // d = ~(r[a] | r[b])
        AndComplement,  // d = r[a] & ~r[b]
    };
    struct FastWord {
        Form form = Form::Call;
        uint8_t d = 0, a = 0, b = 0, shift = 0;
        uint32_t immediate = 0;
        uint32_t word = 0;
        uint32_t info = 0;  // a call's own bits, from bit 16; the emitter fills in bits 0-15
    };
    // a call's info: words counted inline since the last call (bits 0-7), the word's index (8-15)
    static constexpr unsigned kInfoPendingShift = 0, kInfoIndexShift = 8, kInfoOwnShift = 16;
    static constexpr uint32_t kEndAfterMemory = 1u << 16;
    // where the 601's fields lie from the object's start, and the calls a block makes
    struct FastLayout {
        int32_t gpr = 0;
        uint32_t (*call)(Ppc601*, uint32_t word, uint32_t info) = nullptr;
        uint32_t (*pure)(Ppc601*, uint32_t word, uint32_t info) = nullptr;
        uint32_t (*memory)(Ppc601*, uint32_t word, uint32_t info) = nullptr;
        uint32_t (*branch)(Ppc601*, uint32_t word, uint32_t info) = nullptr;
        // the block's last inline words counted: info is its pending count and word count,
        // and kEndAfterMemory when the last word is a memory word
        uint32_t (*end)(Ppc601*, uint32_t info) = nullptr;
    };
    Block makeFast(uint32_t physical, const FastWord* words, unsigned count, const FastLayout& layout);
    // the code buffer's epoch, mirrored here for findFast's check
    static uint64_t liveEpoch_;
    // a fast block and the guest's bytes it was made from, for the check of its content
    struct Entry {
        uint32_t physical = 1;  // 1 matches no word
        Block block = nullptr;
        const uint8_t* bytes = nullptr;  // a fast block's copy of its words, beside its code
        unsigned count = 0;
        uint32_t writes = 0;  // its page's write count when its words were last found unchanged
    };
    Entry* findFast(uint32_t physical) {
        if (epoch_ != liveEpoch_ || table_.empty()) current();
        Entry& e = table_[slot(physical)];
        return e.physical == physical && e.bytes ? &e : nullptr;
    }

private:
    static constexpr unsigned kEntries = 65536;
    static constexpr unsigned kHot = 16;  // a word entered this often gets a block
    static unsigned slot(uint32_t physical) { return (physical >> 2) & (kEntries - 1); }
    void current();

    Step step_;
    // the code buffer is the process's, outside any snapshot: this is the buffer's epoch
    // the table was made in, so a table restored from a snapshot, or loaded into another
    // process, after the buffer was emptied finds the epochs apart and forgets its blocks
    uint64_t epoch_ = 0;
    // on the heap, and only once used: a 601 is often on the stack in tests
    std::vector<Entry> table_;
    std::vector<uint8_t> heat_;
    uint64_t blocksMade_ = 0;
};

}  // namespace happymac
