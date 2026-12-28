// quickdraw_accelerator.hpp - the bit blitter inside platinum and iridium
// references: Platinum ASIC ERS 1.0 ch. 2.10, 4.6, 4.7.4; Catalyst Graphics Acceleration ERS 0.9

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/core/scheduler.hpp"

namespace happymac {

// copies, tiles and fills rectangles in dram and vram, a line at a time.
// bit numbers in the comments are the powerpc's, 0 the most significant
class QuickDrawAccelerator {
public:
    struct Registers {
        uint32_t foreground = 0, background = 0;
        uint32_t source = 0, destination = 0;  // the first pixel of each
        uint32_t rowBytes = 0;                 // destination's, then source's
        uint32_t size = 0;                     // lines, then pixels a line
        uint32_t control1 = 0, control2 = 0;
    };
    // control 1: 10 direction, 11-12 depth, 13-15 bit offset, 18-23 and 26-31 the pattern
    static constexpr uint32_t kForward = 1u << 21;
    static constexpr unsigned kDepthShift = 19, kBitOffsetShift = 16, kPatternLinesShift = 8;
    static constexpr uint32_t kPatternBits = 0x3F, kPatternUnit = 8;
    // control 2: 1 interrupt enable, 13 expand, 14 colorize, 15 fill, 28 pattern, 29-31 the mode
    static constexpr uint32_t kInterruptEnable = 1u << 30, kExpand = 1u << 18, kColorize = 1u << 17, kFill = 1u << 16,
                              kPattern = 1u << 3, kModeBits = 7;
    // command and status
    static constexpr uint32_t kBusy = 1u << 31, kDone = 1u << 30, kGo = 1u << 0;
    // quickdraw's transfer modes; the high bit inverts the source
    enum Mode : unsigned { kCopy = 0, kOr = 1, kXor = 2, kBic = 3, kNot = 4 };
    // addresses with the top bit set are the frame buffer's (4.6.2)
    static constexpr uint32_t kFrameBuffer = 1u << 31;
    static constexpr unsigned kBurst = 32, kWord = 8;

    struct Host {
        // up to 32 bytes inside one cache line; false where no memory answers
        std::function<bool(uint32_t address, unsigned bytes, uint8_t* data, bool write)> transfer;
        // the bus clocks of `words` doublewords there, a burst or one word
        std::function<unsigned(uint32_t address, unsigned words, bool write)> clocks;
        std::function<Tick()> busTicks;
        std::function<void(const std::string&)> notBuilt;
    };

    void attach(Scheduler& scheduler, Host host) {
        scheduler_ = &scheduler;
        host_ = std::move(host);
    }

    Registers registers;

    uint32_t status() const { return (busy_ ? kBusy : 0) | (done_ ? kDone : 0); }
    bool busy() const { return busy_; }
    unsigned long long commands() const { return commands_; }
    unsigned long long pixels() const { return pixels_; }

    void reset() {
        registers = {};
        ++generation_;
        busy_ = done_ = false;
    }

    // the go bit; a command in progress takes no other
    void go() {
        if (busy_ || !scheduler_) return;
        r_ = registers;
        width_ = r_.size & 0xFFFF;
        lines_ = r_.size >> 16;
        line_ = 0;
        const unsigned depth = r_.control1 >> kDepthShift & 3;
        if (depth == 3) return unbuilt("the QuickDraw accelerator's undefined pixel depth 3");
        // the smallest rectangle is a pixel; nothing says what none does
        if (!width_ || !lines_) return unbuilt("a QuickDraw accelerator command with an empty rectangle");
        if ((r_.control2 & kPattern) && !(r_.control2 & kFill) && (!patternSide(0) || !patternSide(kPatternLinesShift)))
            return unbuilt("a QuickDraw accelerator pattern of an undefined size");
        if (r_.control2 & kInterruptEnable) return unbuilt("the QuickDraw accelerator's completion interrupt");
        bytes_ = 1u << depth;
        busy_ = true;
        done_ = false;
        ++commands_;
        ++kinds_[fills() ? 0 : (tiles() ? 1 : 2) + (expands() ? 2 : 0)];
        nextLine();
    }

    // one pixel through the transfer logic (table 2-1); `source` is all ones or none when expanded
    static uint32_t combine(uint32_t control2, unsigned bytes, uint32_t source, uint32_t destination, uint32_t fg,
                            uint32_t bg) {
        const uint32_t all = bytes == 4 ? ~0u : (1u << (8 * bytes)) - 1;
        const bool expand = control2 & kExpand, indexed = bytes == 1;
        const uint32_t invert = bytes == 4 ? 0x00FFFFFF : bytes == 2 ? 0x7FFF : 0xFF;
        const unsigned mode = control2 & kModeBits;
        if (expand) {
            // black and white stand in while the colour registers are ignored (4.6.9)
            if (!(control2 & kColorize)) {
                fg = indexed ? all : 0;
                bg = indexed ? 0 : invert;
            }
            if (mode & kNot) source = ~source;
            switch (mode & 3) {
                case kCopy: return ((source & fg) | (~source & bg)) & all;
                case kOr: return ((source & fg) | (~source & destination)) & all;
                case kXor: return (source ^ destination) & all;
                default: return ((source & bg) | (~source & destination)) & all;
            }
        }
        // `ink` has ones where quickdraw's black is: the source itself when indexed
        const uint32_t paper = indexed ? ~source & all : source, ink = indexed ? source : source ^ invert;
        const uint32_t on = mode & kNot ? paper : ink, off = mode & kNot ? ink : paper;
        if (control2 & kColorize) {
            switch (mode & 3) {
                case kCopy: return ((on & fg) | (off & bg)) & all;
                case kOr: return ((off & (destination ^ fg)) ^ fg) & all;
                case kXor: return (on ^ destination) & all;
                default: return ((off & (destination ^ bg)) ^ bg) & all;
            }
        }
        switch (mode & 3) {
            case kCopy: return mode & kNot ? (indexed ? ~source & all : ink) : source;
            case kOr: return (indexed ? on | destination : off & destination) & all;
            case kXor: return (on ^ destination) & all;
            default: return (indexed ? off & destination : on | destination) & all;
        }
    }

    std::string describe() const {
        char line[320];
        std::snprintf(line, sizeof line,
                      "accelerator: %llu commands (%llu fills, tiles %llu and %llu from a bit map, copies %llu and %llu "
                      "from a bit map), %llu pixels, %s; source $%08X, destination $%08X, rows $%08X, size "
                      "$%08X, control $%08X $%08X",
                      commands_, kinds_[0], kinds_[1], kinds_[3], kinds_[2], kinds_[4], pixels_, busy_ ? "busy" : "idle", unsigned(r_.source), unsigned(r_.destination),
                      unsigned(r_.rowBytes), unsigned(r_.size), unsigned(r_.control1), unsigned(r_.control2));
        return line;
    }

private:
    // the master state machine's LD_ADDR, DO_LINE and WAIT (figure 2-9)
    static constexpr unsigned kLineClocks = 3;
    // filling the write fifo takes two states a word (figure 2-11)
    static constexpr unsigned kWordClocks = 2;

    void unbuilt(const char* what) {
        if (host_.notBuilt) host_.notBuilt(what);
    }
    // 8 to 256 pixels, one bit for each; 0 when the field is not one of them
    unsigned patternSide(unsigned shift) const {
        const unsigned v = r_.control1 >> shift & kPatternBits;
        return v && !(v & (v - 1)) ? v * kPatternUnit : 0;
    }

    // a line's memory moves at its end, once its clocks have run
    void nextLine() {
        const uint64_t mine = generation_;
        const unsigned clocks = planLine();
        scheduler_->scheduleAfter(Tick(clocks) * host_.busTicks(), [this, mine] {
            if (mine != generation_) return;
            if (!moveLine()) {
                busy_ = false;
                return;
            }
            pixels_ += width_;
            if (++line_ < lines_) return nextLine();
            busy_ = false;
            done_ = true;
        }, "QuickDraw accelerator");
    }

    bool forward() const { return r_.control1 & kForward; }
    bool expands() const { return r_.control2 & kExpand; }
    bool fills() const { return r_.control2 & kFill; }
    bool tiles() const { return (r_.control2 & kPattern) && !fills(); }
    bool needsDestination() const { return !fills() && (r_.control2 & 3) != kCopy; }

    // the lowest address and the byte count of a line's pixels
    struct Span {
        uint32_t start = 0;
        unsigned bytes = 0;
    };
    Span destinationSpan() const {
        const uint32_t row = r_.rowBytes >> 16;
        const uint32_t first = forward() ? r_.destination + line_ * row : r_.destination - line_ * row;
        const unsigned n = width_ * bytes_;
        return {forward() ? first : first - (n - bytes_), n};
    }
    // the first source pixel's bit address less its memory's base
    uint64_t sourceBit() const {
        const uint32_t row = r_.rowBytes & 0xFFFF;
        const uint32_t first = forward() ? r_.source + line_ * row : r_.source - line_ * row;
        return uint64_t(first) * 8 + (expands() ? r_.control1 >> kBitOffsetShift & 7 : 0);
    }
    unsigned sourcePixelBits() const { return expands() ? 1 : bytes_ * 8; }
    Span sourceSpan() const {
        const uint64_t first = sourceBit();
        const uint64_t length = uint64_t(width_ - 1) * sourcePixelBits();
        const uint64_t low = forward() ? first : first - length;
        const uint64_t end = low + length + sourcePixelBits();
        return {uint32_t(low >> 3), unsigned((end + 7) / 8 - (low >> 3))};
    }
    // the pattern line a destination line shows; patterns lie on their own size (4.6.5)
    Span patternSpan() const {
        const unsigned across = patternSide(0) * sourcePixelBits() / 8;
        const uint32_t total = across * patternSide(kPatternLinesShift);
        const uint32_t row = r_.rowBytes & 0xFFFF;
        const uint32_t moved = forward() ? r_.source + line_ * row : r_.source - line_ * row;
        const uint32_t start = (r_.source & ~(total - 1)) | (moved & (total - 1) & ~(across - 1));
        return {start, across};
    }

    // --- clocks: the memory port takes one request at a time (figure 2-10) ---
    unsigned spanClocks(const Span& s, bool write) const {
        unsigned clocks = 0;
        const uint32_t end = s.start + s.bytes;
        for (uint32_t a = s.start; a != end;) {
            const uint32_t next = std::min<uint64_t>(uint64_t(a / kBurst + 1) * kBurst, end);
            if (!(a % kBurst) && next - a == kBurst) {
                clocks += host_.clocks(a, kBurst / kWord, write);
            } else {
                for (uint32_t w = a & ~(kWord - 1); w < next; w += kWord) clocks += host_.clocks(w, 1, write);
            }
            a = next;
        }
        return clocks;
    }
    unsigned planLine() const {
        const Span d = destinationSpan();
        unsigned memory = spanClocks(d, true);
        if (needsDestination()) memory += spanClocks(d, false);
        if (tiles()) {
            const Span p = patternSpan();
            // a line of 64 bytes or less is loaded once, a longer one as it is used
            const unsigned loads = p.bytes <= 2 * kBurst ? 1 : (width_ * sourcePixelBits() / 8 + p.bytes - 1) / p.bytes;
            memory += spanClocks(p, false) * std::max(1u, loads);
        } else if (!fills()) {
            memory += spanClocks(sourceSpan(), false);
        }
        return kLineClocks + std::max(memory, (d.bytes + kWord - 1) / kWord * kWordClocks);
    }

    // --- data ---
    bool move(const Span& s, std::vector<uint8_t>& data, bool write) {
        data.resize(s.bytes);
        for (unsigned done = 0; done < s.bytes;) {
            const uint32_t a = s.start + done;
            const unsigned n = std::min(kBurst - a % kBurst, s.bytes - done);
            if (!host_.transfer(a, n, data.data() + done, write)) return false;
            done += n;
        }
        return true;
    }
    static uint32_t pixel(const uint8_t* p, unsigned bytes) {
        uint32_t v = 0;
        for (unsigned i = 0; i < bytes; ++i) v = v << 8 | p[i];
        return v;
    }
    bool moveLine() {
        const Span d = destinationSpan();
        if (!fills() && !move(tiles() ? patternSpan() : sourceSpan(), source_, false)) return false;
        if (needsDestination()) {
            if (!move(d, destination_, false)) return false;
        } else {
            destination_.resize(d.bytes);
        }
        const uint32_t all = bytes_ == 4 ? ~0u : (1u << (8 * bytes_)) - 1;
        const uint64_t base = tiles() ? uint64_t(patternSpan().start) * 8 : uint64_t(sourceSpan().start) * 8;
        const unsigned across = tiles() ? patternSpan().bytes * 8 : 0, step = sourcePixelBits();
        // within the pattern's line the start is any pixel
        const uint64_t first = tiles() ? sourceBit() % across : sourceBit() - base;
        for (unsigned i = 0; i < width_; ++i) {
            const unsigned at = (forward() ? i : width_ - 1 - i) * bytes_;
            uint8_t* out = destination_.data() + at;
            uint32_t v;
            if (fills()) {
                v = r_.foreground & all;
            } else {
                uint64_t bit = forward() ? first + uint64_t(i) * step : first - uint64_t(i) * step;
                if (tiles()) bit &= across - 1;  // a power of two
                const uint8_t* in = source_.data() + (bit >> 3);
                const uint32_t s = expands() ? ((*in >> (7 - (bit & 7)) & 1) ? ~0u : 0u) : pixel(in, bytes_);
                v = combine(r_.control2, bytes_, s, pixel(out, bytes_), r_.foreground & all, r_.background & all);
            }
            for (unsigned b = 0; b < bytes_; ++b) out[b] = uint8_t(v >> (8 * (bytes_ - 1 - b)));
        }
        return move(d, destination_, true);
    }

    Scheduler* scheduler_ = nullptr;
    Host host_;
    Registers r_;  // the command being run
    unsigned width_ = 0, lines_ = 0, line_ = 0, bytes_ = 1;
    bool busy_ = false, done_ = false;
    uint64_t generation_ = 0;
    unsigned long long commands_ = 0, pixels_ = 0, kinds_[5] = {};
    std::vector<uint8_t> source_, destination_;
};

}  // namespace happymac
