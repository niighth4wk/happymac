// mach64.hpp - ati's 88800gx, a pci graphics controller with a drawing engine
// references: ATI mach64 Register Reference Guide RRG-S00700-05 ("RRG"); mach64 Programmer's Guide PRG888GX0-01
//             ("PRG"); RAGE PRO and Derivatives Programmer's Guide ch. 2, 6; Apple's 88800GX card's FCode and driver

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/scheduler.hpp"
#include "happymac/devices/expansion/pci.hpp"
#include "happymac/devices/video/monitor.hpp"
#include "happymac/devices/video/rage_dac.hpp"
#include "happymac/devices/video/rgb514.hpp"
#include "happymac/devices/video/video_input.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

class Mach64 : public PciTarget {
public:
    // --- configuration space ---
    // the 88800GX with its dac beside it, or a 264VT, 3D RAGE II or PRO with dac and clocks on the chip
    enum class Chip : uint8_t { Gx, Vt, RageII, RagePro };
    static constexpr uint32_t kIdentity = 0x47581002;      // 'GX', ati
    static constexpr uint32_t kVtIdentity = 0x56541002;    // 'VT'
    static constexpr uint32_t kRageIdentity = 0x47541002;  // 'GT'
    static constexpr uint32_t kProIdentity = 0x47501002;   // 'GP'
    static constexpr uint32_t kDisplayClass = 0x03000000;
    static constexpr unsigned kCommandStatus = 0x04, kMemoryBase = 0x10, kIoBase = 0x14, kRomBase = 0x30, kInterruptPin = 0x3C;
    static constexpr uint32_t kIoEnable = 1u << 0, kMemoryEnable = 1u << 1, kRomEnable = 1u << 0;
    static constexpr uint32_t kApertureBytes = 16u << 20, kBigEndian = 8u << 20;  // both views
    static constexpr uint32_t kMediumDevsel = 1u << 25;

    // --- registers, by byte offset in the memory-mapped kilobyte (RRG ch. 3) ---
    enum Register : unsigned {
        kHTotalDisp = 0x00, kHSync = 0x04, kVTotalDisp = 0x08, kVSync = 0x0C, kVLine = 0x10, kCrtcOffPitch = 0x14,
        kIntCntl = 0x18, kGenCntl = 0x1C, kOverscanColour = 0x40, kOverscanLr = 0x44, kOverscanTb = 0x48,
        kCursorColour0 = 0x60, kCursorColour1 = 0x64, kCursorOffset = 0x68, kCursorPosition = 0x6C,
        kCursorSize = 0x70, kGpIo = 0x78, kGpIoCntl = 0x7C, kScratch0 = 0x80, kScratch1 = 0x84, kClockCntl = 0x90, kBusCntl = 0xA0,
        kMemCntl = 0xB0, kVgaWritePage = 0xB4, kVgaReadPage = 0xB8, kDacRegs = 0xC0, kDacCntl = 0xC4,
        kGenTestCntl = 0xD0, kConfigCntl = 0xDC, kChipId = 0xE0, kStat0 = 0xE4, kStat1 = 0xE8,
        // --- the drawing engine's, behind the command fifo ---
        kEngine = 0x100,
        kDstOffPitch = 0x100, kDstX = 0x104, kDstY = 0x108, kDstYX = 0x10C, kDstWidth = 0x110, kDstHeight = 0x114,
        kDstHeightWidth = 0x118, kDstXWidth = 0x11C, kBresLength = 0x120, kBresErr = 0x124, kBresInc = 0x128,
        kBresDec = 0x12C, kDstCntl = 0x130, kSrcOffPitch = 0x180, kSrcX = 0x184, kSrcY = 0x188, kSrcYX = 0x18C,
        kSrcWidth1 = 0x190, kSrcHeight1 = 0x194, kSrcHeight1Width1 = 0x198, kSrcXStart = 0x19C, kSrcYStart = 0x1A0,
        kSrcYXStart = 0x1A4, kSrcWidth2 = 0x1A8, kSrcHeight2 = 0x1AC, kSrcHeight2Width2 = 0x1B0, kSrcCntl = 0x1B4,
        kHostData0 = 0x200, kHostDataEnd = 0x240, kHostCntl = 0x240, kPattern0 = 0x280, kPattern1 = 0x284,
        kPatternCntl = 0x288, kScLeft = 0x2A0, kScRight = 0x2A4, kScLeftRight = 0x2A8, kScTop = 0x2AC,
        kScBottom = 0x2B0, kScTopBottom = 0x2B4, kBackColour = 0x2C0, kFrontColour = 0x2C4, kWriteMask = 0x2C8,
        kChainMask = 0x2CC, kPixWidth = 0x2D0, kMix = 0x2D4, kSource = 0x2D8, kCompareColour = 0x300,
        kCompareMask = 0x304, kCompareCntl = 0x308, kFifoStat = 0x310, kContextMask = 0x320, kContextLoad = 0x32C,
        kTrajectory = 0x330, kGuiStat = 0x338,
        // --- the 3d rage's second edge, z, scaler and 3d pipe (RRG-G ch. 4, 6) ---
        kDstYX3d = 0x134, kTrailErr = 0x138, kTrailInc = 0x13C, kTrailDec = 0x140, kLeadLength = 0x144, kZOffPitch = 0x148,
        kZCntl = 0x14C, kAlphaTest = 0x150, kTexture0 = 0x1C0, kScaleWidth = 0x1DC, kScaleHeight = 0x1E0,
        kScalePitch = 0x1EC, kScaleXInc = 0x1F0, kScaleYInc = 0x1F4, kScaleVacc = 0x1F8, kScale3d = 0x1FC,
        kTexelS = 0x340, kSYInc = 0x350, kTexelT = 0x358, kTextureSize = 0x370, kRed = 0x3C0, kGreen = 0x3CC,
        kBlue = 0x3D8, kDepth = 0x3E4, kAlpha = 0x3F0,
    };
    static constexpr unsigned kRegisterBytes = 0x400, kFifoEntries = 16, kGtFifoEntries = 48;
    // the RAGE's second block, a kilobyte below the first: here from $400
    static constexpr unsigned kBlock1 = 0x400;
    static constexpr uint32_t kBlock1Enable = 1u << 27;  // in BUS_CNTL
    static constexpr unsigned kVideoConfig = kBlock1 + 4 * 0x13, kCaptureConfig = kBlock1 + 4 * 0x14,
                              kTrigger = kBlock1 + 4 * 0x15, kMasterTable = kBlock1 + 4 * 0x6F;
    // --- bits ---
    static constexpr uint32_t kSyncsOff = 3u << 2;
    static constexpr uint32_t kDoubleScan = 1u << 0, kInterlace = 1u << 1, kVSyncOff = 1u << 3, kVSyncLow = 1u << 21, kDisplayOff = 1u << 6,
                              kExtendedDisplay = 1u << 24, kCrtcOn = 1u << 25;
    static constexpr uint32_t kVBlank = 1u << 0, kVBlankEnable = 1u << 1, kVBlankInt = 1u << 2,
                              kVLineEnable = 1u << 3, kVLineInt = 1u << 4, kVLineSync = 1u << 5;
    // a captured field stored, the RAGE's: an enable and a request for each (RRG-G 4-26)
    static constexpr uint32_t kEvenFieldEnable = 1u << 16, kEvenFieldInt = 1u << 17, kOddFieldEnable = 1u << 18,
                              kOddFieldInt = 1u << 19;
    static constexpr uint32_t kCursorOn = 1u << 7, kEngineOn = 1u << 8;
    static constexpr uint32_t kFifoError = 1u << 31;
    // SRC_CNTL's sgram cycles, the 3d rage only (RRG-G 4-62)
    static constexpr uint32_t kSgramMode = 3u << 13, kSgramColour = 1u << 13, kSgramBlock = 2u << 13;
    static constexpr unsigned kFifoCountShift = 16;  // GUI_STAT's free entries, the 3d rage only

    struct Fitting {
        std::vector<uint8_t> rom;
        size_t vramBytes = 2u << 20;
        Chip chip = Chip::Gx;
        bool dram = false;  // the 264VT's memory: edo dram for sgram
    };
    using NotBuilt = std::function<void(const std::string&)>;
    // memory as a pci bus master sees it, false when nothing answers
    using Master = std::function<bool(uint32_t address, unsigned bytes, uint8_t* data, bool write)>;

    // what is wired to the RAGE's video port: a decoder's 4:2:2 stream with its clock and syncs
    class VideoPort {
    public:
        virtual ~VideoPort() = default;
        virtual bool sending(bool odd) const = 0;  // this field comes
        virtual bool sixtyHz() const = 0;
        virtual unsigned pixels(bool odd) const = 0;  // of a line's picture
        virtual unsigned lines(bool odd) const = 0;   // of a field's
        virtual void line(bool odd, unsigned number, VideoLine& to) = 0;
    };

    Mach64(std::string name, Fitting fitting);
    const std::string& pciName() const override { return name_; }
    bool pciAccess(PciCycle& cycle) override;

    void onNotBuilt(NotBuilt f);
    void attachClock(Machine& machine);
    void attachMaster(double pciHz, Master master);  // after the clock
    // INTA*, true while asserted
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    void connectMonitor(const Monitor& m) { monitor_ = &m; }
    void attachVideoPort(VideoPort* port);
    unsigned long long fieldsStored() const { return fieldsStored_; }
    const Monitor& monitor() const { return *monitor_; }
    void reset();

    size_t vramBytes() const { return vram_.size(); }
    const std::vector<uint8_t>& vram() const { return vram_; }
    const Rgb514& dac() const { return dac_; }
    const RageDac& rageDac() const { return rageDac_; }
    Chip chip() const { return chip_; }
    // dac, clocks and the second register block on the chip: the 264VT too
    bool rage() const { return chip_ != Chip::Gx; }
    unsigned bitsPerPixel() const;
    double pixelClockHz() const;
    // whether an instrument may read here: the frame buffer, never a register
    bool holdsMemory(uint32_t address) const;

    // --- the picture ---
    unsigned width() const { return ((reg(kHTotalDisp) >> 16 & 0xFF) + 1) * 8; }
    unsigned height() const { return ((reg(kVTotalDisp) >> 16 & 0x7FF) + 1) >> ((reg(kGenCntl) & kDoubleScan) ? 1 : 0); }
    double frameRate() const { return framePeriod_ ? double(rate_) / double(framePeriod_) : 0; }
    unsigned long long frames() const { return frames_; }
    // 0x00RRGGBB; false with no picture to show
    bool screen(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h) const;
    std::string describe() const;

private:
    uint32_t reg(unsigned r) const { return register_[r >> 2]; }
    uint32_t& at(unsigned r) { return register_[r >> 2]; }
    void unbuilt(const std::string& what) const {
        if (notBuilt_) notBuilt_(what);
    }

    // --- the bus ---
    void registerCycle(PciCycle& c, unsigned r);
    uint32_t readRegister(unsigned r, unsigned firstByte, unsigned bytes);
    void writeRegister(unsigned r, uint32_t data, uint32_t lanes);
    void memoryCycle(PciCycle& c, uint32_t offset);
    void writeClock(uint32_t data, uint32_t lanes);
    uint8_t senseLevels() const;
    uint32_t sensePins() const;
    uint32_t sensedDac() const;
    bool loadSeen() const;
    void rageLine(const uint8_t* p, unsigned w, uint32_t* out) const;
    void overlay(std::vector<uint32_t>& rgb, unsigned w, unsigned h) const;
    // --- the video port ---
    bool capturing() const;
    void followFields();
    void beginField(bool odd, double period);
    void keepField(bool odd, bool parity);
    void storeField(bool odd, bool parity);
    uint32_t captureRead(unsigned r) const;
    void captureWritten(unsigned r, uint32_t data, uint32_t lanes);
    bool scalerSecond() const;
    uint32_t romLong(uint32_t offset) const;
    uint32_t registersAt() const;
    size_t usableVram() const;

    // --- crtc ---
    void startFrames();
    void scheduleBlanking(Tick when);
    void startLine();
    bool blanking() const;
    unsigned currentLine() const;
    bool verticalSync() const;
    void updateInterrupt();

    // --- the drawing engine ---
    struct Surface {
        uint32_t base = 0, pitch = 0;  // bytes, pixels
        unsigned bits = 8;
        bool lowFirst = false;
    };
    struct Drawing {
        bool active = false, line = false, trapezoid = false;
        bool xForward = true, yForward = true;
        bool needHost = false;
        int width = 0, height = 0;    // of a rectangle
        int x = 0, y = 0;             // the pixel, from the start
        int startX = 0, startY = 0;
        int atX = 0, atY = 0;         // a line's
        int left = 0;                 // a line's pixels
        int error = 0;
        bool polygonInside = false;
        // --- the blit source's trajectory ---
        int sourceX = 0, sourceY = 0, sourceLeftX = 0, sourceLeftY = 0;
        bool sourceWrappedX = false, sourceWrappedY = false;
        uint64_t sourceLinear = 0;
        uint64_t pixels = 0;
        // --- a trapezoid's trailing edge, and the pixel in its span ---
        int trailX = 0, trailError = 0, spanX = 0;
        bool inSpan = false;
        bool pipe = false;  // the interpolators run
    };
    // --- the scaler and 3d pipe ---
    // a value over the screen: its steps, and for perspective how they change
    struct Interpolator {
        int64_t at = 0, dx = 0, dy = 0, dxx = 0, dyy = 0, dxy = 0;
        void stepX(bool along);
        void stepY();
    };
    struct Pipe {
        enum : unsigned { kR, kG, kB, kZ, kA, kS, kT, kCount };
        std::array<Interpolator, kCount> edge, pixel;
        int64_t across = 0, chromaAcross = 0, down = 0;  // the scaler's accumulators
        int carried[3] = {};                             // the error diffusion's
    };
    struct Texel {
        int a = 255, c[3] = {};
        bool keyed = false;  // the colour compare or the alpha mask hides it
    };
    void engineWrite(unsigned r, uint32_t v);
    void startRectangle();
    void startLineDraw();
    void startTrapezoid();
    bool drawTrapezoid();
    void beginPipe();
    void endPipe();
    void pipeStepX(bool along);
    void pipeNextRow();
    void pipeStartSpan();
    bool pipePixel(int x, int y, uint32_t& v);
    bool depthPasses(int x, int y);
    Texel texelAt(uint32_t base, unsigned pitch, int64_t x, int64_t y) const;
    Texel expanded(unsigned code, uint32_t v) const;
    Texel scaled() const;
    Texel textured(bool& draws, int& alpha) const;
    uint32_t packed(int x, int y, const Texel& t);
    unsigned pixelBits(unsigned code) const;
    void draw();
    bool drawFast();
    void finish();
    void hostWrite(uint32_t v);
    bool nextHost(uint32_t& v);
    uint32_t nextSource();
    void sourceNextRow();
    bool drawPixel(int x, int y);
    void put(int x, int y, uint32_t source, unsigned mix);
    static uint32_t mixed(unsigned mix, uint32_t s, uint32_t d);
    uint32_t fetch(const Surface& s, int64_t x, int64_t y) const;
    void store(const Surface& s, int64_t x, int64_t y, uint32_t v, uint32_t mask);
    Surface destination() const;
    Surface source() const;
    void loadContexts(uint32_t v);
    void charge(uint64_t clocks);
    unsigned fifoFilled() const;
    // the 3d rage's is deeper, 48 entries (RRG-G 4-106); ati's 3d driver waits for them all free
    bool gt() const { return chip_ == Chip::RageII || chip_ == Chip::RagePro; }
    unsigned fifoDepth() const { return gt() ? kGtFifoEntries : kFifoEntries; }
    unsigned rotation(int x) const;
    void startMaster(uint32_t table);
    void nextDescriptor(uint32_t at, bool toSystem);

    std::string name_;
    std::vector<uint8_t> rom_, vram_;
    PciConfiguration configuration_;
    std::array<uint32_t, 2 * kRegisterBytes / 4> register_{};
    Rgb514 dac_;
    RageDac rageDac_;
    Chip chip_ = Chip::Gx;
    bool dram_ = false;
    const Monitor* monitor_ = &kMonitor13InchRgb;
    NotBuilt notBuilt_;
    std::function<void(bool)> interrupt_;
    bool interruptOn_ = false;

    Drawing op_;
    Pipe pipe_;
    uint32_t hostData_ = 0;
    unsigned hostLeft_ = 0;  // bits
    uint32_t scissorFlags_ = 0;
    bool overrun_ = false;

    Scheduler* scheduler_ = nullptr;
    Tick rate_ = 0;
    Tick framePeriod_ = 0, frameStart_ = 0;
    double linePeriod_ = 0;
    uint64_t generation_ = 0, lineGeneration_ = 0;
    unsigned long long frames_ = 0;
    // --- the engine's time, and when each fifo entry leaves ---
    Tick busyUntil_ = 0;
    std::deque<Tick> fifo_;
    double engineClock_ = 0;

    Master master_;
    double masterClock_ = 0;
    uint64_t masterGeneration_ = 0;

    VideoPort* videoPort_ = nullptr;
    std::array<uint8_t, 2> trigger_{};       // even, odd: TRIG_CNTL's states
    std::array<bool, 2> triggerBuffer_{};    // and the buffer each was stored in last
    bool writeBuffer_ = false, scalerBuffer_ = false;
    uint64_t captureGeneration_ = 0, fieldGeneration_ = 0;
    unsigned long long fieldsStored_ = 0, trapezoids_ = 0, pipePixels_ = 0;
};

}  // namespace happymac
