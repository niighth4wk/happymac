// ppc601_jit.cpp - the 601's translated blocks: an x86-64 code buffer and its emitter
// references: Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2
//             (instruction encodings); the Win64 and System V AMD64 calling conventions

#include "happymac/cpu/ppc/ppc601_jit.hpp"

#include <chrono>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <vector>

#if defined(__x86_64__) && defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define HAPPYMAC_JIT_HOST 1
#elif defined(__x86_64__) && defined(__linux__)
#include <sys/mman.h>
#define HAPPYMAC_JIT_HOST 1
#endif

namespace happymac {

namespace {

// --- the process's code buffer ---

constexpr size_t kCodeBytes = size_t(32) << 20;
constexpr size_t kBlockBytesMost = 64 + 40 * Ppc601Jit::kMaxWords;  // the emitter's longest block

struct CodeBuffer {
    uint8_t* code = nullptr;
    size_t used = 0;
    uint64_t epoch = 0;  // changed by every emptying; never repeats across processes
    uint64_t clears = 0;
    std::mutex lock;
};

uint64_t freshEpoch() {
    static uint64_t next = 0;
    // a time-based start, so a snapshot loaded into another process meets another epoch
    if (next == 0) next = uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count()) | 1u;
    return next += 2;
}

CodeBuffer& buffer() {
    static CodeBuffer b;
    static const bool made = [] {
#if defined(HAPPYMAC_JIT_HOST) && defined(_WIN32)
        b.code = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, kCodeBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
#elif defined(HAPPYMAC_JIT_HOST)
        void* p = mmap(nullptr, kCodeBytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        b.code = p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
        b.epoch = Ppc601Jit::liveEpoch_ = freshEpoch();
        return true;
    }();
    (void)made;
    return b;
}

void codeWritten(uint8_t* p, size_t n) {
#if defined(HAPPYMAC_JIT_HOST) && defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), p, n);
#elif defined(HAPPYMAC_JIT_HOST)
    __builtin___clear_cache(reinterpret_cast<char*>(p), reinterpret_cast<char*>(p + n));
#else
    (void)p;
    (void)n;
#endif
}

// --- the emitter: only the encodings a block uses ---

struct Emitter {
    uint8_t* at;
    void byte(uint8_t b) { *at++ = b; }
    void bytes(std::initializer_list<uint8_t> list) {
        for (uint8_t b : list) byte(b);
    }
    void u32(uint32_t v) {
        std::memcpy(at, &v, 4);
        at += 4;
    }
    void u64(uint64_t v) {
        std::memcpy(at, &v, 8);
        at += 8;
    }
};

#if defined(_WIN32)
// win64: arguments in rcx, rdx, r8; 32 bytes of shadow space for the callee
constexpr std::initializer_list<uint8_t> kThisFromArgument = {0x48, 0x89, 0xCB};  // mov rbx, rcx
constexpr std::initializer_list<uint8_t> kThisToArgument = {0x48, 0x89, 0xD9};    // mov rcx, rbx
constexpr std::initializer_list<uint8_t> kSecondArgument = {0xBA};                // mov edx, imm32
constexpr std::initializer_list<uint8_t> kThirdArgument = {0x41, 0xB8};           // mov r8d, imm32
#else
// system v: arguments in rdi, rsi, rdx; the 32 bytes keep the stack aligned
constexpr std::initializer_list<uint8_t> kThisFromArgument = {0x48, 0x89, 0xFB};  // mov rbx, rdi
constexpr std::initializer_list<uint8_t> kThisToArgument = {0x48, 0x89, 0xDF};    // mov rdi, rbx
constexpr std::initializer_list<uint8_t> kSecondArgument = {0xBE};                // mov esi, imm32
constexpr std::initializer_list<uint8_t> kThirdArgument = {0xBA};                 // mov edx, imm32
#endif

}  // namespace

bool Ppc601Jit::available() { return buffer().code != nullptr; }

uint64_t Ppc601Jit::clears() { return buffer().clears; }

void Ppc601Jit::clear() {
    CodeBuffer& b = buffer();
    std::lock_guard<std::mutex> hold(b.lock);
    b.used = 0;
    b.epoch = liveEpoch_ = freshEpoch();
    ++b.clears;
}

// the table's blocks are the buffer's, or it forgets them all
void Ppc601Jit::current() {
    const uint64_t live = buffer().epoch;
    if (epoch_ == live && !table_.empty()) return;
    epoch_ = live;
    table_.assign(kEntries, Entry{});
    if (heat_.empty()) heat_.assign(kEntries, 0);
}

Ppc601Jit::Block Ppc601Jit::find(uint32_t physical) {
    current();
    const Entry& e = table_[slot(physical)];
    return e.physical == physical ? e.block : nullptr;
}

bool Ppc601Jit::hot(uint32_t physical) {
    current();
    uint8_t& heat = heat_[slot(physical)];
    if (++heat < kHot) return false;
    heat = 0;
    return true;
}

void Ppc601Jit::forget(uint32_t physical) {
    if (table_.empty()) return;
    Entry& e = table_[slot(physical)];
    if (e.physical == physical) e = Entry{};
}

// push rbx; sub rsp, 32; mov rbx, this; then for each word: call step(this, physical, word),
// leaving with its status when non-zero; kEnded after the last
Ppc601Jit::Block Ppc601Jit::make(uint32_t physical, const uint32_t* words, unsigned count) {
    CodeBuffer& b = buffer();
    if (!b.code || count == 0) return nullptr;
    if (count > kMaxWords) count = kMaxWords;
    if (b.used + kBlockBytesMost > kCodeBytes) clear();
    std::lock_guard<std::mutex> hold(b.lock);
    current();
    uint8_t* const start = b.code + b.used;
    Emitter e{start};
    e.byte(0x53);                       // push rbx
    e.bytes({0x48, 0x83, 0xEC, 0x20});  // sub rsp, 32
    e.bytes(kThisFromArgument);
    std::vector<uint8_t*> exits;
    for (unsigned i = 0; i < count; ++i) {
        e.bytes(kThisToArgument);
        e.bytes(kSecondArgument);
        e.u32(physical + 4 * i);
        e.bytes(kThirdArgument);
        e.u32(words[i]);
        e.bytes({0x48, 0xB8});  // mov rax, imm64
        e.u64(reinterpret_cast<uint64_t>(step_));
        e.bytes({0xFF, 0xD0});  // call rax
        e.bytes({0x85, 0xC0});  // test eax, eax
        e.bytes({0x0F, 0x85});  // jnz rel32, to the exit
        exits.push_back(e.at);
        e.u32(0);
    }
    e.byte(0xB8);  // mov eax, imm32
    e.u32(kEnded);
    uint8_t* const exit = e.at;
    e.bytes({0x48, 0x83, 0xC4, 0x20});  // add rsp, 32
    e.byte(0x5B);                       // pop rbx
    e.byte(0xC3);                       // ret
    for (uint8_t* p : exits) {
        const int32_t rel = int32_t(exit - (p + 4));
        std::memcpy(p, &rel, 4);
    }
    const size_t n = size_t(e.at - start);
    codeWritten(start, n);
    b.used += (n + 15) & ~size_t(15);
    ++blocksMade_;
    const Block block = reinterpret_cast<Block>(start);
    table_[slot(physical)] = Entry{physical, block};
    return block;
}

// --- the faster processor's blocks ---

namespace {

// a register's field: [rbx + disp32]; eax and ecx only, both the caller's to lose
constexpr uint8_t kEax = 0, kEcx = 1;

struct FastEmitter : Emitter {
    int32_t gpr;
    void field(uint8_t opcode, uint8_t reg, unsigned n) {  // op reg, [rbx + gpr + 4n]
        byte(opcode);
        byte(uint8_t(0x80 | reg << 3 | 3));
        u32(uint32_t(gpr + int32_t(4 * n)));
    }
    void load(unsigned n, uint8_t reg = kEax) { field(0x8B, reg, n); }
    void storeEax(unsigned n) { field(0x89, kEax, n); }
    void immediate(uint8_t opcode, uint32_t v) {  // op eax, imm32
        byte(opcode);
        u32(v);
    }
    void call(const void* f) {
        bytes({0x48, 0xB8});  // mov rax, imm64
        u64(reinterpret_cast<uint64_t>(f));
        bytes({0xFF, 0xD0});  // call rax
    }
    void arguments(uint32_t second, uint32_t third) {
        bytes(kThisToArgument);
        bytes(kSecondArgument);
        u32(second);
        bytes(kThirdArgument);
        u32(third);
    }
};

}  // namespace

// push rbx; sub rsp, 32; mov rbx, this; each word inline or a call that leaves on a
// non-zero status; a last call counts the inline words after the last call
Ppc601Jit::Block Ppc601Jit::makeFast(uint32_t physical, const FastWord* words, unsigned count,
                                     const FastLayout& layout) {
    CodeBuffer& b = buffer();
    if (!b.code || count == 0) return nullptr;
    if (count > kMaxWords) count = kMaxWords;
    if (b.used + kBlockBytesMost + 4 * kMaxWords > kCodeBytes) clear();
    std::lock_guard<std::mutex> hold(b.lock);
    current();
    uint8_t* const start = b.code + b.used;
    FastEmitter e{{start}, layout.gpr};
    e.byte(0x53);                       // push rbx
    e.bytes({0x48, 0x83, 0xEC, 0x20});  // sub rsp, 32
    e.bytes(kThisFromArgument);
    std::vector<uint8_t*> exits;
    unsigned pending = 0;
    auto leaveOnStatus = [&] {
        e.bytes({0x85, 0xC0});  // test eax, eax
        e.bytes({0x0F, 0x85});  // jnz rel32, to the exit
        exits.push_back(e.at);
        e.u32(0);
    };
    for (unsigned i = 0; i < count; ++i) {
        const FastWord& w = words[i];
        const uint32_t info = (w.info & ~0xFFFFu) | (pending << kInfoPendingShift) | (i << kInfoIndexShift);
        switch (w.form) {
        case Form::Call:
        case Form::Branch:
            e.arguments(w.word, info);
            e.call(reinterpret_cast<const void*>(w.form == Form::Call ? layout.call : layout.branch));
            leaveOnStatus();
            pending = 0;
            continue;
        case Form::Pure:
        case Form::Memory:
            e.arguments(w.word, info);
            e.call(reinterpret_cast<const void*>(w.form == Form::Pure ? layout.pure : layout.memory));
            leaveOnStatus();
            break;
        case Form::AddImmediate:
            if (w.a) {
                e.load(w.a);
                e.immediate(0x05, w.immediate);  // add eax, imm32
            } else {
                e.immediate(0xB8, w.immediate);  // mov eax, imm32
            }
            e.storeEax(w.d);
            break;
        case Form::OrImmediate:
        case Form::XorImmediate:
            e.load(w.a);
            e.immediate(w.form == Form::OrImmediate ? 0x0D : 0x35, w.immediate);  // or/xor eax, imm32
            e.storeEax(w.d);
            break;
        case Form::RotateMask:
            e.load(w.a);
            if (w.shift) e.bytes({0xC1, 0xC0, w.shift});  // rol eax, imm8
            e.immediate(0x25, w.immediate);                // and eax, imm32
            e.storeEax(w.d);
            break;
        case Form::Or:
        case Form::And:
        case Form::Xor:
        case Form::Add:
        case Form::Nor: {
            e.load(w.a);
            const uint8_t op = w.form == Form::And ? 0x23 : w.form == Form::Xor ? 0x33 : w.form == Form::Add ? 0x03 : 0x0B;
            e.field(op, kEax, w.b);                            // op eax, [r b]
            if (w.form == Form::Nor) e.bytes({0xF7, 0xD0});    // not eax
            e.storeEax(w.d);
            break;
        }
        case Form::SubtractFrom:
            e.load(w.b);
            e.field(0x2B, kEax, w.a);  // sub eax, [r a]
            e.storeEax(w.d);
            break;
        case Form::AndComplement:
            e.load(w.b, kEcx);
            e.bytes({0xF7, 0xD1});  // not ecx
            e.load(w.a);
            e.bytes({0x21, 0xC8});  // and eax, ecx
            e.storeEax(w.d);
            break;
        }
        ++pending;
    }
    if (pending) {
        // mov ecx/edi, this; mov edx/esi, pending | count << 8; call end; its status is the block's
        e.bytes(kThisToArgument);
        e.bytes(kSecondArgument);
        e.u32((pending << kInfoPendingShift) | (count << kInfoIndexShift) |
              (words[count - 1].form == Form::Memory ? kEndAfterMemory : 0u));
        e.call(reinterpret_cast<const void*>(layout.end));
    } else {
        e.byte(0xB8);  // mov eax, imm32
        e.u32(kEnded);
    }
    uint8_t* const exit = e.at;
    e.bytes({0x48, 0x83, 0xC4, 0x20});  // add rsp, 32
    e.byte(0x5B);                       // pop rbx
    e.byte(0xC3);                       // ret
    for (uint8_t* p : exits) {
        const int32_t rel = int32_t(exit - (p + 4));
        std::memcpy(p, &rel, 4);
    }
    // the words as the guest holds them, after the code, for the content check
    uint8_t* const copy = e.at;
    for (unsigned i = 0; i < count; ++i)
        for (unsigned k = 0; k < 4; ++k) e.byte(uint8_t(words[i].word >> (24 - 8 * k)));
    const size_t n = size_t(e.at - start);
    codeWritten(start, n);
    b.used += (n + 15) & ~size_t(15);
    ++blocksMade_;
    const Block block = reinterpret_cast<Block>(start);
    table_[slot(physical)] = Entry{physical, block, copy, count};
    return block;
}

uint64_t Ppc601Jit::liveEpoch_ = 0;

}  // namespace happymac
