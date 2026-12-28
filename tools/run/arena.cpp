// arena.cpp - the snapshot block's allocator
// references: none (host-side)

#include "arena.hpp"

#include "happymac/cpu/ppc/host_code.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <new>

namespace arena {
namespace {

constexpr size_t kReserve = size_t(8) << 30;  // address space, not memory
constexpr size_t kCommitStep = size_t(64) << 20;
constexpr size_t kAlign = 16;
constexpr size_t kBlockHeader = 16;  // payload size, then a tag
constexpr uint64_t kTagArena = 0xA7E4A0A7E4A0ull;
constexpr uint64_t kTagAligned = 0xA11A11A11Aull;
constexpr unsigned kSmallClasses = 32;  // 16 .. 512 bytes, by 16
constexpr unsigned kPowerClasses = 7;  // 1 KB .. 64 KB, by 2
constexpr size_t kMaxPower = size_t(64) << 10;
constexpr unsigned kLargeSlots = 2048;  // free blocks above 64 KB
constexpr uintptr_t kFixedBase = uintptr_t(0x500000000000ull);  // 80 TB, far from the system's

// the allocator's state is in the block, so it is copied too
struct Header {
    size_t bump;  // first byte never handed out
    size_t committed;  // bytes backed by memory
    void* freeList[kSmallClasses + kPowerClasses];
    struct Large { size_t size; void* payload; } large[kLargeSlots];
    unsigned largeCount;
};

char* g_base = nullptr;
unsigned g_outside = 0;

// --- the host's memory ---
// reserve address space, back it with memory, hand out whole copies

#ifdef _WIN32
void* reserveAt(void* where, size_t n) { return VirtualAlloc(where, n, MEM_RESERVE, PAGE_READWRITE); }
bool commit(void* at, size_t n) { return VirtualAlloc(at, n, MEM_COMMIT, PAGE_READWRITE) != nullptr; }
void* copyBlock(size_t n) { return VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
void freeCopy(void* p, size_t) { VirtualFree(p, 0, MEM_RELEASE); }
void* alignedFromHeap(size_t n, size_t align) { return _aligned_malloc(n, align); }
void alignedToHeap(void* p) { _aligned_free(p); }
#else
// address space only: no memory until committed
void* reserveAt(void* where, size_t n) {
    void* p = mmap(where, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return nullptr;
    if (where && p != where) { munmap(p, n); return nullptr; }
    return p;
}
bool commit(void* at, size_t n) { return mprotect(at, n, PROT_READ | PROT_WRITE) == 0; }
void* copyBlock(size_t n) {
    void* p = mmap(nullptr, n ? n : 1, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? nullptr : p;
}
void freeCopy(void* p, size_t n) { munmap(p, n ? n : 1); }
void* alignedFromHeap(size_t n, size_t align) {
    void* p = nullptr;
    return posix_memalign(&p, align, n) == 0 ? p : nullptr;
}
void alignedToHeap(void* p) { std::free(p); }
#endif

inline Header* header() { return reinterpret_cast<Header*>(g_base); }
constexpr size_t kFirst = (sizeof(Header) + kAlign - 1) / kAlign * kAlign;

inline bool inside(const void* p) {
    return g_base && static_cast<const char*>(p) >= g_base &&
           static_cast<const char*>(p) < g_base + kReserve;
}

bool commitTo(size_t end) {
    Header* h = header();
    if (end <= h->committed) return true;
    size_t want = (end + kCommitStep - 1) / kCommitStep * kCommitStep;
    if (want > kReserve) return false;
    if (!commit(g_base + h->committed, want - h->committed)) return false;
    h->committed = want;
    return true;
}

// class and rounded size of a request
size_t classOf(size_t n, unsigned& cls) {
    if (n == 0) n = 1;
    if (n <= 512) {
        cls = unsigned((n + 15) / 16) - 1;
        return size_t(cls + 1) * 16;
    }
    size_t size = 1024;
    unsigned c = kSmallClasses;
    while (size < n && size < kMaxPower) { size *= 2; ++c; }
    if (size < n) { cls = ~0u; return (n + 4095) / 4096 * 4096; }  // large
    cls = c;
    return size;
}

void* allocate(size_t n) {
    unsigned cls = 0;
    const size_t size = classOf(n, cls);
    Header* h = header();
    char* block = nullptr;
    if (cls != ~0u) {
        if (void* p = h->freeList[cls]) {
            h->freeList[cls] = *static_cast<void**>(p);
            return p;
        }
    } else {
        // the smallest freed block big enough, at most twice too big
        int best = -1;
        for (unsigned i = 0; i < h->largeCount; ++i)
            if (h->large[i].size >= size && h->large[i].size <= size * 2 &&
                (best < 0 || h->large[i].size < h->large[unsigned(best)].size))
                best = int(i);
        if (best >= 0) {
            void* p = h->large[best].payload;
            h->large[best] = h->large[--h->largeCount];
            return p;
        }
    }
    const size_t at = h->bump == 0 ? kFirst : h->bump;
    const size_t end = at + kBlockHeader + size;
    if (!commitTo(end)) return nullptr;
    block = g_base + at;
    h->bump = end;
    reinterpret_cast<uint64_t*>(block)[0] = size;
    reinterpret_cast<uint64_t*>(block)[1] = kTagArena;
    return block + kBlockHeader;
}

void release(void* p) {
    char* block = static_cast<char*>(p) - kBlockHeader;
    uint64_t* meta = reinterpret_cast<uint64_t*>(block);
    if (meta[1] == kTagAligned) {  // over-aligned: the real block is named here
        release(reinterpret_cast<void*>(meta[0]));
        return;
    }
    Header* h = header();
    const size_t size = size_t(meta[0]);
    unsigned cls = 0;
    classOf(size, cls);
    if (cls != ~0u) {
        *static_cast<void**>(p) = h->freeList[cls];
        h->freeList[cls] = p;
    } else if (h->largeCount < kLargeSlots) {
        h->large[h->largeCount++] = {size, p};
    }  // else left unused, as a leak
}

void* take(size_t n, size_t align) {
    if (g_base && g_outside == 0) {
        if (align <= kAlign) return allocate(n);
        // over-aligned: a larger block, noting where the real one starts
        void* raw = allocate(n + align + kBlockHeader);
        if (!raw) return nullptr;
        const uintptr_t at = (reinterpret_cast<uintptr_t>(raw) + kBlockHeader + align - 1) &
                             ~uintptr_t(align - 1);
        uint64_t* meta = reinterpret_cast<uint64_t*>(at - kBlockHeader);
        meta[0] = reinterpret_cast<uint64_t>(raw);
        meta[1] = kTagAligned;
        return reinterpret_cast<void*>(at);
    }
    if (align <= kAlign) return std::malloc(n ? n : 1);
    return alignedFromHeap(n ? n : 1, align);
}

void give(void* p) {
    if (!p) return;
    if (inside(p)) { release(p); return; }
    std::free(p);
}

// an over-aligned block from outside the arena came from alignedFromHeap
void giveAligned(void* p, size_t align) {
    if (!p) return;
    if (inside(p)) { release(p); return; }
    if (align <= kAlign) std::free(p);
    else alignedToHeap(p);
}

}  // namespace

bool enable() {
    if (g_base) return true;
    // the same address in every run, so a snapshot file's pointers hold
    void* base = reserveAt(reinterpret_cast<void*>(kFixedBase), kReserve);
    if (!base) base = reserveAt(nullptr, kReserve);
    if (!base) return false;
    g_base = static_cast<char*>(base);
    // the header page itself
    if (!commit(g_base, kCommitStep)) { g_base = nullptr; return false; }
    std::memset(g_base, 0, sizeof(Header));
    header()->committed = kCommitStep;
    header()->bump = kFirst;
    return true;
}

bool enabled() { return g_base != nullptr; }

Outside::Outside() { ++g_outside; }
Outside::~Outside() { --g_outside; }

bool save(Snapshot& into) {
    if (!g_base) return false;
    release(into);
    const size_t n = header()->bump;
    void* copy = copyBlock(n);
    if (!copy) return false;
    std::memcpy(copy, g_base, n);
    into.data = copy;
    into.size = n;
    return true;
}

bool restore(const Snapshot& from) {
    if (!g_base || !from.data) return false;
    std::memcpy(g_base, from.data, from.size);
    happymac::HostCode::clear();  // code written since is joined to blocks that are gone
    return true;
}

void release(Snapshot& s) {
    if (s.data) freeCopy(s.data, s.size);
    s.data = nullptr;
    s.size = 0;
}

size_t used() { return g_base ? header()->bump : 0; }

uint64_t hash() {
    if (!g_base) return 0;
    uint64_t h = 1469598103934665603ull;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(g_base);
    const size_t n = header()->bump;
    // eight bytes at a time: the block is a multiple of 16
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = (h ^ w) * 1099511628211ull;
    }
    return h;
}

// --- snapshot files ---
// the block's bytes, good only in the same runner at the same addresses

namespace {

constexpr char kFileMagic[8] = {'H', 'M', 'S', 'N', 'A', 'P', '0', '1'};

struct FileHeader {
    char magic[8];
    uint64_t program;  // hash of the runner's own file
    uint64_t imageBase;
    uint64_t arenaBase;
    uint64_t root;
    uint64_t setupMark;
    uint64_t executed;
    uint64_t size;
    uint64_t committed;
};

// the runner's own executable, hashed once
uint64_t programHash() {
    static uint64_t cached = 0;
    if (cached) return cached;
#ifdef _WIN32
    wchar_t path[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
    if (n == 0 || n >= std::size(path)) return 0;
    std::FILE* f = _wfopen(path, L"rb");
#else
    std::FILE* f = std::fopen("/proc/self/exe", "rb");
#endif
    if (!f) return 0;
    uint64_t h = 1469598103934665603ull;
    unsigned char buf[1 << 16];
    size_t got;
    while ((got = std::fread(buf, 1, sizeof buf, f)) > 0)
        for (size_t i = 0; i < got; ++i) h = (h ^ buf[i]) * 1099511628211ull;
    std::fclose(f);
    cached = h ? h : 1;
    return cached;
}

#ifdef _WIN32
uint64_t imageBase() { return reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr)); }
#else
// where the program was loaded: linked without pie, the same every run
uint64_t imageBase() {
    Dl_info info{};
    return dladdr(reinterpret_cast<void*>(&imageBase), &info) ? reinterpret_cast<uint64_t>(info.dli_fbase) : 0;
}
#endif

void say(std::string* why, const char* text) {
    if (why) *why = text;
}

}  // namespace

bool saveFile(const char* path, const FileTag& tag, std::string* why) {
    if (!g_base) { say(why, "the snapshot memory is not in use (give --serve)"); return false; }
    FileHeader fh{};
    std::memcpy(fh.magic, kFileMagic, sizeof fh.magic);
    fh.program = programHash();
    fh.imageBase = imageBase();
    fh.arenaBase = reinterpret_cast<uint64_t>(g_base);
    fh.root = tag.root;
    fh.setupMark = tag.setupMark;
    fh.executed = tag.executed;
    fh.size = header()->bump;
    fh.committed = header()->committed;
    std::FILE* f = std::fopen(path, "wb");
    if (!f) { say(why, "the file could not be created"); return false; }
    const bool ok = std::fwrite(&fh, sizeof fh, 1, f) == 1 &&
                    std::fwrite(g_base, 1, size_t(fh.size), f) == size_t(fh.size);
    if (std::fclose(f) != 0 || !ok) { say(why, "the file could not be written"); return false; }
    return true;
}

bool loadFile(const char* path, FileTag& tag, std::string* why) {
    if (!g_base) { say(why, "the snapshot memory is not in use (give --serve)"); return false; }
    std::FILE* f = std::fopen(path, "rb");
    if (!f) { say(why, "the file could not be opened"); return false; }
    FileHeader fh{};
    auto fail = [&](const char* text) { std::fclose(f); say(why, text); return false; };
    if (std::fread(&fh, sizeof fh, 1, f) != 1 || std::memcmp(fh.magic, kFileMagic, sizeof fh.magic) != 0)
        return fail("not a snapshot file");
    if (fh.program != programHash())
        return fail("it was taken by another build of the runner");
    if (fh.imageBase != imageBase() || fh.arenaBase != reinterpret_cast<uint64_t>(g_base))
        return fail("this runner is at other addresses than the one that took it");
    if (fh.root != tag.root || fh.setupMark != tag.setupMark)
        return fail("this machine was built with other options than the one that took it");
    if (fh.size > kReserve || fh.committed > kReserve || fh.size > fh.committed)
        return fail("the file is damaged");
    // back the whole block before writing it; pages already backed stay as they are
    if (!commit(g_base, size_t(fh.committed)))
        return fail("the memory could not be committed");
    // read into a copy first, so a short file leaves the machine as it was
    void* copy = copyBlock(size_t(fh.size));
    if (!copy) return fail("the memory could not be committed");
    if (std::fread(copy, 1, size_t(fh.size), f) != size_t(fh.size)) {
        freeCopy(copy, size_t(fh.size));
        return fail("the file is short");
    }
    std::fclose(f);
    std::memcpy(g_base, copy, size_t(fh.size));
    freeCopy(copy, size_t(fh.size));
    tag.executed = fh.executed;
    return true;
}

}  // namespace arena

// --- the global allocation functions ---
// these route every new in the runner and the core into the block
// the c heap until enable(), and while an Outside is alive

void* operator new(size_t n) {
    if (void* p = arena::take(n, 16)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return arena::take(n, 16); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return arena::take(n, 16); }
void* operator new(size_t n, std::align_val_t a) {
    if (void* p = arena::take(n, size_t(a))) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n, std::align_val_t a) { return operator new(n, a); }

void operator delete(void* p) noexcept { arena::give(p); }
void operator delete[](void* p) noexcept { arena::give(p); }
void operator delete(void* p, size_t) noexcept { arena::give(p); }
void operator delete[](void* p, size_t) noexcept { arena::give(p); }
void operator delete(void* p, std::align_val_t a) noexcept { arena::giveAligned(p, size_t(a)); }
void operator delete[](void* p, std::align_val_t a) noexcept { arena::giveAligned(p, size_t(a)); }
void operator delete(void* p, size_t, std::align_val_t a) noexcept { arena::giveAligned(p, size_t(a)); }
void operator delete[](void* p, size_t, std::align_val_t a) noexcept { arena::giveAligned(p, size_t(a)); }
