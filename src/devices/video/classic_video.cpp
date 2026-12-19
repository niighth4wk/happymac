// classic_video.cpp - the classic macintosh video timing generator
// references: Inside Macintosh Vol III "The Video Interface"; Inside Macintosh Vol IV ch. 28

#include "happymac/devices/video/classic_video.hpp"

namespace happymac {

void ClassicVideo::start() {
    dotTicks_ = machine_.clock().ticksPerCycle(rate::kDotClock);
    line_ = 0;
    frameCount_ = 0;
    beginLine();
}

void ClassicVideo::beginLine() {
    horizontalBlank_.drive(horizontalDriver_, false);

    // vbl at the top of line 343, per IM III's timing table
    if (line_ == 0) verticalBlank_.drive(verticalDriver_, false);
    if (line_ == kVisibleLines) verticalBlank_.drive(verticalDriver_, true);

    if (line_ < kVisibleLines) captureLine(line_);

    machine_.scheduler().scheduleAfter(
        dotTicks_ * kVisiblePixelsPerLine,
        [this] { beginHorizontalBlanking(); }, "video hblank");
}

void ClassicVideo::beginHorizontalBlanking() {
    horizontalBlank_.drive(horizontalDriver_, true);

    // sound and disk take each line's first access
    if (lineHook_) lineHook_(line_);

    machine_.scheduler().scheduleAfter(
        dotTicks_ * kBlankingPixelsPerLine,
        [this] {
            if (++line_ == kLinesPerFrame) {
                line_ = 0;
                ++frameCount_;
            }
            beginLine();
        },
        "video line");
}

void ClassicVideo::captureLine(unsigned y) {
    // a line is read in one burst; the overlay does not move it
    const Address base = currentScreenBase();
    const size_t source = static_cast<size_t>(base) + y * kBytesPerLine;
    if (source + kBytesPerLine > ram_.size()) return;
    std::memcpy(&frameBuffer_[static_cast<size_t>(y) * kBytesPerLine],
                ram_.data() + source, kBytesPerLine);
}

}  // namespace happymac
