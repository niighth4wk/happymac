// video_input.hpp - what a television signal carries, and a colour bar generator to plug in
// references: ITU-R BT.601 (levels, square pixels as the SAA7196 samples them); EIA-189-A (the bars)

#pragma once

#include <array>
#include <cstdint>

namespace happymac {

// one active line, luminance 16-235 and signed colour difference
struct VideoLine {
    static constexpr unsigned kMaximum = 768;
    std::array<uint8_t, kMaximum> y{};
    std::array<int8_t, kMaximum> u{}, v{};
};

// a source of video, on the composite or the s-video connector
class VideoSource {
public:
    virtual ~VideoSource() = default;
    virtual bool sixtyHz() const { return true; }
    // a field's line, counted from the first with a picture
    virtual void line(bool odd, unsigned number, unsigned pixels, VideoLine& to) = 0;
};

// 75% colour bars, over a ramp from black to white in the last quarter
class ColourBars : public VideoSource {
public:
    explicit ColourBars(bool sixtyHz = true) : sixty_(sixtyHz) {}
    bool sixtyHz() const override { return sixty_; }
    void line(bool, unsigned number, unsigned pixels, VideoLine& to) override {
        // white, yellow, cyan, green, magenta, red, blue
        static constexpr uint8_t kY[7] = {180, 162, 131, 112, 84, 65, 35};
        static constexpr int8_t kU[7] = {0, -84, 28, -56, 56, -28, 84}, kV[7] = {0, 14, -84, -70, 70, 84, -14};
        const unsigned picture = sixty_ ? 240 : 288;
        for (unsigned x = 0; x < pixels; ++x) {
            const unsigned bar = x * 7 / pixels;
            const bool ramp = number * 4 >= picture * 3;
            to.y[x] = ramp ? uint8_t(16 + x * 219 / (pixels - 1)) : kY[bar];
            to.u[x] = ramp ? int8_t(0) : kU[bar];
            to.v[x] = ramp ? int8_t(0) : kV[bar];
        }
    }

private:
    bool sixty_;
};

}  // namespace happymac
