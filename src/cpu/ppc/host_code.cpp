// host_code.cpp - the process's buffer of generated x86-64 code
// references: none (the emulator's own)

#include "happymac/cpu/ppc/host_code.hpp"

#include <chrono>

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

constexpr size_t kCodeBytes = size_t(96) << 20;

struct Buffer {
    uint8_t* code = nullptr;
    size_t used = 0;
    uint64_t epoch = 0, clears = 0;
};

uint64_t freshEpoch() {
    static uint64_t next = 0;
    // a time-based start, so a snapshot loaded into another process meets another epoch
    if (next == 0) next = uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count()) | 1u;
    return next += 2;
}

Buffer& buffer() {
    static Buffer b = [] {
        Buffer made;
#if defined(HAPPYMAC_JIT_HOST) && defined(_WIN32)
        made.code = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, kCodeBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
#elif defined(HAPPYMAC_JIT_HOST)
        void* p = mmap(nullptr, kCodeBytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        made.code = p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
        made.epoch = freshEpoch();
        return made;
    }();
    return b;
}

}  // namespace

bool HostCode::available() { return buffer().code != nullptr; }
uint64_t HostCode::epoch() { return buffer().epoch; }
uint64_t HostCode::clears() { return buffer().clears; }

void HostCode::clear() {
    Buffer& b = buffer();
    b.used = 0;
    b.epoch = freshEpoch();
    ++b.clears;
}

uint8_t* HostCode::room(size_t most) {
    Buffer& b = buffer();
    if (!b.code || most > kCodeBytes) return nullptr;
    if (b.used + most > kCodeBytes) clear();
    return b.code + b.used;
}

void HostCode::written(uint8_t* at, size_t used) {
    buffer().used += (used + 15) & ~size_t(15);
#if defined(HAPPYMAC_JIT_HOST) && defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), at, used);
#elif defined(HAPPYMAC_JIT_HOST)
    __builtin___clear_cache(reinterpret_cast<char*>(at), reinterpret_cast<char*>(at + used));
#else
    (void)at;
#endif
}

}  // namespace happymac
