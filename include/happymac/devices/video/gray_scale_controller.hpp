// gray_scale_controller.hpp - the powerbook 160/180 gray scale controller
// references: PowerBook 160/180 Developer Note; PowerBook 150 Developer Note; PowerBook 160 ROM gsc driver

#pragma once

#include <array>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// the gsc and its 128 KB vram, wrapping at $6000 0000
// +4: bit 5 display enable, bits 2-0 depth (rom's SetMode)
// +1: the panel's identity; 0, or 4 on the 150
class GrayScaleController {
public:
    static constexpr unsigned kWidth = 640;
    static constexpr unsigned kHeight = 400;
    // the 150's 480 lines is the tallest
    static constexpr unsigned kMaxHeight = 480;
    static constexpr size_t kVideoRamBytes = 128u * 1024u;  // "128 KB"
    // the portable's period; none given for this panel
    static constexpr unsigned kFramePeriodUs = 16320;
    static constexpr size_t kRegisterBytes = 0x2000;
    // panel identity register; 0 by default
    static constexpr Address kPanelIdRegister = 1;
    static constexpr uint8_t kPanelId = 0;

    using RegisterHook = std::function<void(Address offset, AccessKind, uint32_t value)>;

    explicit GrayScaleController(Machine& machine)
        : machine_(machine), regs_(*this), frame_(size_t(kWidth) * kMaxHeight, 0) {}

    // the panel: identity at +1 and lines
    void setPanel(uint8_t id, unsigned lines) {
        panelId_ = id;
        lines_ = lines < kMaxHeight ? lines : kMaxHeight;
    }
    unsigned panelLines() const { return lines_; }

    Ram& videoRam() { return vram_; }
    Device& registers() { return regs_; }
    void onRegisterAccess(RegisterHook h) { hook_ = std::move(h); }

    void start() {
        period_ = Tick(double(machine_.clock().masterRate()) * kFramePeriodUs / 1e6);
        scan();
    }
    void setPowered(bool on) { powered_ = on; }
    unsigned long long frameCount() const { return frames_; }

    // one byte a pixel, 0 white to 15 black
    const uint8_t* frame() const { return frame_.data(); }
    unsigned bitsPerPixel() const { return depth(); }
    unsigned bytesPerLine() const { return kWidth; }
    uint8_t reg(Address offset) const { return offset < kRegisterBytes ? file_[offset] : 0; }

private:
    struct Registers : Device {
        explicit Registers(GrayScaleController& g) : gsc(g) {}
        GrayScaleController& gsc;
        std::string name_ = "GSC";
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (gsc.hook_) gsc.hook_(a, c.kind, uint32_t(c.data));
            if (c.kind == AccessKind::Read) {
                if (a == kPanelIdRegister) c.completeRead(gsc.panelId_);
                else c.completeRead(a < kRegisterBytes ? gsc.file_[a] : 0u);
                return;
            }
            if (a < kRegisterBytes) gsc.file_[a] = uint8_t(c.data);
            c.termination = Termination::Dtack;
        }
    };

    // +4: enable bit 5, depth bits 2-0
    static constexpr Address kModeRegister = 4;
    static constexpr uint8_t kEnableBit = 0x20;
    static constexpr uint8_t kDepthMask = 0x07;
    bool enabled() const { return (file_[kModeRegister] & kEnableBit) != 0; }
    // bits per pixel, or 0
    unsigned depth() const {
        const unsigned code = file_[kModeRegister] & kDepthMask;
        return code <= 2 ? 1u << code : 0u;
    }

    void scan() {
        const unsigned bits = depth();
        if (powered_ && enabled() && bits != 0) {
            for (unsigned y = 0; y < lines_; ++y)
                for (unsigned x = 0; x < kWidth; ++x) {
                    const size_t bit = (size_t(y) * kWidth + x) * bits;
                    const uint8_t byte = vram_.data()[bit / 8];
                    const unsigned shift = 8 - bits - unsigned(bit % 8);
                    // 0 white, deepest black, scaled to 16 grays
                    const unsigned v = (byte >> shift) & ((1u << bits) - 1u);
                    frame_[size_t(y) * kWidth + x] = uint8_t(v * 15u / ((1u << bits) - 1u));
                }
        } else {
            std::memset(frame_.data(), 0, frame_.size());
        }
        ++frames_;
        machine_.scheduler().scheduleAfter(period_, [this] { scan(); }, "LCD frame");
    }

    Machine& machine_;
    Ram vram_{"Video RAM", kVideoRamBytes};
    Registers regs_;
    std::array<uint8_t, kRegisterBytes> file_{};
    std::vector<uint8_t> frame_;
    RegisterHook hook_;
    uint8_t panelId_ = kPanelId;
    unsigned lines_ = kHeight;
    Tick period_ = 0;
    bool powered_ = true;
    unsigned long long frames_ = 0;
};

}  // namespace happymac
