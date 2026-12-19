// sonora.hpp - sonora, the lc iii's integrated controller
// references: Macintosh LC III Developer Note; Macintosh LC III ROM

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "happymac/core/device.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/devices/controllers/v8.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// sonora: via1, the v8's pseudo-via2, asc-like registers
// A4-A0 decoded (registers $04, $05 written)
class Sonora : public V8 {
public:
    explicit Sonora(std::string name) : V8(std::move(name)) {
        decodeA4ToA0();
        latchVideoInterrupt();
    }

    // $04: vram geometry, derived from PrimaryInit
    // bit 2 soldered large parts; bits 1-0 the simm's
    static constexpr Address kRegVramGeometry = 0x04;
    static constexpr uint8_t kSolderedLargeParts = 1u << 2;
    static constexpr uint8_t kSimmPartsMask = 0x03;
    static constexpr uint8_t kSimmNone = 0, kSimmSmallParts = 1;
    uint8_t vramGeometry() const { return registerValue(kRegVramGeometry); }
};

// video registers at $50F2 8000, derived from the rom
// $00 mode, bit 7 blanks; $01 depth 0-4
// $02 sense: bits 2-0 drive, bits 6-4 read
// rows are packed: width x depth / 8
class SonoraVideo : public Device {
public:
    explicit SonoraVideo(Sonora& sonora) : sonora_(sonora) { releaseSenseLines(); }
    const std::string& name() const override { return name_; }
    // sense lines released at reset
    void reset(bool asserted) override { if (asserted) releaseSenseLines(); }

    static constexpr Address kRegMode = 0x00;
    static constexpr Address kRegDepth = 0x01;
    static constexpr Address kRegSense = 0x02;
    static constexpr uint8_t kBlank = 0x80;
    static constexpr uint8_t kModeMask = 0x1F;
    static constexpr uint8_t kSenseDriveMask = 0x07;
    static constexpr unsigned kSenseShift = 4;

    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    const Monitor& monitor() const { return *monitor_; }

    void access(BusCycle& c, Address address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        const Address reg = address & kRegisterSelect;
        if (c.kind != AccessKind::Write) { c.completeRead(peek(reg)); return; }
        const uint8_t v = uint8_t(c.data);
        regs_[reg] = v;
        if (reg == kRegMode)
            if (const V8::Timing* t = timingFor(v & kModeMask)) sonora_.setTiming(t);
        c.completeWrite();
    }

    uint8_t mode() const { return regs_[kRegMode] & kModeMask; }
    bool blanked() const { return (regs_[kRegMode] & kBlank) != 0; }
    unsigned depthCode() const { return regs_[kRegDepth] & 7u; }
    unsigned bitsPerPixel() const { return depthCode() > 4 ? 1u : 1u << depthCode(); }
    unsigned rowBytes() const { return sonora_.timing().visibleDots * bitsPerPixel() / 8u; }

    // the timing each mode byte selects
    static const V8::Timing* timingFor(uint8_t mode);

private:
    void releaseSenseLines() { regs_[kRegSense] = uint8_t(regs_[kRegSense] | kSenseDriveMask); }
    uint8_t peek(Address reg) const {
        if (reg != kRegSense) return regs_[reg];
        const uint8_t levels = monitor_->levels(uint8_t(regs_[reg] & kSenseDriveMask));
        return uint8_t((levels << kSenseShift) | (regs_[reg] & kSenseDriveMask));
    }
    static constexpr Address kRegisterSelect = 0x1FFF;
    std::string name_ = "Sonora video";
    Sonora& sonora_;
    const Monitor* monitor_ = &kMonitor13InchRgb;
    std::array<uint8_t, kRegisterSelect + 1> regs_{};
};

// mode bytes measured per monitor; timings DN figs 1-3 to 1-9
// 560 x 384 is $0A (704 dots); 640 x 400 is $0D
inline const V8::Timing* SonoraVideo::timingFor(uint8_t mode) {
    static constexpr V8::Timing kPortrait{57'283'200.0, 832, 918, 870, 640};
    static constexpr V8::Timing k12Inch{15'667'200.0, 640, 407, 384, 512};
    static constexpr V8::Timing k12Inch560{17'234'000.0, 704, 407, 384, 560};
    static constexpr V8::Timing k13Inch400{30'240'000.0, 864, 525, 400, 640};
    static constexpr V8::Timing k13Inch{30'240'000.0, 864, 525, 480, 640};
    static constexpr V8::Timing k16Inch{57'283'200.0, 1152, 667, 624, 832};
    static constexpr V8::Timing kVga{25'175'000.0, 800, 525, 480, 640};
    switch (mode) {
    case 0x01: return &kPortrait;
    case 0x02: return &k12Inch;
    case 0x06: return &k13Inch;
    case 0x09: return &k16Inch;
    case 0x0A: return &k12Inch560;
    case 0x0D: return &k13Inch400;
    case 0x0B: return &kVga;
    default: return nullptr;
    }
}

// ram decode: register $01, derived from the rom
// bits 2-0 banks 1-2, 5-3 banks 3-4; 7 for sizing
// odd n: one bank of 2^(n-1) MB; even: two of 2^(n-2)
class SonoraMemory : public Device {
public:
    static constexpr size_t kMegabyte = 1024u * 1024u;
    static constexpr size_t kSolderedBytes = 4u * kMegabyte;
    static constexpr size_t kSizingWindow = 16u * kMegabyte;
    static constexpr uint8_t kSizingField = 7;

    // the simm's ram, `simmBytes` of it
    SonoraMemory(const Sonora& sonora, Device& soldered, Device& simm, size_t simmBytes)
        : sonora_(sonora), soldered_(soldered), simm_(simm), simmBytes_(simmBytes) {}
    const std::string& name() const override { return name_; }
    bool isMemory() const override { return true; }  // Device::isMemory

    // 2, 8 and 32 MB simms have two banks
    static unsigned simmBanks(size_t bytes) {
        return bytes == 2u * kMegabyte || bytes == 8u * kMegabyte || bytes == 32u * kMegabyte
                   ? 2u : 1u;
    }

    void access(BusCycle& c, Address address) override {
        const uint8_t config = sonora_.registerValue(V8::kRamConfig);
        const size_t solderedWindow =
            (config & 7u) == kSizingField ? kSizingWindow : kSolderedBytes;
        if (address < solderedWindow) {
            soldered_.access(c, address % kSolderedBytes);
            return;
        }
        size_t base = solderedWindow;
        for (unsigned pair = 0; pair < 2; ++pair) {
            const uint8_t field = uint8_t((config >> (3u * pair)) & 7u);
            if (field == 0) continue;
            const unsigned banks = field == kSizingField ? 2u : (field & 1u) ? 1u : 2u;
            const size_t window = field == kSizingField
                                      ? kSizingWindow
                                      : (kMegabyte << ((field & 1u) ? field - 1u : field - 2u));
            for (unsigned bank = 0; bank < banks; ++bank, base += window) {
                if (address < base || address >= base + window) continue;
                const unsigned fitted = 2u * pair + bank;      // banks 1-4, here 0-3
                const unsigned simmBanks = simmBytes_ ? SonoraMemory::simmBanks(simmBytes_) : 0u;
                if (fitted >= simmBanks) { c.termination = Termination::Dtack; return; }
                const size_t bankBytes = simmBytes_ / simmBanks;
                simm_.access(c, Address(fitted * bankBytes + (address - base) % bankBytes));
                return;
            }
        }
        c.termination = Termination::Dtack;   // nothing answers
    }

private:
    std::string name_ = "RAM (Sonora)";
    const Sonora& sonora_;
    Device& soldered_;
    Device& simm_;
    size_t simmBytes_;
};

// the vram window: soldered, then the simm
// smaller soldered parts: simm at $4 0000
class SonoraVram : public Device {
public:
    static constexpr Address kSoldered = 512u * 1024u;
    static constexpr Address kSolderedSmall = 256u * 1024u;
    static constexpr Address kSimm = 256u * 1024u;
    static constexpr Address kRowSmall = 0x200;
    SonoraVram(const Sonora& sonora, Ram& vram, Address solderedBytes = kSoldered)
        : sonora_(sonora), vram_(vram), soldered_(solderedBytes) {}
    const std::string& name() const override { return name_; }
    bool isMemory() const override { return true; }  // Device::isMemory
    void access(BusCycle& c, Address address) override {
        const uint8_t geometry = sonora_.vramGeometry();
        if (soldered_ == kSolderedSmall && !(geometry & Sonora::kSolderedLargeParts)) {
            if (address < kSolderedSmall) { vram_.access(c, address); return; }
            simmAccess(c, address - kSolderedSmall, geometry);
            return;
        }
        if (address < kSoldered && soldered_ == kSolderedSmall) {
            vram_.access(c, (address / (2u * kRowSmall)) * kRowSmall + address % kRowSmall);
            return;
        }
        if (address < kSoldered) {
            // smaller parts as larger: column bit 8 undriven
            const Address a = (geometry & Sonora::kSolderedLargeParts)
                                  ? address
                                  : ((address / kRowSmall) * 2u * kRowSmall) % kSoldered +
                                        address % kRowSmall;
            vram_.access(c, a);
            return;
        }
        simmAccess(c, address - kSoldered, geometry);
    }

private:
    void simmAccess(BusCycle& c, Address simm, uint8_t geometry) {
        const uint8_t parts = geometry & Sonora::kSimmPartsMask;
        if (simm >= kSimm || vram_.size() <= soldered_ || parts == Sonora::kSimmNone) {
            c.termination = Termination::Dtack;   // nothing answers
            return;
        }
        const Address a = parts == Sonora::kSimmSmallParts
                              ? simm
                              : (simm / (2u * kRowSmall)) * kRowSmall + simm % kRowSmall;
        vram_.access(c, soldered_ + a % kSimm);
    }

    std::string name_ = "VRAM (Sonora)";
    const Sonora& sonora_;
    Ram& vram_;
    Address soldered_;
};

}  // namespace happymac
