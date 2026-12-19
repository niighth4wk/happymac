// portable_display.hpp - the macintosh portable's display and 32 KB vram
// references: Macintosh Portable Developer Notes 5.4; GMFH ch. 1

#pragma once

#include <cstring>
#include <vector>

#include "happymac/machines/machine.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {

// 640 x 400 panel; 32,000 bytes of linear bits
// 16.32 ms a frame (the notes also say 61.8 Hz)
class PortableDisplay {
public:
    static constexpr unsigned kWidth = 640;
    static constexpr unsigned kHeight = 400;
    static constexpr unsigned kBytesPerLine = kWidth / 8;          // 80
    static constexpr size_t kFrameBytes = size_t(kBytesPerLine) * kHeight;  // 32,000
    static constexpr size_t kVideoRamBytes = 32u * 1024u;          // "32 KB"
    // 16.32 ms, in microseconds
    static constexpr unsigned kFramePeriodUs = 16320;

    explicit PortableDisplay(Machine& machine)
        : machine_(machine), frame_(kFrameBytes, 0) {}

    Ram& videoRam() { return vram_; }

    void start() {
        period_ = Tick(double(machine_.clock().masterRate()) *
                       kFramePeriodUs / 1e6);
        scan();
    }

    const uint8_t* frame() const { return frame_.data(); }
    // unpowered shows nothing, every pixel light
    void setPowered(bool on) { powered_ = on; }
    unsigned long long frameCount() const { return frames_; }

private:
    void scan() {
        // one frame from Screen_base
        if (powered_) std::memcpy(frame_.data(), vram_.data(), kFrameBytes);
        else std::memset(frame_.data(), 0, kFrameBytes);
        ++frames_;
        machine_.scheduler().scheduleAfter(period_, [this] { scan(); },
                                           "LCD frame");
    }

    Machine& machine_;
    Ram vram_{"Video RAM", kVideoRamBytes};
    std::vector<uint8_t> frame_;
    Tick period_ = 0;
    bool powered_ = true;
    unsigned long long frames_ = 0;
};

}  // namespace happymac
