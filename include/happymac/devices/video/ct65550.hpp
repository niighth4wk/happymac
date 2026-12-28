// ct65550.hpp - chips and technologies' 65550, a pci panel and crt controller with a blitter
// references: Chips 65550 Data Sheet rev 1.5 ("DS"), and of the 65554; Apple's chips65550 FCode and driver in the PowerBook 3400 rom

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/scheduler.hpp"
#include "happymac/devices/expansion/pci.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

class Ct65550 : public PciTarget {
public:
    static constexpr uint32_t kIdentity = 0x00E0102C, k65554 = 0x00E4102C, kClass = 0x03000000;  // DS ch. 11
    // a 3400's boot log; a powerbook g3's device tree
    static constexpr uint8_t kRevision = 0x45, k65554Revision = 0xC2;
    static constexpr unsigned kCommandStatus = 0x04, kMemoryBase = 0x10;
    static constexpr uint32_t kIoEnable = 1u << 0, kMemoryEnable = 1u << 1;
    // --- the 16 MB aperture: a little-endian half, then the same swapped (DS 3-6) ---
    static constexpr uint32_t kApertureBytes = 16u << 20, kBigEndian = 8u << 20;
    static constexpr uint32_t kFrameBytes = 2u << 20, k65554FrameBytes = 4u << 20;  // 65554 DS 3.3
    static constexpr uint32_t kBlitRegisters = 4u << 20, kBlitPort = kBlitRegisters + 0x10000;
    static constexpr uint32_t kBlitPortBytes = 0x10000;
    // the vga ports in memory, a long for each pair (the FCode's and driver's; DS calls it reserved)
    static constexpr uint32_t kPorts = kBlitRegisters + 0x760, kPortsEnd = kBlitRegisters + 0x7C0;
    static constexpr double kReferenceHz = 14'318'180.0;  // DS app. A

    // --- the blitter's registers (DS ch. 12) ---
    enum Blit : unsigned { kOffsets, kBackColour, kFrontColour, kMonoControl, kControl, kPattern, kSource,
                           kDestination, kSize, kSourceBack, kSourceFront, kBlitCount };

    Ct65550(std::string name, size_t vramBytes, uint32_t identity = kIdentity);
    const std::string& pciName() const override { return name_; }
    bool pciAccess(PciCycle& cycle) override;

    void attachClock(Machine& machine);
    // the general purpose pins' levels where the chip does not drive them
    void setPins(std::function<uint8_t(uint8_t driven, uint8_t drives)> f) { pins_ = std::move(f); }
    // the configuration resistors: XR70 and XR71 (DS 13-18, 13-20)
    void setStraps(uint8_t first, uint8_t second) { straps_ = {first, second}; }
    void reset();

    size_t vramBytes() const { return vram_.size(); }
    const std::vector<uint8_t>& vram() const { return vram_; }
    uint8_t extension(unsigned i) const { return xr_[i & 0xFF]; }
    uint8_t flatPanel(unsigned i) const { return fr_[i & 0xFF]; }
    uint8_t readPort(unsigned port);
    void writePort(unsigned port, uint8_t v);
    uint32_t blitRegister(unsigned i) const { return blit_[i]; }

    // --- the picture ---
    bool panelDrives() const { return fr_[0x01] & 2; }
    // CR70 bit 7: a field shows every other line, and the total, blanking and sync count a field's
    // (apple's driver gives pal a display end of 479, but blanking at 239 and sync at 269)
    bool interlaced() const { return !panelDrives() && cr_[0x70] & 0x80; }
    unsigned imageWidth() const { return (cr_[0x01] + 1) * 8u; }
    unsigned imageHeight() const;
    unsigned width() const;
    unsigned height() const;
    unsigned bitsPerPixel() const;
    unsigned rowBytes() const { return (cr_[0x13] | (extended() ? cr_[0x41] & 15u : 0u) << 8) * 8u; }
    double pixelClockHz() const;
    double frameRate() const { return framePeriod_ > 0 ? double(rate_) / framePeriod_ : 0; }
    unsigned long long frames() const;
    // 0x00RRGGBB; false with no picture to show
    bool screen(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h) const { return picture(rgb, w, h, dark()); }
    // the analog outputs': either engine's timing through the dac (DS XRD0 bit 0)
    bool crtDrives() const { return xr_[0xD0] & 1 && framePeriod_ > 0; }
    bool crtScreen(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h) const {
        return crtDrives() && picture(rgb, w, h, sr_[0x01] & kScreenOff);
    }
    // the vertical sync pin (DS CR10, CR11, CR32 and 3C2h bit 7)
    bool verticalSync() const;
    std::string describe() const;

private:
    static constexpr uint32_t kBusy = 1u << 31;
    static constexpr uint8_t kScreenOff = 1u << 5;  // SR01
    bool extended() const { return xr_[0x09] & 1; }
    bool dark() const;
    bool picture(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h, bool blank) const;
    Tick now() const { return scheduler_ ? scheduler_->now() : 0; }

    // --- the bus ---
    unsigned bigEndianLane() const;
    void memoryCycle(PciCycle& c, uint32_t offset, unsigned swap);
    void blitCycle(PciCycle& c, uint32_t offset, bool swapped);
    uint8_t readData(unsigned port);
    void writeExtension(uint8_t v);
    uint8_t status() const;

    // --- the crtc ---
    void startFrames();
    double line() const;
    uint32_t startAddress() const;

    // --- the palette ---
    unsigned charactersPerLoad() const;
    uint8_t serialPixel(const uint8_t* load, unsigned t) const;
    void fetchPalette();
    uint8_t readPalette();
    void writePalette(uint8_t v);
    uint32_t direct(uint32_t r, uint32_t g, uint32_t b) const;
    void drawLine(const uint8_t* row, size_t left, unsigned w, uint32_t* out) const;
    void drawCursor(unsigned number, std::vector<uint32_t>& rgb, unsigned w, unsigned h) const;

    // --- the blitter ---
    bool busy() const { return waiting_ || now() < busyUntil_; }
    void startBlit();
    void hostData(uint32_t v, unsigned bytes);
    void runBlit(const uint8_t* host, size_t hostBytes);
    size_t monoStride() const;
    size_t hostBytesWanted() const;
    uint8_t revision() const { return identity_ == k65554 ? k65554Revision : kRevision; }

    std::string name_;
    const uint32_t identity_;
    std::vector<uint8_t> vram_;
    PciConfiguration configuration_;
    std::function<uint8_t(uint8_t, uint8_t)> pins_;
    std::array<uint8_t, 2> straps_{{0xD2, 0x87}};

    // --- the indexed registers and their index ports ---
    std::array<uint8_t, 256> sr_{}, gr_{}, cr_{}, ar_{}, xr_{}, fr_{}, mr_{};
    uint8_t srIndex_ = 0, grIndex_ = 0, crIndex_ = 0, arIndex_ = 0, xrIndex_ = 0, frIndex_ = 0, mrIndex_ = 0;
    uint8_t misc_ = 0, feature_ = 0;
    bool attributeData_ = false;

    // --- the palette ---
    std::array<uint32_t, 256> palette_{};
    std::array<uint32_t, 8> extraPalette_{};  // cursor 2's four, then cursor 1's
    uint8_t mask_ = 0, dacAddress_ = 0, writing_ = 0, reading_ = 0;
    uint32_t fetched_ = 0;  // the entry a read index prefetched
    bool lastRead_ = false;
    std::array<uint8_t, 3> held_{};

    // --- the blitter ---
    std::array<uint32_t, kBlitCount> blit_{};
    std::vector<uint8_t> host_;
    size_t wanted_ = 0;
    bool waiting_ = false;
    Tick busyUntil_ = 0;

    // --- time ---
    Scheduler* scheduler_ = nullptr;
    double rate_ = 0, framePeriod_ = 0, linePeriod_ = 0;
    Tick frameStart_ = 0;
    unsigned long long framesBefore_ = 0;
    // the start address, and the one that waits for the vertical sync
    uint32_t shownStart_ = 0, nextStart_ = 0;
    Tick startMoves_ = 0;
};

}  // namespace happymac
