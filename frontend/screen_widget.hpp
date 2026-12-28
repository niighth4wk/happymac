// screen_widget.hpp - a display in a window: its picture, and the host's keyboard and mouse
// references: Inside Macintosh Vol I, III; Guide to the Macintosh Family Hardware 2e ch. 7, 8

#pragma once

namespace {

// --- HAPPYMAC_MOUSE_LOG=FILE: host moves and what each frame delivered ---

void mouseLog(const char* format, ...) {
    static std::mutex mutex;
    static FILE* file = [] {
        const QByteArray path(happymac::developerSetting("HAPPYMAC_MOUSE_LOG"));
        return path.isEmpty() ? nullptr : std::fopen(path.constData(), "w");
    }();
    if (!file) return;
    static const auto start = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - start).count();
    std::lock_guard<std::mutex> hold(mutex);
    std::fprintf(file, "%10.3f ", ms);
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fputc('\n', file);
    std::fflush(file);
}

// --- the display: drawn at 1:1, 0 white and 1 black (IM III) ---

// a host key as the plus keyboard reports it: the key-down transition code
// odd codes, (key code * 2) + 1 (GMFH ch. 7); measured on system 6.0.8
struct MacKey {
    int qt;
    uint8_t code;
};

// the us plus keyboard, named by where each key sits
constexpr MacKey kMacKeys[] = {
    // letters
    {Qt::Key_A, 0x01}, {Qt::Key_S, 0x03}, {Qt::Key_D, 0x05},
    {Qt::Key_F, 0x07}, {Qt::Key_H, 0x09}, {Qt::Key_G, 0x0B},
    {Qt::Key_Z, 0x0D}, {Qt::Key_X, 0x0F}, {Qt::Key_C, 0x11},
    {Qt::Key_V, 0x13}, {Qt::Key_B, 0x17}, {Qt::Key_Q, 0x19},
    {Qt::Key_W, 0x1B}, {Qt::Key_E, 0x1D}, {Qt::Key_R, 0x1F},
    {Qt::Key_Y, 0x21}, {Qt::Key_T, 0x23}, {Qt::Key_O, 0x3F},
    {Qt::Key_U, 0x41}, {Qt::Key_I, 0x45}, {Qt::Key_P, 0x47},
    {Qt::Key_L, 0x4B}, {Qt::Key_J, 0x4D}, {Qt::Key_K, 0x51},
    {Qt::Key_N, 0x5B}, {Qt::Key_M, 0x5D},
    // digits in the keyboard's order
    {Qt::Key_1, 0x25}, {Qt::Key_2, 0x27}, {Qt::Key_3, 0x29},
    {Qt::Key_4, 0x2B}, {Qt::Key_6, 0x2D}, {Qt::Key_5, 0x2F},
    {Qt::Key_9, 0x33}, {Qt::Key_7, 0x35}, {Qt::Key_8, 0x39},
    {Qt::Key_0, 0x3B},
    // punctuation
    {Qt::Key_Equal, 0x31}, {Qt::Key_Minus, 0x37},
    {Qt::Key_BracketRight, 0x3D}, {Qt::Key_BracketLeft, 0x43},
    {Qt::Key_Apostrophe, 0x4F}, {Qt::Key_Semicolon, 0x53},
    {Qt::Key_Backslash, 0x55}, {Qt::Key_Comma, 0x57},
    {Qt::Key_Slash, 0x59}, {Qt::Key_Period, 0x5F},
    {Qt::Key_QuoteLeft, 0x65},
    // keys that act rather than type
    {Qt::Key_Return, 0x49}, {Qt::Key_Tab, 0x61}, {Qt::Key_Space, 0x63},
    {Qt::Key_Backspace, 0x67}, {Qt::Key_Enter, 0x69}, {Qt::Key_Escape, 0x6B},
    // modifiers: control and the windows key are command
    {Qt::Key_Control, 0x6F}, {Qt::Key_Meta, 0x6F},
    {Qt::Key_Shift, 0x71}, {Qt::Key_CapsLock, 0x73}, {Qt::Key_Alt, 0x75},
};

// the same keyboard by scan code, the authority; the table above the fallback
// a scan code names the physical key, whatever the modifiers
struct MacScanKey {
    unsigned scan;
    uint8_t code;
};

constexpr MacScanKey kMacScanKeys[] = {
    // letters
    {0x1E, 0x01}, {0x1F, 0x03}, {0x20, 0x05},  // A S D
    {0x21, 0x07}, {0x23, 0x09}, {0x22, 0x0B},  // F H G
    {0x2C, 0x0D}, {0x2D, 0x0F}, {0x2E, 0x11},  // Z X C
    {0x2F, 0x13}, {0x30, 0x17}, {0x10, 0x19},  // V B Q
    {0x11, 0x1B}, {0x12, 0x1D}, {0x13, 0x1F},  // W E R
    {0x15, 0x21}, {0x14, 0x23}, {0x18, 0x3F},  // Y T O
    {0x16, 0x41}, {0x17, 0x45}, {0x19, 0x47},  // U I P
    {0x26, 0x4B}, {0x24, 0x4D}, {0x25, 0x51},  // L J K
    {0x31, 0x5B}, {0x32, 0x5D},  // N M
    // digits
    {0x02, 0x25}, {0x03, 0x27}, {0x04, 0x29},  // 1 2 3
    {0x05, 0x2B}, {0x07, 0x2D}, {0x06, 0x2F},  // 4 6 5
    {0x0A, 0x33}, {0x08, 0x35}, {0x09, 0x39},  // 9 7 8
    {0x0B, 0x3B},  // 0
    // punctuation
    {0x0D, 0x31}, {0x0C, 0x37},  // = -
    {0x1B, 0x3D}, {0x1A, 0x43},  // ] [
    {0x28, 0x4F}, {0x27, 0x53},  // ' ;
    {0x2B, 0x55}, {0x33, 0x57},  // backslash ,
    {0x35, 0x59}, {0x34, 0x5F}, {0x29, 0x65},  // / . `
    // keys that act rather than type
    {0x1C, 0x49}, {0x0F, 0x61}, {0x39, 0x63},  // Return Tab Space
    {0x0E, 0x67}, {0x01, 0x6B},  // Backspace Escape
    // modifiers: both shifts are the one shift; control is command
    {0x1D, 0x6F},  // Control -> Command
    {0x2A, 0x71}, {0x36, 0x71},  // both Shifts
    {0x3A, 0x73}, {0x38, 0x75},  // Caps Lock, Alt -> Option
};

// the caps lock key's transition code
constexpr uint8_t kCapsLockCode = 0x73;

// the host's caps lock state where it can say; else nullopt
std::optional<bool> hostCapsLock() {
#ifdef _WIN32
    return (GetKeyState(VK_CAPITAL) & 1) != 0;
#else
    return std::nullopt;
#endif
}

// the arrow keys: plus keypad codes (GMFH figure 7-6) or adb's $3B-$3E
struct MacArrowKey {
    int qt;
    unsigned scan;
    uint8_t plus;  // plus keyboard: keypad-protocol down code
    uint8_t adb;  // adb keyboard: transition code * 2 + 1
};

constexpr MacArrowKey kMacArrowKeys[] = {
    {Qt::Key_Left, 0x14B, 0x80 | 0x0D, (0x3B << 1) | 1},
    {Qt::Key_Right, 0x14D, 0x80 | 0x05, (0x3C << 1) | 1},
    {Qt::Key_Down, 0x150, 0x80 | 0x11, (0x3D << 1) | 1},
    {Qt::Key_Up, 0x148, 0x80 | 0x1B, (0x3E << 1) | 1},
};

// what the apple extended keyboard adds: raw codes (IM V p. 192, figure 3)
// f5, f6 and f11 are missing: they are the window's run, stop and full screen
struct ExtendedKey {
    int qt;  // 0: by scan code only, the main keys share its name
    unsigned scan;
    uint8_t raw;
};

constexpr ExtendedKey kExtendedKeys[] = {
    {Qt::Key_F1, 0x3B, 0x7A}, {Qt::Key_F2, 0x3C, 0x78}, {Qt::Key_F3, 0x3D, 0x63},
    {Qt::Key_F4, 0x3E, 0x76}, {Qt::Key_F7, 0x41, 0x62}, {Qt::Key_F8, 0x42, 0x64},
    {Qt::Key_F9, 0x43, 0x65}, {Qt::Key_F10, 0x44, 0x6D}, {Qt::Key_F12, 0x58, 0x6F},
    // print screen, scroll lock and pause: f13 to f15
    {Qt::Key_Print, 0x137, 0x69}, {Qt::Key_ScrollLock, 0x46, 0x6B}, {Qt::Key_Pause, 0x45, 0x71},
    {Qt::Key_Insert, 0x152, 0x72},  // Help
    {Qt::Key_Home, 0x147, 0x73}, {Qt::Key_PageUp, 0x149, 0x74},
    {Qt::Key_Delete, 0x153, 0x75},  // forward delete
    {Qt::Key_End, 0x14F, 0x77}, {Qt::Key_PageDown, 0x151, 0x79},
    {0, 0x11D, 0x36},  // right Control -> Control
    // the keypad: its codes whatever the host's num lock says
    {Qt::Key_NumLock, 0x145, 0x47},  // Clear
    {0, 0x135, 0x4B}, {0, 0x37, 0x43}, {0, 0x4A, 0x4E}, {0, 0x4E, 0x45},  // / * - +
    {0, 0x47, 0x59}, {0, 0x48, 0x5B}, {0, 0x49, 0x5C},  // 7 8 9
    {0, 0x4B, 0x56}, {0, 0x4C, 0x57}, {0, 0x4D, 0x58},  // 4 5 6
    {0, 0x4F, 0x53}, {0, 0x50, 0x54}, {0, 0x51, 0x55},  // 1 2 3
    {0, 0x52, 0x52}, {0, 0x53, 0x41}, {0, 0x11C, 0x4C},  // 0 . Enter
};

// which keyboard a machine has: its keys, and the arrows' codes
enum class KeySet { Plus, PowerBook, Extended };
KeySet keySetOf(const MachineProfile& p) {
    return !p.hasAdb ? KeySet::Plus : p.powerAdapter ? KeySet::PowerBook : KeySet::Extended;
}

// a linux keycode is the kernel's plus 8: the pc scan code for the main keys,
// its own number for the ones a pc prefixes with $E0 (linux/input-event-codes.h)
constexpr unsigned pcScanCode(unsigned keycode) {
    if (keycode < 8) return 0;
    const unsigned key = keycode - 8;
    constexpr struct { unsigned key, scan; } kPrefixed[] = {
        {69, 0x145}, {96, 0x11C}, {97, 0x11D}, {98, 0x135}, {99, 0x137}, {100, 0x138},
        {102, 0x147}, {103, 0x148}, {104, 0x149}, {105, 0x14B}, {106, 0x14D}, {107, 0x14F},
        {108, 0x150}, {109, 0x151}, {110, 0x152}, {111, 0x153}, {119, 0x45},
    };
    for (const auto& p : kPrefixed)
        if (p.key == key) return p.scan;
    return key <= 88 ? key : 0;
}
static_assert(pcScanCode(38) == 0x1E && pcScanCode(117) == 0x151);  // A, Page Down

constexpr uint8_t macKeyCode(int qtKey, unsigned scanCode, KeySet keys) {
    const bool adb = keys != KeySet::Plus;
    if (keys == KeySet::Extended) {
        // the scan code decides; a name only where it matches no key
        for (const ExtendedKey& k : kExtendedKeys)
            if (k.scan == scanCode) return static_cast<uint8_t>(k.raw << 1 | 1);
        for (const ExtendedKey& k : kExtendedKeys)
            if (k.qt && k.qt == qtKey) return static_cast<uint8_t>(k.raw << 1 | 1);
    }
    for (const MacArrowKey& k : kMacArrowKeys)
        if (k.scan == scanCode || k.qt == qtKey)
            return adb ? k.adb : k.plus;
    for (const MacScanKey& k : kMacScanKeys)
        if (k.scan == scanCode) return k.code;
    for (const MacKey& k : kMacKeys)
        if (k.qt == qtKey) return k.code;
    return 0;
}
static_assert(macKeyCode(Qt::Key_PageDown, 0x151, KeySet::Extended) == 0xF3);
static_assert(macKeyCode(Qt::Key_PageDown, 0x51, KeySet::Extended) == 0xAB);  // keypad 3
static_assert(macKeyCode(Qt::Key_PageDown, 0x151, KeySet::PowerBook) == 0);
static_assert(macKeyCode(Qt::Key_Left, 0x14B, KeySet::Extended) == 0x77);
static_assert(macKeyCode(Qt::Key_Control, 0x11D, KeySet::Extended) == 0x6D &&
              macKeyCode(Qt::Key_Control, 0x1D, KeySet::Extended) == 0x6F);

// qt gives a prefixed key as $E0xx; the tables have it as $1xx
constexpr unsigned windowsScanCode(unsigned scan) {
    return (scan & 0xFF00) == 0xE000 ? 0x100 | (scan & 0xFF) : scan;
}
static_assert(macKeyCode(Qt::Key_Control, windowsScanCode(0xE01D), KeySet::Extended) == 0x6D &&
              macKeyCode(Qt::Key_Control, windowsScanCode(0x1D), KeySet::Extended) == 0x6F &&
              macKeyCode(Qt::Key_Enter, windowsScanCode(0xE01C), KeySet::Extended) == 0x99 &&
              macKeyCode(Qt::Key_Slash, windowsScanCode(0xE035), KeySet::Extended) == 0x97);

// the pc scan code of an event's key, whatever the host calls it
unsigned scanCodeOf(const QKeyEvent* event) {
#ifdef _WIN32
    return windowsScanCode(event->nativeScanCode());
#else
    return pcScanCode(event->nativeScanCode());
#endif
}

class ScreenWidget : public QWidget {
public:
    explicit ScreenWidget(QWidget* parent = nullptr)
        : QWidget(parent),
          image_(static_cast<int>(ClassicVideo::kVisiblePixelsPerLine),
                 static_cast<int>(ClassicVideo::kVisibleLines),
                 QImage::Format_Mono) {
        image_.setColorTable({qRgb(255, 255, 255), qRgb(0, 0, 0)});
        applyScale();
        image_.fill(0);
        // motion with no button held still reaches the machine
        setMouseTracking(true);
        // its moves only queue input: they never wait for the machine
        setProperty(kLockFreeMoves, true);
    }

    // how many host pixels one mac pixel is; the machine is unaffected
    void setScale(double scale) {
        if (scale == scale_) return;
        scale_ = scale;
        applyScale();
        update();
    }
    double scale() const { return scale_; }

    // nearest neighbour keeps square pixels; smoothing for those who prefer it
    void setSmooth(bool smooth) {
        if (smooth == smooth_) return;
        smooth_ = smooth;
        update();
    }
    bool smooth() const { return smooth_; }

    // fill the window, fitted and centred: full screen only
    void setStretchToFit(bool stretch) {
        if (stretch == stretch_) return;
        stretch_ = stretch;
        applyScale();
        update();
    }

    // where the image lands in the widget
    QRect imageRect() const {
        if (!stretch_) return QRect(QPoint(0, 0), image_.size() * scale_);
        const QSize fitted = image_.size().scaled(size(), Qt::KeepAspectRatio);
        return QRect(QPoint((width() - fitted.width()) / 2,
                            (height() - fitted.height()) / 2),
                     fitted);
    }

    // take a frame; the widget adopts its size
    // a frame with no pixels shows the notice, not stale memory
    void refresh(const DisplayFrame& frame) {
        if (!frame.valid()) { clear(); return; }
        blank_ = false;
        // a resolved 32-bit frame: Format_RGB32
        if (frame.bitsPerPixel == 32) {
            if (unsigned(image_.width()) != frame.width ||
                unsigned(image_.height()) != frame.height ||
                image_.format() != QImage::Format_RGB32) {
                image_ = QImage(int(frame.width), int(frame.height),
                                QImage::Format_RGB32);
                applyScale();
                if (sizeChanged_) sizeChanged_();
            }
            for (int y = 0; y < image_.height(); ++y)
                std::memcpy(image_.scanLine(y),
                            frame.pixels + static_cast<size_t>(y) * frame.bytesPerLine,
                            size_t(frame.width) * 4u);
            update();
            return;
        }
        if (frame.bitsPerPixel > 8) { clear(); return; }

        // with a colour table, through it at every depth; without, 1-bit direct
        const bool indexed = frame.palette != nullptr;
        const QImage::Format want =
            indexed ? QImage::Format_Indexed8 : QImage::Format_Mono;
        if (unsigned(image_.width()) != frame.width ||
            unsigned(image_.height()) != frame.height ||
            image_.format() != want) {
            image_ = QImage(int(frame.width), int(frame.height), want);
            if (!indexed)
                image_.setColorTable({qRgb(255, 255, 255), qRgb(0, 0, 0)});
            image_.fill(0);
            applyScale();
            if (sizeChanged_) sizeChanged_();
        }

        if (!indexed) {
            const unsigned copy =
                std::min<unsigned>(frame.bytesPerLine,
                                   unsigned(image_.bytesPerLine()));
            for (int y = 0; y < image_.height(); ++y)
                std::memcpy(image_.scanLine(y),
                            frame.pixels + static_cast<size_t>(y) *
                                               frame.bytesPerLine,
                            copy);
            update();
            return;
        }

        // the clut is read every frame: software changes it at will
        const unsigned entries = 1u << frame.bitsPerPixel;
        QList<QRgb> colours;
        colours.reserve(int(entries));
        for (unsigned i = 0; i < entries; ++i)
            colours.append(qRgb(frame.palette[i * 3u + 0u],
                                frame.palette[i * 3u + 1u],
                                frame.palette[i * 3u + 2u]));
        image_.setColorTable(colours);

        // pixels are packed most significant first at every depth
        const unsigned depth = frame.bitsPerPixel;
        const unsigned perByte = 8u / depth;
        const unsigned mask = entries - 1u;
        for (int y = 0; y < image_.height(); ++y) {
            const uint8_t* src =
                frame.pixels + static_cast<size_t>(y) * frame.bytesPerLine;
            uint8_t* dst = image_.scanLine(y);
            if (depth == 8u) {
                std::memcpy(dst, src, size_t(frame.width));
                continue;
            }
            for (unsigned x = 0; x < frame.width; ++x) {
                const unsigned shift = (perByte - 1u - (x % perByte)) * depth;
                dst[x] = uint8_t((src[x / perByte] >> shift) & mask);
            }
        }
        update();
    }

    // told when the frame's size changes
    using SizeHandler = std::function<void()>;
    void onSizeChanged(SizeHandler h) { sizeChanged_ = std::move(h); }

    // the frame size the machine is producing
    QSize frameSize() const { return image_.size(); }

    // nothing to show: the notice, on #A5A5A5, no display or powered off
    enum class Notice { NoDisplay, PoweredOff, Welcome };
    void clear(Notice notice = Notice::NoDisplay) {
        image_.fill(0);
        blank_ = true;
        notice_ = notice;
        update();
    }
    bool blank() const { return blank_; }

    // a blank screen of the size the display will be
    void reserve(const QSize& size) {
        if (!blank_ || size.isEmpty() || size == image_.size()) return;
        image_ = QImage(size, QImage::Format_Mono);
        image_.setColorTable({qRgb(255, 255, 255), qRgb(0, 0, 0)});
        image_.fill(0);
        applyScale();
        if (sizeChanged_) sizeChanged_();
        update();
    }

    // a screen without the pointer asks the main one to take it
    void onCaptureRequest(std::function<void()> h) { captureRequest_ = std::move(h); }

    // where pointer input goes
    using MotionHandler = std::function<void(int dx, int dy)>;
    using ButtonHandler = std::function<void(bool down)>;
    using CaptureHandler = std::function<void(bool captured)>;
    void onMotion(MotionHandler h) { motion_ = std::move(h); }
    void onButton(ButtonHandler h) { button_ = std::move(h); }
    void onSecondaryButton(ButtonHandler h) { secondary_ = std::move(h); }
    void onCaptureChanged(CaptureHandler h) { capture_ = std::move(h); }

    bool captured() const { return captured_; }

    // a display with no pointer of its own: a nubus card's
    void setPassive(bool passive) { passive_ = passive; }

    // capture the host pointer: hidden and warped to the centre (IM III)
    void setCaptured(bool captured) {
        if (captured == captured_) return;
        captured_ = captured;
        if (captured_) {
            setCursor(Qt::BlankCursor);
            if (hostMovesPointer()) grabMouse();
            recentre();
        } else {
            if (hostMovesPointer()) releaseMouse();
            unsetCursor();
        }
        haveLast_ = false;
        if (capture_) capture_(captured_);
    }

protected:
    void mouseMoveEvent(QMouseEvent*) override {
        // relative steps from the pointer's place now: a warp queued behind is not travel
        const QPointF pos = QPointF(mapFromGlobal(QCursor::pos()));
        if (!captured_ || !haveLast_) { last_ = pos; haveLast_ = true; return; }
        // each move from the last one seen, so nothing between is lost
        const QPointF delta = pos - last_;
        last_ = pos;
        // travel divided by the scale; the remainder kept for slow movement
        const QRect target = imageRect();
        const double sx = double(target.width()) / image_.width();
        const double sy = double(target.height()) / image_.height();
        pendingX_ += delta.x() / (sx > 0 ? sx : 1.0);
        pendingY_ += delta.y() / (sy > 0 ? sy : 1.0);
        const int dx = int(pendingX_);
        const int dy = int(pendingY_);
        pendingX_ -= dx;
        pendingY_ -= dy;
        if (motion_ && (dx != 0 || dy != 0)) motion_(dx, dy);
        // back to the centre only near the edge: a warp drops what moved meanwhile
        const QRectF inner = QRectF(rect()).adjusted(width() / 4.0, height() / 4.0,
                                                     -width() / 4.0, -height() / 4.0);
        const bool warp = !inner.contains(pos);
        mouseLog("H pos %.2f %.2f delta %.2f %.2f send %d %d%s", pos.x(), pos.y(),
                 delta.x(), delta.y(), dx, dy, warp ? " warp" : "");
        if (warp) recentre();
    }

    void leaveEvent(QEvent*) override { haveLast_ = false; }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::RightButton && captured_ && !passive_ && secondary_) secondary_(true);
        if (event->button() != Qt::LeftButton || passive_) return;
        // a click on an uncaptured window takes the pointer
        if (!captured_) {
            if (captureRequest_) captureRequest_(); else setCaptured(true);
            return;
        }
        if (button_) button_(true);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && captured_ && button_)
            button_(false);
        if (event->button() == Qt::RightButton && secondary_) secondary_(false);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const QRect target = imageRect();
        // the full screen border: black, as an unlit tube
        if (target.size() != size()) {
            painter.fillRect(rect(), Qt::black);
        }
        if (blank_) {
            // the notice at the display's scale, nearest neighbour
            painter.fillRect(rect(), kBlankBackground);
            static const QImage noDisplay(":/messages/warning_1.png");
            static const QImage poweredOff(":/messages/warning_2.png");
            static const QImage welcome(":/messages/welcome.png");
            const QImage& notice = notice_ == Notice::PoweredOff ? poweredOff
                                   : notice_ == Notice::Welcome  ? welcome
                                                                 : noDisplay;
            if (notice.isNull()) return;
            const double factor =
                stretch_ ? double(std::max(1, std::min(width() / notice.width(),
                                                       height() / notice.height())))
                         : scale_;
            QSize want = notice.size() * factor;
            if (want.width() > width() || want.height() > height())
                want = want.scaled(size(), Qt::KeepAspectRatio);
            painter.drawImage(QRect(QPoint((width() - want.width()) / 2,
                                           (height() - want.height()) / 2),
                                    want),
                              notice);
            return;
        }
        painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth_);
        painter.drawImage(target, image_);
    }

private:
    // a fixed size: the display plus its bars; full screen excepted
    void applyScale() {
        if (stretch_) {
            setMinimumSize(1, 1);
            setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            return;
        }
        setFixedSize(image_.size() * scale_);
    }

    QPoint centre() const { return QPoint(width() / 2, height() / 2); }
    // wayland lets no program move or grab the pointer: motion counts only over the window
    static bool hostMovesPointer() {
        return !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
    }

    void recentre() {
        if (hostMovesPointer()) QCursor::setPos(mapToGlobal(centre()));
        // where the host put it, which a fractional dpi can round
        last_ = QPointF(mapFromGlobal(QCursor::pos()));
        haveLast_ = true;
    }

    // what the beam last laid down, as an image
public:
    const QImage& image() const { return image_; }

private:
    QImage image_;
    MotionHandler motion_;
    ButtonHandler button_, secondary_;
    CaptureHandler capture_;
    std::function<void()> captureRequest_;
    SizeHandler sizeChanged_;
    QPointF last_;
    bool haveLast_ = false;
    bool captured_ = false;
    bool passive_ = false;
    double scale_ = 1.0;
    bool smooth_ = false;
    bool stretch_ = false;
    // no frame since the last clear: the notice shows
    bool blank_ = true;
    Notice notice_ = Notice::NoDisplay;
    static constexpr QRgb kBlankBackground = 0xFFA5A5A5u;
    // travel not yet a whole mac pixel
    double pendingX_ = 0.0, pendingY_ = 0.0;
};

// a second screen: a nubus card's, or an external monitor's
// a click takes the pointer for the main screen, which steers it
class CardWindow : public QWidget {
public:
    // title, and the display's resolution for the notice
    CardWindow(QWidget* owner, const QString& title, unsigned slot, const QSize& size,
               std::function<void()> captureRequest)
        : QWidget(owner, Qt::Window), slot_(slot) {
        setWindowTitle(title);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        screen_ = new ScreenWidget(this);
        screen_->onCaptureRequest(std::move(captureRequest));
        layout->addWidget(screen_);
        screen_->onSizeChanged([this] { adjustSize(); });
        screen_->reserve(size.isEmpty() ? QSize(640, 480) : size);
        // the window is the display: 640 x 480 until known
        if (size.isEmpty()) resize(640, 480);
        else adjustSize();
    }
    unsigned slot() const { return slot_; }
    void refresh(const DisplayFrame& frame) { screen_->refresh(frame); }
    void off() { screen_->clear(ScreenWidget::Notice::PoweredOff); }
    void blank() { screen_->clear(); }

private:
    unsigned slot_ = 0;
    ScreenWidget* screen_ = nullptr;
};

}  // namespace
