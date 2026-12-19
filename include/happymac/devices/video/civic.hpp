// civic.hpp - civic, casio, sebastian, endeavor and clifton of the av macs
// references: Quadra 840AV/Centris 660AV Developer Note; Apple HardwarePrivateEqu.a, DepVideoEqu.a, CivicDriver.a, CivicDeclVideo.r; ICD2053B data sheet

#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// sebastian, the av macs' clut and dac (registers from apple's source)
// data: red, green, blue, alpha per entry; PCBR bits 2-0 depth
class Sebastian : public Device {
public:
    static constexpr unsigned kAddress = 0x00, kData = 0x10, kPcbr = 0x20;
    static constexpr unsigned kDepthMask = 7;
    static constexpr unsigned kVideoInClut = 6;
    static constexpr unsigned kEntries = 256;

    explicit Sebastian(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }

    void reset(bool asserted) override {
        if (!asserted) return;
        address_ = 0;
        component_ = 0;
        pcbr_ = 0;
    }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned reg = unsigned(offset) & 0x30u;
        const bool write = c.kind == AccessKind::Write;
        const uint8_t in = uint8_t(c.data >> (8u * (c.size - 1u)));
        uint8_t out = 0;
        switch (reg) {
        case kAddress:
            if (write) { address_ = in; component_ = 0; } else out = address_;
            break;
        case kData: {
            uint32_t& e = clut_[selected()][address_];
            const unsigned shift = 24u - 8u * component_;
            if (write) e = (e & ~(0xFFu << shift)) | (uint32_t(in) << shift);
            else out = uint8_t(e >> shift);
            if (++component_ == 4) { component_ = 0; ++address_; }
            break;
        }
        case kPcbr:
            if (write) pcbr_ = in; else out = pcbr_;
            break;
        default:
            break;
        }
        if (write) c.completeWrite();
        else c.completeRead(BusData(out) << (8u * (c.size - 1u)));
    }

    // bits per pixel from PCBR (0: unknown code)
    unsigned bitsPerPixel() const {
        static constexpr unsigned kDepths[8] = {1, 2, 4, 8, 16, 32, 0, 0};
        return kDepths[pcbr_ & kDepthMask];
    }
    // graphics clut entry as 0xRRGGBB
    uint32_t colour(unsigned index) const { return clut_[0][index & 0xFFu] >> 8; }
    uint8_t pcbr() const { return pcbr_; }

private:
    unsigned selected() const { return (pcbr_ >> kVideoInClut) & 1u; }

    std::string name_;
    std::array<std::array<uint32_t, kEntries>, 2> clut_{};   ///< R, G, B, alpha
    uint8_t address_ = 0;
    unsigned component_ = 0;
    uint8_t pcbr_ = 0;
};

// endeavor, the 840av's dot clock: 8 x ref x M / N
// ref: PAL 17.734475 MHz clear, NTSC 14.31818 MHz set
class Endeavor : public Device {
public:
    static constexpr unsigned kM = 0x00, kN = 0x10, kClk = 0x20;
    static constexpr double kPalHz = 17'734'475.0;
    static constexpr double kNtscHz = 14'318'180.0;
    static constexpr double kMultiplier = 8.0;

    // ntscSelected reads the ymca's clock select
    Endeavor(std::string name, std::function<bool()> ntscSelected)
        : name_(std::move(name)), ntscSelected_(std::move(ntscSelected)) {}
    const std::string& name() const override { return name_; }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned reg = unsigned(offset) & 0x30u;
        uint8_t* r = reg == kM ? &m_ : reg == kN ? &n_ : reg == kClk ? &clk_ : nullptr;
        if (c.kind == AccessKind::Write) {
            if (r) *r = uint8_t(c.data >> (8u * (c.size - 1u)));
            if (r == &clk_ && clk_ != 0 && !reportedClockB_) {
                reportedClockB_ = true;
                Log::info("video", "Endeavor clock B selected: what it is, no source says");
            }
            c.completeWrite();
            return;
        }
        c.completeRead(BusData(r ? *r : 0) << (8u * (c.size - 1u)));
    }

    double frequencyHz() const {
        if (n_ == 0 || clk_ != 0) return 0;
        return kMultiplier * (ntscSelected_() ? kNtscHz : kPalHz) * m_ / n_;
    }

private:
    std::string name_;
    std::function<bool()> ntscSelected_;
    uint8_t m_ = 0, n_ = 0, clk_ = 0;
    bool reportedClockB_ = false;
};

// clifton plus, the 660av's dot clock, taken as an icd2053b
// SCLK on each write, data bit 0 on DATA; reads all ones
class Clifton : public Device {
public:
    // icd2053b: 8-bit control, 22-bit program word
    static constexpr unsigned kControlBits = 8;
    static constexpr unsigned kProgramBits = 22;
    // control bits (figure 1, table 1)
    static constexpr uint8_t kEnableProgramWord = 0x01;
    static constexpr uint8_t kOeControl = 0x02;
    static constexpr uint8_t kMuxrefControl = 0x04;
    // power-up control: CLKOUT = ref
    static constexpr uint8_t kControlAtPowerUp = 0x04;

    Clifton(std::string name, std::function<bool()> ntscSelected)
        : name_(std::move(name)), ntscSelected_(std::move(ntscSelected)) {}
    const std::string& name() const override { return name_; }

    void access(BusCycle& c, Address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        if (c.kind == AccessKind::Write) {
            shift((c.data >> (8u * (c.size - 1u))) & 1u);
            c.completeWrite();
            return;
        }
        c.completeRead(c.size >= 4 ? BusData(0xFFFFFFFFu) : (BusData(1) << (8u * c.size)) - 1u);
    }

    // one SCLK edge; lsb first, a 0 stuffed after three 1s
    void shift(unsigned bit) {
        if (ones_ == 4) {  // the protocol word's closing 0
            ones_ = 0;
            return;
        }
        if (ones_ == 3) {
            if (bit == 0) {  // a stuffed 0: not data
                ones_ = 0;
                return;
            }
            ones_ = 4;  // the fourth 1: the protocol word
            protocol();
            return;
        }
        ones_ = bit ? ones_ + 1u : 0u;
        serial_ = (serial_ << 1) | bit;
        ++count_;
    }

    double frequencyHz() const {
        const double ref = ntscSelected_() ? Endeavor::kNtscHz : Endeavor::kPalHz;
        if (control_ & kOeControl) return 0;  // "CLKOUT is three-stated"
        if (control_ & kMuxrefControl) return ref;  // "CLKOUT is f(REF)"
        if (!programmed_) return 0;
        // f = 2 x ref x P / Q / 2^n (table 2)
        const unsigned q = ((program_ >> 4) & 0x7Fu) + 2u;
        const unsigned m = (program_ >> 11) & 0x7u;
        const unsigned p = ((program_ >> 15) & 0x7Fu) + 3u;
        return 2.0 * ref * p / q / double(1u << m);
    }

    uint8_t control() const { return control_; }
    uint32_t program() const { return program_; }

private:
    // bits arrive lsb first; reverse them out
    uint32_t takeBits(unsigned skip, unsigned n) const {
        uint32_t v = 0;
        for (unsigned k = 0; k < n; ++k)
            v |= uint32_t((serial_ >> (skip + n - 1u - k)) & 1u) << k;
        return v;
    }

    void protocol() {
        // the control byte precedes the protocol word
        constexpr unsigned kLead = 4;
        if (count_ >= kLead + kControlBits) {
            const bool loading = control_ & kEnableProgramWord;
            const unsigned since = count_;
            control_ = uint8_t(takeBits(kLead, kControlBits));
            // step 3: load control to latch the program word
            if (loading && since >= kLead + kControlBits + kProgramBits) {
                program_ = takeBits(kLead + kControlBits, kProgramBits);
                programmed_ = true;
            }
        }
        serial_ = 0;
        count_ = 0;
    }

    std::string name_;
    std::function<bool()> ntscSelected_;
    uint64_t serial_ = 0;
    unsigned count_ = 0;
    unsigned ones_ = 0;
    uint8_t control_ = kControlAtPowerUp;
    uint32_t program_ = 0;
    bool programmed_ = false;
};

// civic, the av macs' video controller, with casio's timing
// bit-serial registers: one bit per long, lsb first
// vertical in half lines, horizontal in units of one or two dots
// VBL flag at VFP; VBLClr 0 clears and holds; slot 0's interrupt
class Civic : public Device {
public:
    // pCivicRegTable: offset, bits
    enum Register : unsigned {
        kVblInt, kEnable, kVdcInt, kVdcClr, kVdcEnb, kVidInSize, kVdcClk, kScanCtl,
        kGscDivide, kVscDivide, kVramSize, kRefreshCtl, kBusSize, kSpeedCtl, kConvEnb,
        kSenseCtl, kSense0, kSense1, kSense2, kTristate, kSyncClr, kReadSense, kRowWords,
        kBaseAddr, kVldb, kVhltb, kVActHi, kReset, kVblEnb, kHldb, kHhltb, kHActHi,
        kVblClr, kAdjF2, kAdjF1, kTestEnb, kCntTest, kHSerr, kVInHal, kVInHfpd, kVInHfp,
        kHlfLn, kHEq, kHsp, kHbWay, kHal, kHfp, kHPix, kPipeD, kVhLine, kVSync, kVbpEq,
        kVbp, kVal, kVInVal, kVInVfp, kVfp, kVfpEq, kCurLine, kVInDoubleLine, kRegisterCount,
    };
    struct Field { uint16_t offset; uint8_t bits; };
    static constexpr Field kFields[kRegisterCount] = {
        {0x000, 1}, {0x004, 1}, {0x008, 1}, {0x00C, 1}, {0x010, 1}, {0x014, 1}, {0x018, 1},
        {0x01C, 1}, {0x020, 3}, {0x02C, 1}, {0x040, 1}, {0x044, 2}, {0x04C, 1}, {0x050, 1},
        {0x054, 1}, {0x058, 1}, {0x05C, 1}, {0x060, 1}, {0x064, 1}, {0x068, 1}, {0x06C, 1},
        {0x080, 3}, {0x08C, 8}, {0x0C0, 9}, {0x100, 1}, {0x104, 1}, {0x108, 1}, {0x10C, 1},
        {0x110, 1}, {0x114, 1}, {0x118, 1}, {0x11C, 1}, {0x120, 1}, {0x124, 1}, {0x128, 1},
        {0x12C, 1}, {0x140, 12}, {0x180, 12}, {0x1C0, 12}, {0x200, 2}, {0x240, 12},
        {0x280, 12}, {0x2C0, 8}, {0x300, 12}, {0x340, 12}, {0x380, 12}, {0x3C0, 12},
        {0x400, 12}, {0x440, 10}, {0x480, 12}, {0x4C0, 12}, {0x500, 12}, {0x540, 12},
        {0x580, 12}, {0x5C0, 12}, {0x600, 12}, {0x640, 12}, {0x680, 12}, {0x6C0, 12},
        {0x208, 1},
    };
    static constexpr unsigned kBlockBytes = 0x800;
    // BaseAddr in 32-byte units
    static constexpr unsigned kBaseUnit = 32;
    // RowWords in 32-byte units
    static constexpr unsigned kRowUnit = 32;

    using Changed = std::function<void()>;
    using DotClock = std::function<double()>;

    Civic(std::string name, Machine& machine, Sebastian& sebastian, DotClock dotClock,
          Changed changed)
        : name_(std::move(name)), machine_(machine), sebastian_(sebastian),
          dotClock_(std::move(dotClock)), changed_(std::move(changed)) {}
    const std::string& name() const override { return name_; }

    void connectMonitor(const Monitor& m) { monitor_ = m; }
    const Monitor& monitor() const { return monitor_; }

    void reset(bool asserted) override {
        if (!asserted) return;
        bits_.fill(false);
        stopCasio();
        vblFlag_ = false;
    }

    void access(BusCycle& c, Address offset) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const unsigned at = unsigned(offset) & (kBlockBytes - 1u);
        const unsigned cell = at & ~3u;
        // the bit is the long's last byte lane
        const unsigned first = at & 3u, last = first + (c.size > 4 ? 4u : c.size) - 1u;
        const bool hasBit = last == 3u;
        if (c.kind == AccessKind::Write) {
            if (hasBit) writeBit(cell, (c.data & 1u) != 0);
            c.completeWrite();
            return;
        }
        c.completeRead(BusData(hasBit && readBit(cell) ? 1u : 0u));
    }

    unsigned field(Register r) const {
        unsigned v = 0;
        for (unsigned b = 0; b < kFields[r].bits; ++b)
            if (bits_[kFields[r].offset / 4u + b]) v |= 1u << b;
        return v;
    }

    // the vbl interrupt request
    bool vblRequest() const { return vblFlag_ && field(kVblEnb); }
    bool vblFlag() const { return vblFlag_; }
    bool casioRunning() const { return running_; }
    // pictures finished
    unsigned long long frameCount() const { return frames_; }

    // the shown picture; empty while stopped
    unsigned width() const { return running_ ? (field(kHfp) - field(kHal)) * unitDots() : 0; }
    unsigned height() const { return running_ ? (field(kVfp) - field(kVal)) / 2u : 0; }
    std::vector<uint32_t> frame(const uint8_t* vram, size_t vramBytes) const;

private:
    // dots per unit: one at 32 bpp or 16 with BusSize 0
    unsigned unitDots() const {
        const unsigned bpp = sebastian_.bitsPerPixel();
        if (bpp >= 32) return 1u;
        if (bpp == 16 && field(kBusSize) == 0) return 1u;
        return 2u;
    }

    void writeBit(unsigned cell, bool bit) {
        if (cell / 4u >= bits_.size()) return;
        const bool was = bits_[cell / 4u];
        bits_[cell / 4u] = bit;
        if (cell == kFields[kEnable].offset && bit != was) {
            if (bit) startCasio(); else stopCasio();
        } else if (cell == kFields[kVblClr].offset && !bit) {
            if (vblFlag_) { vblFlag_ = false; changed_(); }
        } else if (cell == kFields[kVblEnb].offset && bit != was) {
            changed_();
        }
    }

    bool readBit(unsigned cell) const {
        if (cell == kFields[kVblInt].offset) return vblFlag_;
        if (cell == kFields[kVdcInt].offset) return false;  // no video-in decoder
        if (cell >= kFields[kReadSense].offset && cell < kFields[kReadSense].offset + 12u)
            return (senseLevels() >> ((cell - kFields[kReadSense].offset) / 4u)) & 1u;
        if (cell >= kFields[kCurLine].offset && cell < kFields[kCurLine].offset + 48u)
            return (currentHalfLine() >> ((cell - kFields[kCurLine].offset) / 4u)) & 1u;
        return cell / 4u < bits_.size() && bits_[cell / 4u];
    }

    // sense lines a, b, c from ReadSense bits 2-0
    uint8_t senseLevels() const {
        uint8_t released = 7;
        if (field(kSense2)) released = uint8_t(released & ~4u);
        if (field(kSense1)) released = uint8_t(released & ~2u);
        if (!field(kSense0)) released = uint8_t(released & ~1u);
        return monitor_.levels(released);
    }

    double halfLineSeconds() const {
        const double hz = dotClock_();
        if (hz <= 0) return 0;
        return double(field(kHPix) + 2u) * unitDots() / 2.0 / hz;
    }
    unsigned currentHalfLine() const {
        if (!running_) return 0;
        const double half = halfLineSeconds();
        const unsigned total = field(kVhLine);
        if (half <= 0 || total == 0) return 0;
        const double seconds = double(machine_.scheduler().now() - epoch_) /
                               double(machine_.clock().masterRate());
        return unsigned(uint64_t(seconds / half) % total);
    }

    void startCasio() {
        stopCasio();
        running_ = true;
        epoch_ = machine_.scheduler().now();
        const double half = halfLineSeconds();
        if (half <= 0 || field(kVhLine) == 0) {
            if (!reportedNoClock_) {
                reportedNoClock_ = true;
                Log::info("video", "Casio enabled with no dot clock: no frames");
            }
            return;
        }
        scheduleVbl(field(kVfp));
    }
    void stopCasio() {
        running_ = false;
        if (vblEvent_) machine_.scheduler().cancel(vblEvent_);
        vblEvent_ = 0;
    }
    void scheduleVbl(uint64_t halfLines) {
        const double rate = double(machine_.clock().masterRate());
        const Tick at = epoch_ + Tick(double(halfLines) * halfLineSeconds() * rate);
        const Tick now = machine_.scheduler().now();
        vblEvent_ = machine_.scheduler().scheduleAfter(at > now ? at - now : 0, [this, halfLines] {
            vblEvent_ = 0;
            if (!running_) return;
            ++frames_;
            if (field(kVblClr) && !vblFlag_) { vblFlag_ = true; changed_(); }
            scheduleVbl(halfLines + field(kVhLine));
        }, "Civic VBL");
    }

    std::string name_;
    Machine& machine_;
    Sebastian& sebastian_;
    DotClock dotClock_;
    Changed changed_;
    Monitor monitor_ = kMonitor13InchRgb;
    std::array<bool, kBlockBytes / 4> bits_{};
    bool vblFlag_ = false;
    bool running_ = false;
    bool reportedNoClock_ = false;
    unsigned long long frames_ = 0;  // pictures finished, for the host's pacing
    Tick epoch_ = 0;
    Scheduler::Handle vblEvent_ = 0;
};

// indexed pixel v of d bits: entry (256 >> d) - 1 + v x (256 >> d)
inline std::vector<uint32_t> Civic::frame(const uint8_t* vram, size_t vramBytes) const {
    const unsigned w = width(), h = height();
    const unsigned bpp = sebastian_.bitsPerPixel();
    std::vector<uint32_t> out;
    if (w == 0 || h == 0 || bpp == 0) return out;
    out.resize(size_t(w) * h, 0xFF000000u);
    const size_t rowBytes = size_t(field(kRowWords)) * kRowUnit;
    const size_t base = size_t(field(kBaseAddr) & 0xFFu) * kBaseUnit;
    auto shown = [&](uint32_t rgb) { return monitor_.shown(rgb) | 0xFF000000u; };
    auto channel = [&](unsigned index, unsigned shift) { return (sebastian_.colour(index) >> shift) & 0xFFu; };
    for (unsigned y = 0; y < h; ++y) {
        const size_t row = base + y * rowBytes;
        for (unsigned x = 0; x < w; ++x) {
            uint32_t rgb = 0;
            if (bpp <= 8) {
                const size_t bit = size_t(x) * bpp;
                const size_t at = row + bit / 8u;
                if (at >= vramBytes) continue;
                const unsigned v = (vram[at] >> (8u - bpp - bit % 8u)) & ((1u << bpp) - 1u);
                const unsigned skip = 256u >> bpp;
                rgb = sebastian_.colour(skip - 1u + v * skip);
            } else if (bpp == 16) {
                const size_t at = row + size_t(x) * 2u;
                if (at + 1 >= vramBytes) continue;
                const unsigned p = unsigned(vram[at]) << 8 | vram[at + 1];
                rgb = channel((p >> 10) & 0x1Fu, 16) << 16 | channel((p >> 5) & 0x1Fu, 8) << 8 |
                      channel(p & 0x1Fu, 0);
            } else {
                const size_t at = row + size_t(x) * 4u;
                if (at + 3 >= vramBytes) continue;
                rgb = channel(vram[at + 1], 16) << 16 | channel(vram[at + 2], 8) << 8 |
                      channel(vram[at + 3], 0);
            }
            out[size_t(y) * w + x] = shown(rgb);
        }
    }
    return out;
}

}  // namespace happymac
