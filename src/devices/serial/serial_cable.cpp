// serial_cable.cpp - a serial cable between two emulated machines
// references: Guide to the Macintosh Family Hardware, 2nd ed., ch. 10 table 10-1;
//             Z8530 SCC User's Manual (1992) 4.2

#include "happymac/devices/serial/serial_cable.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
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

constexpr double kPicoseconds = 1e12;
constexpr double kPollPs = 250e6;   // 250 us of machine time
constexpr double kForever = std::numeric_limits<double>::infinity();
// an end silent this long is not waited for; this long, its place is taken
constexpr uint64_t kStaleMs = 250, kAbandonedMs = 5000;
constexpr uint32_t kMagic = 0x484D5352u;   // "HMSR"
constexpr unsigned kRing = 4096;
// events on their way before a faster machine waits: what a handshake cannot stop
constexpr unsigned kInFlight = 16;

// an event: kind, bit count, bits, and a time in picoseconds
enum Kind : uint64_t { kCharacter = 1, kBreakOn = 2, kBreakOff = 3 };
constexpr unsigned kTimeBits = 40;
constexpr uint64_t kTimeMask = (uint64_t(1) << kTimeBits) - 1;
uint64_t event(Kind kind, unsigned bits, unsigned count, double ps) {
    return uint64_t(kind) << 61 | uint64_t(count & 31u) << 56 | uint64_t(bits & 0xFFFFu) << kTimeBits |
           std::min(uint64_t(ps), kTimeMask);
}

// the levels an end holds, beside its characters
constexpr uint32_t kDtr = 1u << 0;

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

struct SerialCable::Shared {
    struct End {
        std::atomic<uint32_t> owner;   ///< 0: nobody
        std::atomic<uint64_t> heartbeatMs;
        std::atomic<uint32_t> pins;
        std::atomic<uint64_t> written, taken;   ///< events put in the ring and read from it, ever
        std::atomic<uint64_t> ring[kRing];
    };
    std::atomic<uint32_t> magic;
    End ends[kEnds];
};

static_assert(std::atomic<uint64_t>::is_always_lock_free, "the cable is shared between programs");

std::unique_ptr<SerialCable> SerialCable::join(unsigned number, Scc& scc, Scc::Channel channel, Scheduler& scheduler,
                                               Hertz masterRate, std::string& error, const std::string& scope) {
    if (number < 1 || number > kCables) {
        error = "there is no serial cable " + std::to_string(number) + " (1 to " + std::to_string(kCables) + ")";
        return nullptr;
    }
    const size_t size = sizeof(Shared);
    void* mapping = nullptr;
    Shared* shared = nullptr;
    const std::string name = "happymac-serial-cable-" + scope + std::to_string(number);
#ifdef _WIN32
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(size),
                                  ("Local\\" + name).c_str());
    if (h) shared = static_cast<Shared*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, size));
    if (h && !shared) CloseHandle(h);
    mapping = h;
#else
    const int fd = shm_open(("/" + name).c_str(), O_CREAT | O_RDWR, 0600);
    if (fd >= 0) {
        if (ftruncate(fd, off_t(size)) == 0) {
            void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) shared = static_cast<Shared*>(p);
        }
        close(fd);
    }
#endif
    if (!shared) {
        error = "the serial cable's shared memory could not be made";
        return nullptr;
    }
    // new shared memory is zero; the first end marks it
    uint32_t expected = 0;
    shared->magic.compare_exchange_strong(expected, kMagic);
    const uint32_t token = newToken();
    const uint64_t wall = wallMs();
    for (unsigned i = 0; i < kEnds; ++i) {
        Shared::End& e = shared->ends[i];
        uint32_t owner = e.owner.load();
        if (owner != 0 && wall - e.heartbeatMs.load() <= kAbandonedMs) continue;
        if (!e.owner.compare_exchange_strong(owner, token)) continue;
        e.pins.store(0);
        e.heartbeatMs.store(wall);
        return std::unique_ptr<SerialCable>(
            new SerialCable(number, i, shared, mapping, scc, channel, scheduler, masterRate));
    }
#ifdef _WIN32
    UnmapViewOfFile(shared);
    CloseHandle(static_cast<HANDLE>(mapping));
#else
    munmap(shared, size);
#endif
    error = "both ends of serial cable " + std::to_string(number) + " are taken";
    return nullptr;
}

SerialCable::SerialCable(unsigned number, unsigned end, Shared* shared, void* mapping, Scc& scc, Scc::Channel channel,
                         Scheduler& scheduler, Hertz masterRate)
    : number_(number), end_(end), shared_(shared), mapping_(mapping), scc_(scc), channel_(channel),
      scheduler_(scheduler), toPs_(kPicoseconds / double(masterRate)) {
    Shared::End& other = shared_->ends[1 - end_];
    read_ = other.written.load(std::memory_order_acquire);
    other.taken.store(read_, std::memory_order_release);
    scc_.attachLine(channel_, this);
    poll();
}

SerialCable::~SerialCable() {
    scheduler_.cancel(pollEvent_);
    scheduler_.cancel(sampleEvent_);
    scc_.attachLine(channel_, nullptr);
    if (inBreak_) scc_.lineBreak(channel_, false);
    scc_.clearToSend(channel_, false);
    Shared::End& me = shared_->ends[end_];
    me.pins.store(0);
    me.owner.store(0);
#ifdef _WIN32
    UnmapViewOfFile(shared_);
    CloseHandle(static_cast<HANDLE>(mapping_));
#else
    munmap(shared_, sizeof(Shared));
#endif
}

bool SerialCable::otherAlive() const {
    const Shared::End& other = shared_->ends[1 - end_];
    return other.owner.load() != 0 && wallMs() - other.heartbeatMs.load() <= kStaleMs;
}

std::string SerialCable::summary() const {
    std::string s = "serial cable " + std::to_string(number_) + ", end " + std::to_string(end_ + 1) + ": " +
                    std::to_string(sent_) + " characters sent, " + std::to_string(received_) + " received";
    if (errors_) s += ", " + std::to_string(errors_) + " framing or parity errors";
    if (lost_) s += ", " + std::to_string(lost_) + " lost to an end that was not running";
    return s;
}

// --- sending ---

void SerialCable::publish(uint64_t e) {
    Shared::End& me = shared_->ends[end_];
    const uint64_t n = me.written.load(std::memory_order_relaxed);
    // a machine ahead of the other waits, so a handshake is seen in time
    while (n - me.taken.load(std::memory_order_acquire) >= kInFlight && otherAlive()) {
        me.heartbeatMs.store(wallMs());
        take();   // the other end may be waiting too
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    if (n - me.taken.load(std::memory_order_acquire) >= kRing || shared_->ends[1 - end_].owner.load() == 0) {
        ++lost_;
        return;
    }
    me.ring[n % kRing].store(e, std::memory_order_relaxed);
    me.written.store(n + 1, std::memory_order_release);
}

void SerialCable::character(const Scc::LineCharacter& c) {
    // the driver floats without RTS, and a break holds the line low
    if (!driving_ || breaking_) return;
    ++sent_;
    publish(event(kCharacter, c.bits, c.count, double(c.bit) * toPs_));
}

void SerialCable::pins(bool dtr, bool rts, bool sendBreak) {
    pins_ = dtr ? kDtr : 0u;
    shared_->ends[end_].pins.store(pins_);
    driving_ = rts;
    const bool low = rts && sendBreak;
    if (low == breaking_) return;
    breaking_ = low;
    if (low) breakSince_ = now();
    publish(event(low ? kBreakOn : kBreakOff, 0, 0, low ? 0.0 : now() - breakSince_));
}

// --- receiving ---

void SerialCable::poll() {
    Shared::End& me = shared_->ends[end_];
    me.heartbeatMs.store(wallMs());
    const uint64_t before = read_;
    take();
    // HSKo is /DTR inverted and reaches /CTS as it is: a ready far end reads as CTS clear, like an open pin
    const Shared::End& other = shared_->ends[1 - end_];
    const bool ready = other.owner.load() != 0 && !(other.pins.load() & kDtr);
    if (ready != ready_ || read_ != before) scheduler_.noteHostInput();
    ready_ = ready;
    scc_.clearToSend(channel_, ready);
    pollEvent_ = scheduler_.scheduleHostPollAfter(std::max<Tick>(1, Tick(std::llround(kPollPs / toPs_))), [this] { poll(); }, "serial cable");
    seek();
}

void SerialCable::take() {
    Shared::End& other = shared_->ends[1 - end_];
    const uint64_t written = other.written.load(std::memory_order_acquire);
    while (read_ != written) {
        const uint64_t e = other.ring[read_++ % kRing].load(std::memory_order_relaxed);
        const double ps = double(e & kTimeMask);
        switch (e >> 61) {
        case kCharacter:
            for (unsigned i = 0, n = unsigned(e >> 56 & 31u); i < n; ++i) add(e >> (kTimeBits + i) & 1u, ps);
            break;
        case kBreakOn: add(false, kForever); break;
        case kBreakOff: {
            if (runs_.empty() || runs_.back().length != kForever) break;
            const double begun = runs_.size() == 1 ? now() - lineAt_ : 0.0;
            runs_.back().length = std::max(ps, begun);
            add(true, 1.0);
            break;
        }
        default: break;
        }
    }
    other.taken.store(read_, std::memory_order_release);
}

void SerialCable::add(bool high, double length) {
    if (runs_.empty()) lineAt_ = now();
    if (!runs_.empty() && runs_.back().high == high) runs_.back().length += length;
    else runs_.push_back({high, length});
}

bool SerialCable::levelAt(double t) const {
    double at = lineAt_;
    for (const Run& r : runs_) {
        at += r.length;
        if (t < at) return r.high;
    }
    return true;
}

void SerialCable::consume(double upTo) {
    while (!runs_.empty() && lineAt_ + runs_.front().length <= upTo) {
        lineAt_ += runs_.front().length;
        runs_.pop_front();
    }
    if (runs_.empty() || upTo <= lineAt_) return;
    runs_.front().length -= upTo - lineAt_;
    lineAt_ = upTo;
}

void SerialCable::at(double t, Scheduler::Action action) {
    const double left = std::max(0.0, t - now());
    waiting_ = true;
    sampleEvent_ = scheduler_.scheduleAfter(Tick(std::llround(left / toPs_)), std::move(action), "serial cable character");
}

// the next start bit, sampled in the middle of each bit of the receiver's own (4.2.2)
void SerialCable::seek() {
    if (waiting_) return;
    if (inBreak_) return waitForHigh();
    while (!runs_.empty() && runs_.front().high) {
        lineAt_ += runs_.front().length;
        runs_.pop_front();
    }
    if (runs_.empty()) return;
    lineAt_ = std::max(lineAt_, now());
    const Scc::ReceiverFormat f = scc_.receiverFormat(channel_);
    if (f.bit == 0) {
        // no receiver: this low goes by unseen
        if (runs_.front().length != kForever) consume(lineAt_ + runs_.front().length);
        return;
    }
    const double bit = double(f.bit) * toPs_, edge = lineAt_;
    unsigned value = 0;
    bool odd = false;
    for (unsigned i = 0; i < f.dataBits; ++i)
        if (levelAt(edge + (i + 1.5) * bit)) value |= 1u << i, odd = !odd;
    unsigned next = f.dataBits + 1;
    bool parityBit = false;
    if (f.parity) {
        parityBit = levelAt(edge + (next + 0.5) * bit);
        value |= unsigned(parityBit) << f.dataBits;   // seen with fewer than eight bits
        ++next;
    }
    const double stopAt = edge + (next + 0.5) * bit;
    const bool stop = levelAt(stopAt), parityError = f.parity && (odd != parityBit) == f.even;
    at(stopAt, [this, value = uint8_t(value), parityError, stop, isBreak = !stop && !value, stopAt] {
        waiting_ = false;
        sampled(value, parityError, !stop, isBreak, stopAt);
    });
}

void SerialCable::sampled(uint8_t value, bool parityError, bool framingError, bool isBreak, double upTo) {
    consume(upTo);
    if (isBreak) {
        inBreak_ = true;
        scc_.lineBreak(channel_, true);
        return waitForHigh();
    }
    ++received_;
    errors_ += parityError || framingError;
    scc_.lineCharacter(channel_, value, parityError, framingError);
    // the rest of a low stop bit is not a start bit
    if (framingError && !runs_.empty() && !runs_.front().high && runs_.front().length != kForever)
        consume(lineAt_ + runs_.front().length);
    seek();
}

void SerialCable::waitForHigh() {
    if (!runs_.empty() && !runs_.front().high) {
        if (runs_.front().length == kForever) return;   // the far end's word comes with a poll
        at(lineAt_ + runs_.front().length, [this, end = lineAt_ + runs_.front().length] {
            waiting_ = false;
            consume(end);
            waitForHigh();
        });
        return;
    }
    // a break leaves one null character, without a framing error; odd parity finds it wrong (4.2.2)
    inBreak_ = false;
    const Scc::ReceiverFormat f = scc_.receiverFormat(channel_);
    scc_.lineCharacter(channel_, 0, f.parity && !f.even, false);
    scc_.lineBreak(channel_, false);
    seek();
}

}  // namespace happymac
