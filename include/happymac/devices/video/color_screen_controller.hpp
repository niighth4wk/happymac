// color_screen_controller.hpp - the duo 270c's color screen controller
// references: PowerBook Duo 270c and 280 Developer Notes; PowerBook 190 Developer Note; Duo 270c ROM CSC driver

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

// the csc and its vram; registers from the rom's csc driver
// $40/$42/$46 clut write, data, read; $12 depth; $14 vbl
// $02 the panel's identity; 270c's colour panel reads 0
class ColorScreenController {
public:
    static constexpr unsigned kWidth = 640;
    static constexpr unsigned kHeight = 480;
    // DN: "256K by 16 maximum"
    static constexpr size_t kVideoRamBytes = 512u * 1024u;
    // the gsc's frame period, borrowed
    static constexpr unsigned kFramePeriodUs = 16320;
    static constexpr size_t kRegisterBytes = 0x2000;

    // panel identity register
    static constexpr Address kPanelId = 0x02;
    static constexpr uint8_t kColourActiveMatrixPanel = 0;
    // the 280's grayscale panel reads 4 (rom $0F8F0A)
    static constexpr uint8_t kGrayActiveMatrixPanel = 4;
    // 280: "640-by-400"
    static constexpr unsigned kGrayPanelLines = 400;
    static constexpr Address kDepth = 0x12;
    static constexpr Address kInterrupt = 0x14;
    static constexpr uint8_t kInterruptEnable = 0x01;
    static constexpr uint8_t kInterruptPending = 0x02;
    static constexpr Address kClutWriteAddress = 0x40;
    static constexpr Address kClutData = 0x42;
    static constexpr Address kClutReadAddress = 0x46;

    using RegisterHook = std::function<void(Address offset, AccessKind, uint32_t value)>;

    explicit ColorScreenController(Machine& machine)
        : machine_(machine), regs_(*this), frame_(size_t(kWidth) * kHeight, 0xFF000000u) {}

    Ram& videoRam() { return vram_; }
    Device& registers() { return regs_; }
    void onRegisterAccess(RegisterHook h) { hook_ = std::move(h); }
    // true while asking for its interrupt
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }

    void start() {
        period_ = Tick(double(machine_.clock().masterRate()) * kFramePeriodUs / 1e6);
        scan();
    }
    void setPowered(bool on) { powered_ = on; }
    // the panel: identity, lines, colour; gray panels skip the clut
    void setPanel(uint8_t id, unsigned lines, bool colour) {
        panelId_ = id;
        panelLines_ = lines;
        colourPanel_ = colour;
    }
    unsigned panelLines() const { return panelLines_; }
    // +0 chip identity: 0 on the duos, 1 on the 190
    static constexpr Address kChipId = 0x00;
    void setChipId(uint8_t id) { chipId_ = id; }
    void reset() {
        file_.fill(0);
        clutWrite_ = clutRead_ = 0;
        writePhase_ = readPhase_ = 0;
        updateInterrupt();
    }
    unsigned long long frameCount() const { return frames_; }

    // 0xFFRRGGBB, 640 x 480
    const uint32_t* frame() const { return frame_.data(); }
    uint8_t reg(Address offset) const { return offset < kRegisterBytes ? file_[offset] : 0; }
    // depth register to bits, 0 if unused
    unsigned bitsPerPixel() const {
        const unsigned code = file_[kDepth];
        return code <= 4 ? 1u << code : 0u;
    }

private:
    struct Registers : Device {
        explicit Registers(ColorScreenController& c) : csc(c) {}
        ColorScreenController& csc;
        std::string name_ = "CSC";
        const std::string& name() const override { return name_; }
        void access(BusCycle& c, Address a) override {
            if (c.kind == AccessKind::InterruptAck) return;
            if (csc.hook_) csc.hook_(a, c.kind, uint32_t(c.data));
            if (c.kind == AccessKind::Read) {
                c.completeRead(csc.read(a));
                return;
            }
            csc.write(a, uint8_t(c.data));
            c.termination = Termination::Dtack;
        }
    };

    uint8_t read(Address a) {
        if (a >= kRegisterBytes) return 0;
        if (a == kPanelId) return panelId_;
        if (a == kChipId) return chipId_;
        if (a == kClutData) {
            const uint8_t v = clut_[size_t(clutRead_) * 3 + readPhase_];
            if (++readPhase_ == 3) { readPhase_ = 0; ++clutRead_; }
            return v;
        }
        if (a == kInterrupt) return uint8_t((file_[a] & ~kInterruptPending) | (pending_ ? kInterruptPending : 0));
        return file_[a];
    }

    void write(Address a, uint8_t v) {
        if (a >= kRegisterBytes) return;
        switch (a) {
            case kClutWriteAddress:
                clutWrite_ = v;
                writePhase_ = 0;
                break;
            case kClutReadAddress:
                clutRead_ = v;
                readPhase_ = 0;
                break;
            case kClutData:
                clut_[size_t(clutWrite_) * 3 + writePhase_] = v;
                if (++writePhase_ == 3) { writePhase_ = 0; ++clutWrite_; }
                return;
            case kInterrupt:
                if (v & kInterruptPending) pending_ = false;
                break;
            default:
                break;
        }
        file_[a] = v;
        if (a == kInterrupt) updateInterrupt();
    }

    void updateInterrupt() {
        const bool asking = pending_ && (file_[kInterrupt] & kInterruptEnable) != 0;
        if (asking != asking_) {
            asking_ = asking;
            if (interrupt_) interrupt_(asking);
        }
    }

    void scan() {
        const unsigned bits = bitsPerPixel();
        if (powered_ && bits != 0) render(bits);
        else std::fill(frame_.begin(), frame_.end(), 0xFF000000u);
        ++frames_;
        pending_ = true;
        updateInterrupt();
        machine_.scheduler().scheduleAfter(period_, [this] { scan(); }, "LCD frame");
    }

    void render(unsigned bits);

    Machine& machine_;
    Ram vram_{"Video RAM", kVideoRamBytes};
    Registers regs_;
    std::array<uint8_t, kRegisterBytes> file_{};
    std::array<uint8_t, 256 * 3> clut_{};
    uint8_t clutWrite_ = 0, clutRead_ = 0;
    unsigned writePhase_ = 0, readPhase_ = 0;
    bool pending_ = false, asking_ = false;
    std::vector<uint32_t> frame_;
    RegisterHook hook_;
    std::function<void(bool)> interrupt_;
    Tick period_ = 0;
    bool powered_ = true;
    unsigned long long frames_ = 0;
    uint8_t panelId_ = kColourActiveMatrixPanel;
    uint8_t chipId_ = 0;
    unsigned panelLines_ = kHeight;
    bool colourPanel_ = true;
};

// indexed pixel v looks up v << (8 - bits)
inline void ColorScreenController::render(unsigned bits) {
    const uint8_t* m = vram_.data();
    const unsigned rowBytes = kWidth * bits / 8;
    const unsigned lines = bits == 16 && panelLines_ > 400u ? 400u : panelLines_;
    const unsigned top = (panelLines_ - lines) / 2;
    std::fill(frame_.begin(), frame_.end(), 0xFF000000u);
    for (unsigned y = 0; y < lines; ++y) {
        const uint8_t* row = m + size_t(y) * rowBytes;
        uint32_t* out = &frame_[size_t(y + top) * kWidth];
        for (unsigned x = 0; x < kWidth; ++x) {
            if (bits == 16) {
                const unsigned p = unsigned(row[x * 2] << 8) | row[x * 2 + 1];
                const unsigned r = (p >> 10) & 31u, g = (p >> 5) & 31u, b = p & 31u;
                out[x] = 0xFF000000u | ((r * 255u / 31u) << 16) | ((g * 255u / 31u) << 8) |
                         (b * 255u / 31u);
                continue;
            }
            const size_t bit = size_t(x) * bits;
            const unsigned shift = 8 - bits - unsigned(bit % 8);
            const unsigned v = (row[bit / 8] >> shift) & ((1u << bits) - 1u);
            if (!colourPanel_) {
                const unsigned level = 255u - v * 255u / ((1u << bits) - 1u);
                out[x] = 0xFF000000u | (level << 16) | (level << 8) | level;
                continue;
            }
            const uint8_t* e = &clut_[size_t(v << (8 - bits)) * 3];
            out[x] = 0xFF000000u | (uint32_t(e[0]) << 16) | (uint32_t(e[1]) << 8) | e[2];
        }
    }
}

}  // namespace happymac
