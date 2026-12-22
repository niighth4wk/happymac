// display_card.hpp - the happymac display card (experimental)
// references: Designing Cards and Drivers for the Macintosh Family 3rd ed. ch. 7-9; Inside Macintosh Vol V "The Slot Manager"

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "happymac/devices/expansion/display_card_code.hpp"
#include "happymac/devices/expansion/nubus_card.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

// a nubus video card that never existed (experimental)
// its registers, timing and code are ours (display_card.s)
// declaration rom and driver follow DCD 3e ch. 8-9
// sResource $80: 24-bit, the first 960 KB, no sRsrcFlags
// sResource $81: 32-bit, frame at $100000, every depth
// PrimaryInit keeps the list for the current mode
// map: $000000 window, $0F0000 registers, $100000 frame
// the rom at the top of the first and last megabyte
class HappyMacDisplayCard : public NuBusCard {
public:
    // registers from kRegisterBase, as display_card.s
    static constexpr uint32_t kRegisterBase = 0x0F0000;
    static constexpr uint32_t kWidthRegister = 0x00;        ///< pixels across (read)
    static constexpr uint32_t kHeightRegister = 0x04;       ///< lines (read)
    static constexpr uint32_t kDepthRegister = 0x08;        ///< depth code 0-5
    static constexpr uint32_t kRowBytesRegister = 0x0C;     ///< at the current depth (read)
    static constexpr uint32_t kClutIndexRegister = 0x10;
    static constexpr uint32_t kClutDataRegister = 0x14;     ///< $00RRGGBB, steps the index
    static constexpr uint32_t kVblEnableRegister = 0x18;    ///< bit 0
    static constexpr uint32_t kVblStatusRegister = 0x1C;    ///< bit 0 pending; a write clears
    static constexpr uint32_t kMaxDepthRegister = 0x20;     ///< deepest code that fits (read)
    static constexpr uint32_t kGrayRegister = 0x24;         ///< the driver's own flag
    static constexpr uint32_t kDefaultModeRegister = 0x28;  ///< the driver's own value
    static constexpr uint32_t kRegisterSpan = 0x2C;

    static constexpr uint32_t kFrameBase = 0x100000;
    // the 24-bit window, below the registers
    static constexpr uint32_t k24BitWindowBytes = kRegisterBase;
    // the 24-bit list first
    static constexpr uint8_t kVideo24SRsrc = 0x80;
    static constexpr uint8_t kVideo32SRsrc = 0x81;
    // frame clear of the last megabyte (the rom)
    static constexpr uint32_t kMaxFrameBytes = 0xE00000;
    // rowBytes below $4000, even (IM V)
    static constexpr uint32_t kMaxRowBytes = 0x3FFE;
    static constexpr unsigned kDepths = 6;
    static constexpr unsigned kBitsPerPixel[kDepths] = {1, 2, 4, 8, 16, 32};
    static constexpr unsigned kFirstDirectDepth = 4;
    static constexpr unsigned kFirstMode = 0x80;
    // sizes the settings offer
    static constexpr unsigned kMinSide = 64;
    static constexpr unsigned kMaxSide = 4096;

    // board id and DrHW: unassigned, "MH"
    static constexpr uint16_t kBoardId = 0x4D48;
    static constexpr uint16_t kDrHw = 0x4D48;
    // the card's own frame rate
    static constexpr unsigned kFramesPerSecond = 60;

    HappyMacDisplayCard(std::string name, unsigned slot, unsigned width, unsigned height)
        : NuBusCard(std::move(name), slot, buildDeclarationRom(width, height)),
          width_(clampSide(width)), height_(clampSide(height)) {
        maxDepth_ = deepestDepth(width_, height_);
        frame_.assign(videoRamBytes(width_, height_), 0);
        resetClut();
    }

    unsigned width() const { return width_; }
    unsigned height() const { return height_; }
    unsigned depthCode() const { return depth_; }
    uint32_t clutEntry(unsigned i) const { return clut_[i & 0xFFu]; }
    unsigned maxDepthCode() const { return maxDepth_; }
    unsigned bitsPerPixel() const { return kBitsPerPixel[depth_]; }
    uint32_t rowBytes() const { return rowBytesAt(width_, depth_); }
    const uint8_t* frameBuffer() const { return frame_.data(); }
    size_t frameBufferBytes() const { return frame_.size(); }

    static unsigned clampSide(unsigned v) { return std::clamp(v, kMinSide, kMaxSide); }
    // row bytes in whole longs
    static uint32_t rowBytesAt(unsigned width, unsigned d) {
        return uint32_t((uint64_t(width) * kBitsPerPixel[d] + 31u) / 32u * 4u);
    }
    static size_t frameBytes(unsigned width, unsigned height, unsigned d) {
        return size_t(rowBytesAt(width, d)) * height;
    }
    // vram in whole megabytes past the frame
    // quickdraw reads a long past the last pixel
    static size_t videoRamBytes(unsigned width, unsigned height) {
        constexpr size_t kMegabyte = 0x100000;
        return (frameBytes(width, height, deepestDepth(width, height)) / kMegabyte + 1) * kMegabyte;
    }
    // deepest depth that fits kMaxRowBytes and kMaxFrameBytes
    static unsigned deepestDepth(unsigned width, unsigned height) {
        constexpr size_t kMegabyte = 0x100000;
        unsigned best = 0;
        for (unsigned d = 0; d < kDepths; ++d)
            if (rowBytesAt(width, d) <= kMaxRowBytes &&
                (frameBytes(width, height, d) / kMegabyte + 1) * kMegabyte <= kMaxFrameBytes)
                best = d;
        return best;
    }
    // deepest depth for the 24-bit window, or -1
    static int deepest24BitDepth(unsigned width, unsigned height) {
        int best = -1;
        for (unsigned d = 0; d <= deepestDepth(width, height); ++d)
            if (frameBytes(width, height, d) <= k24BitWindowBytes) best = int(d);
        return best;
    }

    void attachClock(Machine& machine) { machine_ = &machine; }
    // /NMRQ, active low
    void attachInterrupt(Signal& line) {
        interruptLine_ = &line;
        interruptDriver_ = line.addDriver();
        driveInterrupt();
    }
    // timing runs from power-on
    void start() {
        if (machine_ == nullptr) return;
        scheduleFrame();
    }
    using Device::reset;  // the base reset(bool) stays visible
    // /RESET: one bit, interrupt off; memory kept
    void reset() {
        depth_ = 0;
        clutIndex_ = 0;
        vblEnable_ = false;
        vblPending_ = false;
        gray_ = 0;
        defaultMode_ = 0;
        resetClut();
        driveInterrupt();
    }

    // frames since power-on
    unsigned long long frameCount() const {
        const Tick period = ticksPerFrame();
        return period == 0 ? 0 : static_cast<unsigned long long>(machine_->scheduler().now() / period);
    }

    // the picture as 0xFFRRGGBB; no gamma stage
    const uint32_t* resolvedFrame() {
        shown_.resize(size_t(width_) * height_);
        const unsigned bits = bitsPerPixel();
        const uint32_t stride = rowBytes();
        for (unsigned y = 0; y < height_; ++y) {
            const uint8_t* line = frame_.data() + size_t(y) * stride;
            uint32_t* out = shown_.data() + size_t(y) * width_;
            for (unsigned x = 0; x < width_; ++x) {
                uint32_t rgb;
                if (bits == 32) {
                    const uint8_t* p = line + size_t(x) * 4;
                    rgb = uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
                } else if (bits == 16) {
                    const uint8_t* p = line + size_t(x) * 2;
                    const unsigned v = unsigned(p[0]) << 8 | p[1];
                    auto widen = [](unsigned c) { return (c << 3) | (c >> 2); };
                    rgb = widen(v >> 10 & 31u) << 16 | widen(v >> 5 & 31u) << 8 | widen(v & 31u);
                } else {
                    const size_t bit = size_t(x) * bits;
                    const unsigned byte = line[bit / 8];
                    const unsigned index = (byte >> (8 - bits - bit % 8)) & ((1u << bits) - 1u);
                    rgb = clut_[index];
                }
                out[x] = 0xFF000000u | rgb;
            }
        }
        return shown_.data();
    }

    void access(BusCycle& c, Address slotOffset) override {
        uint32_t offset = slotOffset & 0x00FFFFFFu;
        if (offset >= kFrameBase && offset - kFrameBase < frame_.size()) {
            serveFrame(c, offset - kFrameBase);
            return;
        }
        // minor slot space again at megabyte s (DCD 3e ch. 7)
        if ((offset >> 20) == slot()) offset &= 0x000FFFFFu;
        if (offset < k24BitWindowBytes) {   // the same memory, for 24-bit mode
            serveFrame(c, offset);
            return;
        }
        if (offset >= kRegisterBase && offset < kRegisterBase + kRegisterSpan) {
            serveRegister(c, offset - kRegisterBase);
            return;
        }
        // the rom at the top of the first and last megabyte
        const uint32_t megabyte = offset >> 20;
        if (megabyte == 0 || megabyte == 0xF) {
            NuBusCard::access(c, offset);
            return;
        }
        c.termination = Termination::Berr;
    }

    // the declaration rom for this size (DCD 3e ch. 8)
    static std::vector<uint8_t> buildDeclarationRom(unsigned width, unsigned height) {
        width = clampSide(width);
        height = clampSide(height);
        const unsigned maxDepth = deepestDepth(width, height);
        RomBuilder r;

        // --- blocks the lists point at ---
        const size_t boardType = r.here();
        r.word(0x0001); r.word(0x0000); r.word(0x0000); r.word(0x0000);   // catBoard
        const size_t boardName = r.cString("HappyMac Display Card (experimental)");
        const size_t primaryInit = r.execBlock(kDisplayCardCode_pinit_start, kDisplayCardCode_pinit_end);
        const size_t secondaryInit = r.execBlock(kDisplayCardCode_sinit_start, kDisplayCardCode_sinit_end);
        // catDisplay, typVideo, drSwApple
        const size_t videoType = r.here();
        r.word(0x0003); r.word(0x0001); r.word(0x0001); r.word(kDrHw);
        const size_t videoName = r.cString("Display_Video_HappyMac");
        const size_t driver = r.here();
        r.longWord(uint32_t(4 + kDisplayCardCode_drvr_end - kDisplayCardCode_drvr_start));
        r.bytes(kDisplayCardCode_drvr_start, kDisplayCardCode_drvr_end);
        r.align();
        const size_t driverDirectory = r.here();
        r.entry(0x02, driver);       // sMacOS68020
        r.end();
        const size_t minorBase = r.here();
        r.longWord(kFrameBase);
        const size_t minorLength = r.here();
        r.longWord(uint32_t(videoRamBytes(width, height)));
        const int maxDepth24 = deepest24BitDepth(width, height);
        const size_t minorBase24 = r.here();
        r.longWord(0);
        const size_t minorLength24 = r.here();
        r.longWord(k24BitWindowBytes);
        std::vector<size_t> modes;
        for (unsigned d = 0; d <= maxDepth; ++d) {
            const size_t params = r.here();
            r.longWord(46);                          // the block's own length
            r.longWord(0);                           // vpBaseOffset
            r.word(uint16_t(rowBytesAt(width, d)));  // vpRowBytes
            r.word(0); r.word(0);                    // vpBounds top, left
            r.word(uint16_t(height)); r.word(uint16_t(width));
            r.word(0);                               // vpVersion
            r.word(0);                               // vpPackType
            r.longWord(0);                           // vpPackSize
            r.longWord(0x00480000);                  // vpHRes, 72 dpi
            r.longWord(0x00480000);                  // vpVRes
            const bool direct = d >= kFirstDirectDepth;
            r.word(direct ? 16 : 0);                 // vpPixelType: RGBDirect or chunky
            r.word(uint16_t(kBitsPerPixel[d]));      // vpPixelSize
            r.word(direct ? 3 : 1);                  // vpCmpCount
            r.word(uint16_t(direct ? (d == 4 ? 5 : 8) : kBitsPerPixel[d]));   // vpCmpSize
            r.longWord(0);                           // vpPlaneBytes
            const size_t list = r.here();
            r.entry(0x01, params);                   // mVidParams
            r.inlineWord(0x03, 1);                   // mPageCnt
            r.inlineWord(0x04, direct ? 2 : 0);      // mDevType: directType or clutType
            r.end();
            modes.push_back(list);
        }

        // --- the sresources ---
        const size_t board = r.here();
        r.entry(0x01, boardType);         // sRsrcType
        r.entry(0x02, boardName);         // sRsrcName
        r.inlineWord(0x20, kBoardId);     // BoardId
        r.entry(0x22, primaryInit);       // PrimaryInit
        r.entry(0x26, secondaryInit);     // SecondaryInit
        r.end();
        const size_t video = r.here();
        r.entry(0x01, videoType);
        r.entry(0x02, videoName);
        r.entry(0x04, driverDirectory);   // sRsrcDrvrDir
        r.inlineWord(0x07, 0x0006);       // sRsrcFlags: fOpenAtStart | f32BitMode
        r.inlineWord(0x08, 1);            // sRsrcHWDevId
        r.entry(0x0A, minorBase);         // MinorBaseOS
        r.entry(0x0B, minorLength);       // MinorLength
        for (unsigned d = 0; d <= maxDepth; ++d) r.entry(uint8_t(kFirstMode + d), modes[d]);
        r.end();
        // the 24-bit list shares the mVidParams
        size_t video24 = 0;
        if (maxDepth24 >= 0) {
            video24 = r.here();
            r.entry(0x01, videoType);
            r.entry(0x02, videoName);
            r.entry(0x04, driverDirectory);
            // no sRsrcFlags: a 24-bit base on every rom
            r.inlineWord(0x08, 1);
            r.entry(0x0A, minorBase24);
            r.entry(0x0B, minorLength24);
            for (int d = 0; d <= maxDepth24; ++d) r.entry(uint8_t(kFirstMode + d), modes[size_t(d)]);
            r.end();
        }
        const size_t directory = r.here();
        r.entry(0x01, board);
        if (maxDepth24 >= 0) r.entry(kVideo24SRsrc, video24);
        r.entry(kVideo32SRsrc, video);
        r.end();
        return r.finish(directory);
    }

private:
    // builds from the lowest byte up
    struct RomBuilder {
        std::vector<uint8_t> rom;
        size_t here() const { return rom.size(); }
        void byte(uint8_t v) { rom.push_back(v); }
        void word(uint16_t v) { byte(uint8_t(v >> 8)); byte(uint8_t(v)); }
        void longWord(uint32_t v) { word(uint16_t(v >> 16)); word(uint16_t(v)); }
        void bytes(size_t from, size_t to) {
            rom.insert(rom.end(), kDisplayCardCode + from, kDisplayCardCode + to);
        }
        void align() { while (rom.size() & 1u) byte(0); }
        size_t cString(const char* s) {
            const size_t at = here();
            while (*s) byte(uint8_t(*s++));
            byte(0);
            align();
            return at;
        }
        // an SExecBlock: size, rev 2, cpu 2, offset, code
        size_t execBlock(size_t from, size_t to) {
            const size_t at = here();
            longWord(uint32_t(12 + (to - from)));
            byte(2);
            byte(2);
            word(0);
            longWord(4);
            bytes(from, to);
            align();
            return at;
        }
        // an entry: id and a 24-bit offset
        void entry(uint8_t id, size_t target) {
            const int32_t offset = int32_t(target) - int32_t(here());
            byte(id);
            byte(uint8_t(offset >> 16));
            byte(uint8_t(offset >> 8));
            byte(uint8_t(offset));
        }
        // an entry holding a word
        void inlineWord(uint8_t id, uint16_t v) { byte(id); byte(0); word(v); }
        void end() { longWord(0xFF000000u); }

        // pad, format block, then the crc
        std::vector<uint8_t> finish(size_t directory) {
            while ((rom.size() + 20) % 4) byte(0);
            const size_t length = rom.size() + 20;
            const size_t field = here();
            const int32_t toDirectory = int32_t(directory) - int32_t(field);
            longWord(uint32_t(toDirectory) & 0x00FFFFFFu);   // DirectoryOffset
            longWord(uint32_t(length));                      // Length
            const size_t crcAt = here();
            longWord(0);                                     // CRC, below
            byte(1);                                         // RevisionLevel
            byte(1);                                         // Format: appleFormat
            longWord(0x5A932BC7u);                           // TestPattern
            byte(0);                                         // Reserved
            byte(0x0F);                                      // ByteLanes: all four
            uint32_t sum = 0;
            for (size_t i = 0; i < rom.size(); ++i) {
                sum = (sum << 1) | (sum >> 31);
                if (i >= crcAt && i < crcAt + 4) continue;
                sum += rom[i];
            }
            rom[crcAt] = uint8_t(sum >> 24);
            rom[crcAt + 1] = uint8_t(sum >> 16);
            rom[crcAt + 2] = uint8_t(sum >> 8);
            rom[crcAt + 3] = uint8_t(sum);
            return rom;
        }
    };

    Tick ticksPerFrame() const {
        if (machine_ == nullptr) return 0;
        return machine_->clock().masterRate() / kFramesPerSecond;
    }
    void scheduleFrame() {
        const Tick period = ticksPerFrame();
        if (period == 0) return;
        machine_->scheduler().scheduleAfter(period, [this] {
            vblPending_ = true;
            driveInterrupt();
            scheduleFrame();
        }, "HappyMac Display Card VBL");
    }
    void driveInterrupt() {
        if (interruptLine_ != nullptr)
            interruptLine_->drive(interruptDriver_, !(vblPending_ && vblEnable_));
    }
    // power-on: index 0 white, the rest black, so the 1-bit screen
    // drawn before the driver sets a table is black on white
    void resetClut() {
        clut_[0] = 0xFFFFFFu;
        for (unsigned i = 1; i < 256; ++i) clut_[i] = 0;
    }

    void serveFrame(BusCycle& c, uint32_t at) {
        if (c.kind == AccessKind::Read) {
            BusData v = 0;
            for (unsigned i = 0; i < c.size; ++i)
                v = (v << 8) | (at + i < frame_.size() ? frame_[at + i] : 0u);
            c.completeRead(v);
        } else {
            for (unsigned i = 0; i < c.size; ++i)
                if (at + i < frame_.size())
                    frame_[at + i] = uint8_t(c.data >> ((c.size - 1 - i) * 8));
            c.completeWrite();
        }
    }

    uint32_t readRegister(uint32_t reg) {
        switch (reg) {
        case kWidthRegister: return width_;
        case kHeightRegister: return height_;
        case kDepthRegister: return depth_;
        case kRowBytesRegister: return rowBytes();
        case kClutIndexRegister: return clutIndex_;
        case kClutDataRegister: {
            const uint32_t v = clut_[clutIndex_];
            clutIndex_ = (clutIndex_ + 1) & 0xFFu;
            return v;
        }
        case kVblEnableRegister: return vblEnable_ ? 1u : 0u;
        case kVblStatusRegister: return vblPending_ ? 1u : 0u;
        case kMaxDepthRegister: return maxDepth_;
        case kGrayRegister: return gray_;
        case kDefaultModeRegister: return defaultMode_;
        default: return 0;
        }
    }
    void writeRegister(uint32_t reg, uint32_t v) {
        switch (reg) {
        case kDepthRegister: depth_ = std::min<unsigned>(v, maxDepth_); break;
        case kClutIndexRegister: clutIndex_ = v & 0xFFu; break;
        case kClutDataRegister:
            clut_[clutIndex_] = v & 0xFFFFFFu;
            clutIndex_ = (clutIndex_ + 1) & 0xFFu;
            break;
        case kVblEnableRegister: vblEnable_ = (v & 1u) != 0; driveInterrupt(); break;
        case kVblStatusRegister: vblPending_ = false; driveInterrupt(); break;
        case kGrayRegister: gray_ = v; break;
        case kDefaultModeRegister: defaultMode_ = v; break;
        default: break;      // the read-only ones
        }
    }
    // registers are longs; a part access merges
    void serveRegister(BusCycle& c, uint32_t at) {
        const uint32_t reg = at & ~3u;
        const unsigned shift = (4u - (at & 3u) - c.size) * 8u;
        const uint32_t mask = c.size >= 4 ? 0xFFFFFFFFu : ((1u << (c.size * 8u)) - 1u) << shift;
        if (c.kind == AccessKind::Read) {
            c.completeRead((readRegister(reg) & mask) >> shift);
        } else {
            uint32_t merged = (reg == kClutDataRegister) ? clut_[clutIndex_] : readRegister(reg);
            merged = (merged & ~mask) | ((uint32_t(c.data) << shift) & mask);
            writeRegister(reg, merged);
            c.completeWrite();
        }
    }

    unsigned width_;
    unsigned height_;
    unsigned maxDepth_ = 0;
    unsigned depth_ = 0;
    unsigned clutIndex_ = 0;
    bool vblEnable_ = false;
    bool vblPending_ = false;
    uint32_t gray_ = 0;
    uint32_t defaultMode_ = 0;
    std::array<uint32_t, 256> clut_{};
    std::vector<uint8_t> frame_;
    std::vector<uint32_t> shown_;
    Machine* machine_ = nullptr;
    Signal* interruptLine_ = nullptr;
    int interruptDriver_ = 0;
};

}  // namespace happymac
