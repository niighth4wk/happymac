// host_video.hpp - this computer's pictures, movies and cameras as a television signal
// references: ITU-R BT.601 (levels and colour matrix); SMPTE 170M (the order of a frame's fields)

#pragma once

#include "happymac/devices/video/video_input.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace happymac {

// a whole frame as the signal carries it: 640 x 480 at 60 Hz, 768 x 576 at 50
struct VideoRaster {
    unsigned width = 0, height = 0;
    std::vector<uint8_t> y;
    std::vector<int8_t> u, v;

    // rows of xRGB, `stride` bytes apart, fitted whole on the 4:3 picture with black around it
    // `aspect` is the picture's width over its height as shown
    static VideoRaster fit(bool sixtyHz, const uint8_t* rows, ptrdiff_t stride, unsigned width, unsigned height,
                           double aspect);
};

// frames sent as interlaced fields
class RasterSource : public VideoSource {
public:
    explicit RasterSource(bool sixtyHz) : sixty_(sixtyHz) {}
    bool sixtyHz() const override { return sixty_; }
    void line(bool odd, unsigned number, unsigned pixels, VideoLine& to) override;

protected:
    // the frame on show as a field starts, or none for black
    virtual std::shared_ptr<const VideoRaster> frame() = 0;

private:
    bool sixty_;
    bool started_ = false, odd_ = false;
    unsigned last_ = 0;
    std::shared_ptr<const VideoRaster> shown_;
};

// one picture, for as long as it is connected
class StillPicture : public RasterSource {
public:
    StillPicture(bool sixtyHz, VideoRaster picture)
        : RasterSource(sixtyHz), picture_(std::make_shared<const VideoRaster>(std::move(picture))) {}

protected:
    std::shared_ptr<const VideoRaster> frame() override { return picture_; }

private:
    std::shared_ptr<const VideoRaster> picture_;
};

// a movie file or a camera, read on a thread of its own
class HostVideo : public RasterSource {
public:
    enum class State { Opening, Playing, Failed };

    struct Camera {
        std::string id, name;  // utf-8
    };
    // whether this build can read movies and cameras
    static bool supported();
    static std::vector<Camera> cameras();

    // the movie plays by `seconds`, the machine's time, over and over
    static std::unique_ptr<HostVideo> movie(bool sixtyHz, const std::string& path, std::function<double()> seconds);
    static std::unique_ptr<HostVideo> camera(bool sixtyHz, const std::string& id);
    ~HostVideo() override;

    State state() const;
    // why it failed
    std::string error() const;
    // waits for the first frame; false when it failed or took too long
    bool waitUntilPlaying(double hostSeconds);

protected:
    std::shared_ptr<const VideoRaster> frame() override;

private:
    struct Shared;
    HostVideo(bool sixtyHz, bool live, const std::string& what, std::function<double()> seconds);
    static void read(std::shared_ptr<Shared> shared, std::string what);

    std::shared_ptr<Shared> shared_;
    std::function<double()> seconds_;
    double lastAsked_ = 0, position_ = 0;
    bool asked_ = false;
};

}  // namespace happymac
