// scsi_cable.cpp - a scsi cable between emulated machines
// references: Inside Macintosh: Devices ch. 3 "SCSISelect"

#include "happymac/devices/scsi/scsi_cable.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace happymac {

namespace {

constexpr uint64_t kPicoseconds = 1'000'000'000'000ull;
constexpr uint64_t kMicrosecond = 1'000'000ull;   // in picoseconds
constexpr uint64_t kMillisecond = 1'000'000'000ull;

// lookaheads: tight in a transaction, middling in selection
// all well inside the 250 ms selection wait
constexpr uint64_t kBusyLookahead = kMicrosecond / 2;
constexpr uint64_t kBusyPeriod = kMicrosecond / 4;
constexpr uint64_t kSelectLookahead = 20 * kMicrosecond;
constexpr uint64_t kSelectPeriod = 10 * kMicrosecond;
constexpr uint64_t kIdleLookahead = 2 * kMillisecond;
constexpr uint64_t kIdlePeriod = 50 * kMicrosecond;
// an end silent this long is not waited for
constexpr uint64_t kStaleMs = 250;
// silent this long: its place is taken
constexpr uint64_t kAbandonedMs = 5000;
// this far behind while free: catches up
constexpr uint64_t kResumeGap = 50 * kMillisecond;
// spin this long, then sleep
constexpr uint64_t kSpinMs = 20;

constexpr uint32_t kMagic = 0x484D5343u;   // "HMSC"
constexpr unsigned kRing = 4096;

uint64_t wallMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

uint32_t newToken() {
    static std::atomic<uint32_t> counter{0};
#ifdef _WIN32
    const uint32_t pid = uint32_t(GetCurrentProcessId());
#else
    const uint32_t pid = uint32_t(getpid());
#endif
    return ((pid << 8) ^ ++counter) | 1u;
}

}  // namespace

struct ScsiCable::Shared {
    struct Change {
        std::atomic<uint64_t> timePs;
        std::atomic<uint32_t> lines;
    };
    struct End {
        std::atomic<uint32_t> owner;        ///< 0: nobody
        std::atomic<uint64_t> heartbeatMs;
        std::atomic<uint64_t> timePs;       ///< how far this end's machine has run
        std::atomic<uint32_t> lines;        ///< what it asserts now
        std::atomic<uint64_t> written;      ///< changes put in the ring, ever
        Change ring[kRing];
    };
    std::atomic<uint32_t> magic;
    End ends[kEnds];
};

static_assert(std::atomic<uint64_t>::is_always_lock_free,
              "the cable's clock is shared between programs");

std::unique_ptr<ScsiCable> ScsiCable::join(unsigned number, ScsiBus& bus,
                                          Scheduler& scheduler, Hertz masterRate,
                                          std::string& error) {
    if (number < 1 || number > kCables) {
        error = "there is no SCSI cable " + std::to_string(number) + " (1 to " +
                std::to_string(kCables) + ")";
        return nullptr;
    }
    const size_t size = sizeof(Shared);
    void* mapping = nullptr;
    Shared* shared = nullptr;
#ifdef _WIN32
    const std::string name = "Local\\happymac-scsi-cable-" + std::to_string(number);
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                  DWORD(uint64_t(size) >> 32), DWORD(size & 0xFFFFFFFFu),
                                  name.c_str());
    if (!h) { error = "the SCSI cable's shared memory could not be made"; return nullptr; }
    shared = static_cast<Shared*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, size));
    if (!shared) {
        CloseHandle(h);
        error = "the SCSI cable's shared memory could not be mapped";
        return nullptr;
    }
    mapping = h;
#else
    const std::string name = "/happymac-scsi-cable-" + std::to_string(number);
    const int fd = shm_open(name.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd < 0) { error = "the SCSI cable's shared memory could not be made"; return nullptr; }
    if (ftruncate(fd, off_t(size)) != 0) {
        close(fd);
        error = "the SCSI cable's shared memory could not be sized";
        return nullptr;
    }
    void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { error = "the SCSI cable's shared memory could not be mapped"; return nullptr; }
    shared = static_cast<Shared*>(p);
#endif
    // new shared memory is zero; the first end marks it
    uint32_t expected = 0;
    shared->magic.compare_exchange_strong(expected, kMagic);

    const uint32_t token = newToken();
    const uint64_t wall = wallMs();
    for (unsigned i = 0; i < kEnds; ++i) {
        Shared::End& e = shared->ends[i];
        uint32_t owner = e.owner.load();
        const bool free = owner == 0;
        const bool abandoned = !free && wall - e.heartbeatMs.load() > kAbandonedMs;
        if (!free && !abandoned) continue;
        if (!e.owner.compare_exchange_strong(owner, token)) continue;
        e.lines.store(0);
        e.heartbeatMs.store(wall);
        return std::unique_ptr<ScsiCable>(
            new ScsiCable(number, i, shared, mapping, bus, scheduler, masterRate));
    }
#ifdef _WIN32
    UnmapViewOfFile(shared);
    CloseHandle(static_cast<HANDLE>(mapping));
#else
    munmap(shared, size);
#endif
    error = "every end of SCSI cable " + std::to_string(number) + " is taken";
    return nullptr;
}

ScsiCable::ScsiCable(unsigned number, unsigned end, Shared* shared, void* mapping,
                     ScsiBus& bus, Scheduler& scheduler, Hertz masterRate)
    : number_(number), end_(end), shared_(shared), mapping_(mapping), bus_(bus),
      scheduler_(scheduler), rate_(masterRate) {
    // join at the furthest live end's time
    const uint64_t wall = wallMs();
    uint64_t latest = 0;
    for (unsigned i = 0; i < kEnds; ++i) {
        if (i == end_) continue;
        Shared::End& e = shared_->ends[i];
        read_[i] = e.written.load(std::memory_order_acquire);
        if (e.owner.load() == 0) continue;
        remote_[i] = e.lines.load();
        if (wall - e.heartbeatMs.load() <= kStaleMs && e.timePs.load() > latest)
            latest = e.timePs.load();
    }
    const uint64_t local = cableTime();
    if (latest > local) offsetPs_ = latest - local;
    Shared::End& me = shared_->ends[end_];
    me.timePs.store(cableTime());
    bus_.onLocalChange([this](uint32_t lines) { publish(lines); });
    uint32_t combined = 0;
    for (uint32_t r : remote_) combined |= r;
    bus_.setRemote(combined);
    sync();
}

ScsiCable::~ScsiCable() {
    closing_ = true;
    scheduler_.cancel(next_);
    bus_.onLocalChange(nullptr);
    publish(0);
    bus_.setRemote(0);
    Shared::End& me = shared_->ends[end_];
    me.owner.store(0);
#ifdef _WIN32
    UnmapViewOfFile(shared_);
    CloseHandle(static_cast<HANDLE>(mapping_));
#else
    munmap(shared_, sizeof(Shared));
#endif
}

uint64_t ScsiCable::cableTime() const {
    const Tick ps = scheduler_.now() * Tick(kPicoseconds) / Tick(rate_);
    return uint64_t(ps) + offsetPs_;
}

bool ScsiCable::busy() const {
    constexpr uint32_t kInUse = ScsiBus::kLineBsy | ScsiBus::kLineSel | ScsiBus::kLineRst;
    return ((bus_.localLines() | bus_.remoteLines()) & kInUse) != 0;
}

// how closely to keep step with the others
ScsiCable::Pace ScsiCable::pace() {
    constexpr uint32_t kInUse = ScsiBus::kLineBsy | ScsiBus::kLineSel | ScsiBus::kLineRst;
    const uint32_t local = bus_.localLines(), remote = bus_.remoteLines();
    if (((local | remote) & kInUse) == 0) {
        localSeen_ = remoteSeen_ = false;
        return {kIdleLookahead, kIdlePeriod};
    }
    if (local) localSeen_ = true;
    if (remote) remoteSeen_ = true;
    if (localSeen_ && remoteSeen_) return {kBusyLookahead, kBusyPeriod};
    if ((local | remote) & (ScsiBus::kLineSel | ScsiBus::kLineRst))
        return {kSelectLookahead, kSelectPeriod};
    return {kIdleLookahead, kIdlePeriod};
}

void ScsiCable::publish(uint32_t lines) {
    Shared::End& me = shared_->ends[end_];
    const uint64_t w = me.written.load(std::memory_order_relaxed);
    Shared::Change& c = me.ring[w % kRing];
    c.timePs.store(cableTime(), std::memory_order_relaxed);
    c.lines.store(lines, std::memory_order_relaxed);
    me.lines.store(lines, std::memory_order_relaxed);
    me.written.store(w + 1, std::memory_order_release);
    ++sent_;
}

void ScsiCable::sync() {
    if (closing_) return;
    Shared::End& me = shared_->ends[end_];
    uint64_t now = cableTime();
    uint64_t wall = wallMs();
    me.timePs.store(now, std::memory_order_release);
    me.heartbeatMs.store(wall);

    // back from a pause: catch up while the bus is free
    if (!busy()) {
        uint64_t latest = 0;
        for (unsigned i = 0; i < kEnds; ++i) {
            if (i == end_) continue;
            Shared::End& e = shared_->ends[i];
            if (e.owner.load() == 0 || wall - e.heartbeatMs.load() > kStaleMs) continue;
            if (e.timePs.load() > latest) latest = e.timePs.load();
        }
        if (latest > now + kResumeGap) {
            offsetPs_ += latest - now;
            now = cableTime();
            me.timePs.store(now, std::memory_order_release);
        }
    }

    // wait for live ends within the lookahead
    const uint64_t lookahead = pace().lookahead;
    for (unsigned i = 0; i < kEnds; ++i) {
        if (i == end_) continue;
        Shared::End& e = shared_->ends[i];
        bool waited = false;
        uint64_t waitStart = 0;   // read only once there is something to wait for
        for (unsigned spin = 0;; ++spin) {
            if (e.owner.load() == 0) break;
            if (e.timePs.load(std::memory_order_acquire) + lookahead >= now) break;
            const uint64_t w = wallMs();
            if (spin == 0) waitStart = w;
            if (w - e.heartbeatMs.load() > kStaleMs) break;
            if (!waited) { waited = true; ++waits_; }
            // heartbeat while waiting
            if ((spin & 1023u) == 0) me.heartbeatMs.store(w);
            // yield, not sleep: windows sleeps a millisecond
            if (w - waitStart < kSpinMs) std::this_thread::yield();
            else std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    // take the others' changes, in order
    for (unsigned i = 0; i < kEnds; ++i) {
        if (i == end_) continue;
        Shared::End& e = shared_->ends[i];
        const uint64_t w = e.written.load(std::memory_order_acquire);
        if (w < read_[i]) read_[i] = w;   // a new program at that end
        if (e.owner.load() == 0) {
            // gone: its lines released
            read_[i] = w;
            if (remote_[i] != 0) {
                remote_[i] = 0;
                uint32_t combined = 0;
                for (uint32_t r : remote_) combined |= r;
                bus_.setRemote(combined);
            }
            continue;
        }
        if (w - read_[i] > kRing) {
            // lapped: its present lines stand for the rest
            read_[i] = w;
            remote_[i] = e.lines.load();
            ++received_;
        }
        while (read_[i] < w) {
            Shared::Change& c = e.ring[read_[i] % kRing];
            if (c.timePs.load(std::memory_order_relaxed) > now) break;
            remote_[i] = c.lines.load(std::memory_order_relaxed);
            ++read_[i];
            ++received_;
            uint32_t combined = 0;
            for (uint32_t r : remote_) combined |= r;
            bus_.setRemote(combined);
        }
    }

    const uint64_t period = pace().period;
    Tick ticks = Tick(period) * Tick(rate_) / Tick(kPicoseconds);
    if (ticks == 0) ticks = 1;
    next_ = scheduler_.scheduleAfter(ticks, [this] { sync(); }, "SCSI cable");
}

std::string ScsiCable::summary() const {
    char line[160];
    std::snprintf(line, sizeof line,
                  "SCSI cable %u, end %u: %llu line changes sent, %llu taken, %llu waits",
                  number_, end_ + 1, sent_, received_, waits_);
    return line;
}

}  // namespace happymac
