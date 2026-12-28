// power_macintosh_7500.hpp - the power macintosh 7300, 7500, 7600, 8500 and 8600: hammerhead, one pci bus and control's video
// references: Power Macintosh 7500 and 8500 Computers Developer Note ("DN"); Power Macintosh 8500/7500 ERS
//             062-1457 ("TNT ERS"); TNT Hammerhead ASIC ERS 1.1; Grand Central ERS 1.02;
//             Improved Power Macintosh Computers Developer Note (the 7600); Power Macintosh 7300, 7600, 8600,
//             and 9600 Computers Developer Note ("DN97")

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "happymac/cpu/ppc/ppc604.hpp"
#include "happymac/devices/video/athens.hpp"
#include "happymac/devices/video/control.hpp"
#include "happymac/devices/video/plan_b.hpp"
#include "happymac/devices/video/saa7187.hpp"
#include "happymac/devices/video/sixty6.hpp"
#include "happymac/devices/video/radacal.hpp"
#include "happymac/machines/powermac/hammerhead_board.hpp"

namespace happymac {

// one board for all three; the processor is on a card (DN ch. 1)
template <class Cpu>
class PowerMacintosh7500On : public HammerheadBoard<Cpu> {
    using Board = HammerheadBoard<Cpu>;

public:
    using Board::stopped; using Board::kNvramParameterRam;
    struct Model {
        const char* name;
        Hertz cpuClock;
        unsigned halfClocks;  // processor clocks in two bus clocks
        uint8_t speed;     // hammerhead's cpu speed straps, the bus clock's (Hammerhead ERS 3.2.4)
        bool secondVideo;  // sixty6 and the 7187, out to a television
        size_t inlineCache = 0;  // on the processor card, with a 604ev
        bool videoInput = true;  // the 7300 has none (DN97 table 1-4)
    };
    static constexpr Model k7500at100{"Power Macintosh 7500", 100'000'000, 4, 0x60, false};
    static constexpr Model k7600at120{"Power Macintosh 7600/120", 120'000'000, 6, 0x00, false};
    static constexpr Model k7600at132{"Power Macintosh 7600/132", 132'000'000, 6, 0x40, false};
    static constexpr Model k8500at120{"Power Macintosh 8500/120", 120'000'000, 6, 0x00, true};
    static constexpr Model k8500at132{"Power Macintosh 8500/132", 132'000'000, 6, 0x40, true};
    static constexpr Model k8500at150{"Power Macintosh 8500/150", 150'000'000, 6, 0x60, true};
    // the 604e machines (DN97 tables 1-1, 1-2); 45 and 48 MHz have no strap of their own, so the next one up
    static constexpr Model k7300at166{"Power Macintosh 7300/166", 168'000'000, 7, 0x60, false, 0, false};
    static constexpr Model k7300at180{"Power Macintosh 7300/180", 180'000'000, 8, 0x60, false, 0, false};
    static constexpr Model k7300at200{"Power Macintosh 7300/200", 200'000'000, 8, 0x60, false, 0, false};
    static constexpr Model k7600at200{"Power Macintosh 7600/200", 200'000'000, 8, 0x60, false};
    static constexpr Model k8500at180{"Power Macintosh 8500/180", 180'000'000, 8, 0x60, true};
    static constexpr Model k8600at200{"Power Macintosh 8600/200", 200'000'000, 8, 0x60, true};
    // the 604ev on a 100 MHz bus of its own (Enhanced 8600 and 9600 DN tables 1-1, 1-2)
    static constexpr Model k8600at250{"Power Macintosh 8600/250", 250'000'000, 5, Brick::kStraps, true, 1u << 20};
    static constexpr Model k8600at300{"Power Macintosh 8600/300", 300'000'000, 6, Brick::kStraps, true, 1u << 20};
    static constexpr unsigned kDimmSockets = 8;                // DN ch. 1
    static constexpr size_t kCacheSimmBytes = 256u << 10;      // the 7600's and 8500's own (DN ch. 2)

    PowerMacintosh7500On(RomImage rom, std::vector<uint8_t> cudaRom, size_t ramBytes, size_t vramBytes,
                         const Model& model)
        : Board(model.name, std::move(rom), std::move(cudaRom), ramBytes, model.cpuClock, model.halfClocks, kDimmSockets,
                {Hammerhead::kVideoBridge, model.speed, 0}, model.inlineCache),
          model_(model), control_(vramBytes, [this](const std::string& what) { stop(what); }) {
        configureClocks(hammerhead_.timeoutClocks(), this->busClock());
        followClock();
        configureVideoDecoder();
        configureDecoder();
        configureWiring();
        configureVideo();
        configureVideoInput();
        attachProcessor();
    }

    // the cache's slot, before power-on (DN ch. 2)
    void fitCacheSimm(bool fitted) { hammerhead_.fitCache(fitted ? kCacheSimmBytes : 0); }
    Control& control() { return control_; }
    Radacal& radacal() { return radacal_; }
    Athens& athens() { return athens_; }
    uint64_t frameCount() const { return control_.frames(); }
    PlanB& planB() { return planB_; }
    bool hasVideoInput() const { return model_.videoInput; }
    // a player or a camera on the video input; null unplugs it
    void connectVideo(VideoSource* source) { planB_.decoder().connect(source); }

    // --- the 8500's television output ---
    bool hasSecondVideo() const { return model_.secondVideo; }
    // a plug in the composite and s-video outputs
    void connectTelevision(bool plugged) { secondBoardRegister_.television = plugged && model_.secondVideo; }
    bool televisionConnected() const { return secondBoardRegister_.television; }
    const Sixty6& sixty6() const { return sixty6_; }
    const Saa7187& encoder() const { return encoder_; }
    bool televisionPicture(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        return televisionConnected() && !encoder_.down() && sixty6_.picture(rgb, width, height);
    }

    // --- the three pci slots (DN ch. 1) ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) {
        return cards_.fit(fits, machine_, grandCentral_, [this](const std::string& what) { stop(what); }, bandit_.bus());
    }
    PciCards& pciCards() { return cards_; }

    // --- the picture: vram through radacal ---
    // each line's 32 cursor pixels are loaded just before the picture's
    bool screen(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        width = control_.activeClocks() * radacal_.pixelsPerClock();
        height = control_.activeLines();
        if (!control_.running() || !width || !height || width > 2048 || height > 2048) return false;
        rgb.assign(size_t(width) * height, 0);
        if (control_.syncsOff()) return true;
        const Monitor& monitor = control_.monitor();
        const auto& clut = radacal_.palette();
        const unsigned bytes = radacal_.bitsPerPixel() / 8, load = radacal_.loadBytes();
        const unsigned before = control_.loadsBeforePicture() * load;
        const bool first = radacal_.firstBank(), cursor = radacal_.cursorOn() && before >= Radacal::kCursorBytes;
        auto pack = [](uint8_t r, uint8_t g, uint8_t b) { return uint32_t(r) << 16 | uint32_t(g) << 8 | b; };
        for (unsigned y = 0; y < height; ++y) {
            uint32_t* out = &rgb[size_t(y) * width];
            auto byte = [&](unsigned x) { return control_.shiftedByte(y, x, load, first); };
            unsigned at = before;
            for (unsigned x = 0; x < width; ++x, at += bytes) {
                uint8_t r = 0, g = 0, b = 0;
                if (bytes == 1) {
                    r = g = b = byte(at);
                } else if (bytes == 2) {
                    const unsigned v = unsigned(byte(at)) << 8 | byte(at + 1);
                    r = v >> 10 & 0x1F;
                    g = v >> 5 & 0x1F;
                    b = v & 0x1F;
                } else {
                    r = byte(at + 1);
                    g = byte(at + 2);
                    b = byte(at + 3);
                }
                out[x] = pack(clut[r].r, clut[g].g, clut[b].b);
            }
            for (unsigned i = 0; cursor && i < Radacal::kCursorWidth; ++i) {
                const uint8_t pair = byte(before - Radacal::kCursorBytes + i / 2);
                const unsigned pixel = i & 1 ? pair & 0xF : pair >> 4, x = radacal_.cursorX() + i;
                if (x >= width || pixel == 0) continue;
                if (pixel == 1) out[x] ^= 0xFFFFFF;
                else if (pixel >= 8) {
                    const Radacal::Colour& c = radacal_.cursorColour(pixel);
                    out[x] = pack(c.r, c.g, c.b);
                }
            }
            for (unsigned x = 0; x < width; ++x) out[x] = monitor.shown(out[x]);
        }
        return true;
    }

private:
    using Board::machine_; using Board::grandCentral_; using Board::bandit_; using Board::hammerhead_;
    using Board::iicDataLine_; using Board::iicClockLine_;
    using Board::stop; using Board::configureClocks; using Board::followClock; using Board::configureDecoder;
    using Board::configureWiring; using Board::attachProcessor; using Board::busTicks; using Board::pciTicks;
    using Board::kLink; using Board::kPciReadClocks; using Board::kPciWriteClocks;

    // --- grand central's external interrupts (TNT ERS table 20) ---
    static constexpr unsigned kControlLine = 6, kSixty6Line = 7, kPlanBLine = 8;

    Bandit* bridgeFor(uint32_t a) override {
        if (control_.claims(a)) return &control_;
        if (bandit_.claims(a)) return &bandit_;
        this->followTimeout();
        return nullptr;
    }
    void resetDevices() override {
        control_.clearRegisters();
        radacal_.clearRegisters();
        planB_.reset();
        sixty6_.clearRegisters();
        cards_.reset();
        this->resetHammerheadBoard();
    }

    // --- the board registers (TNT ERS 2.7.2, 2.7.5) ---
    // mesh fitted, no link; the 7500's and 7600's desktop case is box id 00, the 8500's tower 01, whose bit
    // the rom tells them apart by; bit 13 low where there is video out
    static constexpr uint16_t kNoSecondVideo = 1u << 13, kBoxId = 3u << 11, kTower = 1u << 11;
    uint16_t boardRegister() const override {
        const unsigned absent = kLink | kBoxId | (model_.secondVideo ? kNoSecondVideo : 0);
        return uint16_t((~absent | (model_.secondVideo ? kTower : 0)) & cards_.presence(0));
    }

    // the video outputs' plugs, low when in; no second bus's slots, every other pin high (table 19)
    struct SecondBoardRegister : Device {
        static constexpr unsigned kPlugs = 3u << 6;
        std::string name_ = "second board register";
        bool television = false;
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::Write) c.completeWrite();
            else c.completeRead((c.size == 1 ? 0xFFu : 0xFFFFu) & ~(television ? kPlugs : 0u));
        }
    };

    // the frame buffer's rule follows control's base register
    void configureVideoDecoder() {
        frameBufferRule_ = machine_.decoder().rules().size();
        machine_.decoder().addRule(frameBufferRule(0));
        control_.onFrameBufferMove(
            [this](uint32_t base) {
                screenBase_ = base;
                machine_.decoder().replaceRule(frameBufferRule_, frameBufferRule(base));
            });
    }
    DecodeRule frameBufferRule(uint32_t base) {
        DecodeRule r;
        r.name = "VRAM";
        r.significant = ~Address(Control::kApertureBytes - 1) & 0xFFFFFFFF;
        r.match = base;
        r.select = Control::kApertureBytes - 1;
        r.modes = base ? MapMode::Any : MapMode{};
        r.device = &control_.frameBuffer();
        return r;
    }
    void configureVideo() {
        grandCentral_.attachWindow(GrandCentral::kDevice2, radacal_, 0x10, 0x30);
        grandCentral_.attachWindow(GrandCentral::kDevice5, secondBoardRegister_, 0x1000, 0, 2);
        if (model_.secondVideo) {
            grandCentral_.attachWindow(GrandCentral::kDevice3, sixty6_, 0x10, 0x30);
            sixty6_.attach(machine_.scheduler(), machine_.clock().masterRate(),
                           [this](uint32_t at) { return control_.secondStreamByte(at); });
            sixty6_.onInterrupt([this](bool on) { grandCentral_.setExternal(kSixty6Line, on); });
        }
        control_.attach(machine_.scheduler(), machine_.clock().masterRate());
        control_.onVideoInterrupt([this](bool on) { grandCentral_.setExternal(kControlLine, on); });
        radacal_.onModeChange([this] { followDotClock(); });
        athens_.onByte([this](uint8_t, bool address, bool) {
            if (!address) followDotClock();
        });
    }
    // plan b is alone on control's pci bus; a picture goes to vram there, or through hammerhead to memory
    void configureVideoInput() {
        if (!model_.videoInput) return;
        control_.bus().attach(planB_, PlanB::kIdsel);
        planB_.onInterrupt([this](bool on) { grandCentral_.setExternal(kPlanBLine, on); });
        planB_.onNotBuilt([this](const std::string& what) { stop(what); });
        planB_.attach(machine_, pciTicks(this->kDmaCommandPciClocks),
                      [this](uint32_t a, unsigned n, uint8_t* p, bool write) {
                          if (!control_.claims(a)) return this->masterCycle(a, n, p, write);
                          return videoCycle(a, n, p, write);
                      });
    }
    // plan b's own cycles: vram, or another target on the bus, itself too (its programs set its registers)
    bool videoCycle(uint32_t a, unsigned n, uint8_t* p, bool write) {
        const uint32_t base = screenBase_;
        if (!base || a - base >= Control::kApertureBytes || n > Control::kApertureBytes - (a - base))
            return videoTargetCycle(a, n, p, write);
        for (unsigned i = 0; i < n; ++i) {
            BusCycle c;
            c.kind = write ? AccessKind::Write : AccessKind::Read;
            c.size = 1;
            c.data = p[i];
            control_.frameBuffer().access(c, a - base + i);
            if (!write) p[i] = uint8_t(c.data);
        }
        return true;
    }
    bool videoTargetCycle(uint32_t a, unsigned n, uint8_t* p, bool write) {
        for (unsigned i = 0; i < n;) {
            PciCycle c;
            c.write = write;
            c.address = a + i;
            c.size = ((a + i) & 3) == 0 && n - i >= 4 ? 4 : 1;
            for (unsigned b = 0; write && b < c.size; ++b) c.data |= uint32_t(p[i + b]) << (8 * b);
            if (!control_.bus().run(c)) return false;
            for (unsigned b = 0; !write && b < c.size; ++b) p[i + b] = uint8_t(c.data >> (8 * b));
            i += c.size;
        }
        return true;
    }
    void followDotClock() { control_.setVideoClock(athens_.dotClock() / radacal_.pixelsPerClock()); }

    // the video bus runs with the processor's, 64 bits wide (DN ch. 2)
    Tick bridgeTicks(uint32_t a, bool write, bool burst) override {
        const unsigned clocks = write ? kPciWriteClocks : kPciReadClocks;
        if (!control_.claims(a)) return pciTicks(clocks);
        return Tick(clocks + (burst ? 3 : 0)) * busTicks();
    }

    const Model& model_;
    Control control_;
    Radacal radacal_{[this](const std::string& what) { stop(what); }};
    Athens athens_{iicDataLine_, iicClockLine_};
    SecondBoardRegister secondBoardRegister_;
    PlanB planB_;
    Sixty6 sixty6_{[this](const std::string& what) { stop(what); }};
    Saa7187 encoder_{iicDataLine_, iicClockLine_};
    PciCards cards_;
    size_t frameBufferRule_ = 0;
    uint32_t screenBase_ = 0;
};

using PowerMacintosh7500 = PowerMacintosh7500On<Ppc601>;
using PowerMacintosh8500 = PowerMacintosh7500On<Ppc604>;
using PowerMacintosh8600 = PowerMacintosh7500On<Ppc604e>;

}  // namespace happymac
