// host_video.cpp - this computer's pictures, movies and cameras as a television signal
// references: ITU-R BT.601 (levels and colour matrix); SMPTE 170M (the order of a frame's fields);
// Microsoft Media Foundation (the source reader)

#include "happymac/devices/video/host_video.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#endif

namespace happymac {

// --- a frame on the raster ---

namespace {

// what one raster position takes from the picture along one axis
struct Taps {
    unsigned first = 0;
    std::vector<float> weights;
};

// a triangle as wide as the reduction, so nothing finer than the raster is left
std::vector<Taps> tapsFor(unsigned from, unsigned to) {
    std::vector<Taps> all(to);
    const double scale = double(from) / to, reach = std::max(1.0, scale);
    for (unsigned i = 0; i < to; ++i) {
        const double centre = (i + 0.5) * scale - 0.5;
        // the triangle is zero at its ends
        const int first = std::max(0, int(std::floor(centre - reach)) + 1);
        const int last = std::min(int(from) - 1, int(std::ceil(centre + reach)) - 1);
        double sum = 0;
        std::vector<double> w;
        for (int k = first; k <= last; ++k) {
            w.push_back(std::max(0.0, 1 - std::abs(k - centre) / reach));
            sum += w.back();
        }
        all[i].first = unsigned(first);
        for (double x : w) all[i].weights.push_back(float(x / sum));
    }
    return all;
}

}  // namespace

VideoRaster VideoRaster::fit(bool sixtyHz, const uint8_t* rows, ptrdiff_t stride, unsigned width, unsigned height,
                             double aspect) {
    VideoRaster r;
    r.width = sixtyHz ? 640 : 768;
    r.height = sixtyHz ? 480 : 576;
    r.y.assign(size_t(r.width) * r.height, 16);
    r.u.assign(r.y.size(), 0);
    r.v.assign(r.y.size(), 0);
    if (!width || !height || !(aspect > 0)) return r;
    const double screen = double(r.width) / r.height;
    const unsigned w = std::clamp(unsigned(std::lround(aspect < screen ? r.height * aspect : r.width)), 1u, r.width);
    const unsigned h = std::clamp(unsigned(std::lround(aspect > screen ? r.width / aspect : r.height)), 1u, r.height);
    const unsigned left = (r.width - w) / 2, top = (r.height - h) / 2;

    // down first, whole rows at a time, then across; 12 fraction bits
    const std::vector<Taps> across = tapsFor(width, w), down = tapsFor(height, h);
    const size_t bytes = size_t(width) * 4;
    std::vector<uint32_t> sum(bytes);
    for (unsigned row = 0; row < h; ++row) {
        std::fill(sum.begin(), sum.end(), 0u);
        const Taps& t = down[row];
        for (size_t k = 0; k < t.weights.size(); ++k) {
            const uint8_t* from = rows + ptrdiff_t(t.first + k) * stride;
            const uint32_t weight = uint32_t(t.weights[k] * 4096 + 0.5f);
            for (size_t x = 0; x < bytes; ++x) sum[x] += weight * from[x];
        }
        size_t at = size_t(top + row) * r.width + left;
        for (const Taps& a : across) {
            float blue = 0, green = 0, red = 0;
            const uint32_t* q = &sum[size_t(a.first) * 4];
            for (float weight : a.weights) {
                blue += weight * float(q[0]);
                green += weight * float(q[1]);
                red += weight * float(q[2]);
                q += 4;
            }
            blue /= 4096, green /= 4096, red /= 4096;
            // the offsets keep the sums positive, so cutting off rounds
            r.y[at] = uint8_t(16.5f + 0.25679f * red + 0.50413f * green + 0.09791f * blue);
            r.u[at] = int8_t(int(128.5f - 0.14822f * red - 0.29099f * green + 0.43922f * blue) - 128);
            r.v[at] = int8_t(int(128.5f + 0.43922f * red - 0.36779f * green - 0.07143f * blue) - 128);
            ++at;
        }
    }
    return r;
}

void RasterSource::line(bool odd, unsigned number, unsigned pixels, VideoLine& to) {
    // a new field: the frame of this moment, whole
    if (!started_ || odd != odd_ || number <= last_) shown_ = frame();
    started_ = true;
    odd_ = odd;
    last_ = number;
    // the odd field's first line is the frame's first
    const unsigned row = number * 2 + (odd ? 0 : 1);
    const bool black = !shown_ || row >= shown_->height;
    for (unsigned x = 0; x < pixels; ++x) {
        const size_t at = black ? 0 : size_t(row) * shown_->width + size_t(x) * shown_->width / pixels;
        to.y[x] = black ? uint8_t(16) : shown_->y[at];
        to.u[x] = black ? int8_t(0) : shown_->u[at];
        to.v[x] = black ? int8_t(0) : shown_->v[at];
    }
}

// --- the reading thread ---

namespace {
// frames read ahead of the machine
constexpr size_t kAhead = 6;
// a gap in the asking longer than this holds the movie
constexpr double kHold = 0.5;
// how long a machine waits for a frame the movie has not reached
constexpr auto kLateFrame = std::chrono::milliseconds(500);
}  // namespace

struct HostVideo::Shared {
    struct Frame {
        double at;
        std::shared_ptr<const VideoRaster> raster;
    };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Frame> frames;
    std::string error;
    State state = State::Opening;
    bool stop = false, done = false;
    bool sixtyHz = true, live = false;

    void fail(const std::string& why) {
        std::lock_guard<std::mutex> hold(mutex);
        if (state != State::Failed) error = why;
        state = State::Failed;
        changed.notify_all();
    }
    // false when the thread should end
    bool give(double at, VideoRaster&& raster) {
        auto made = std::make_shared<const VideoRaster>(std::move(raster));
        std::unique_lock<std::mutex> hold(mutex);
        // a camera's frame replaces the one before it
        if (live) frames.clear();
        else changed.wait(hold, [&] { return stop || frames.size() < kAhead; });
        if (stop) return false;
        frames.push_back({at, std::move(made)});
        state = State::Playing;
        changed.notify_all();
        return true;
    }
};

HostVideo::HostVideo(bool sixtyHz, bool live, const std::string& what, std::function<double()> seconds)
    : RasterSource(sixtyHz), shared_(std::make_shared<Shared>()), seconds_(std::move(seconds)) {
    shared_->sixtyHz = sixtyHz;
    shared_->live = live;
    std::thread(read, shared_, what).detach();
}

std::unique_ptr<HostVideo> HostVideo::movie(bool sixtyHz, const std::string& path, std::function<double()> seconds) {
    return std::unique_ptr<HostVideo>(new HostVideo(sixtyHz, false, path, std::move(seconds)));
}
std::unique_ptr<HostVideo> HostVideo::camera(bool sixtyHz, const std::string& id) {
    return std::unique_ptr<HostVideo>(new HostVideo(sixtyHz, true, id, nullptr));
}

// a driver that never answers must not hold the window, so the wait has an end
HostVideo::~HostVideo() {
    std::unique_lock<std::mutex> hold(shared_->mutex);
    shared_->stop = true;
    shared_->changed.notify_all();
    shared_->changed.wait_for(hold, std::chrono::seconds(2), [&] { return shared_->done; });
}

HostVideo::State HostVideo::state() const {
    std::lock_guard<std::mutex> hold(shared_->mutex);
    return shared_->state;
}
std::string HostVideo::error() const {
    std::lock_guard<std::mutex> hold(shared_->mutex);
    return shared_->error;
}
bool HostVideo::waitUntilPlaying(double hostSeconds) {
    std::unique_lock<std::mutex> hold(shared_->mutex);
    shared_->changed.wait_for(hold, std::chrono::duration<double>(hostSeconds),
                              [&] { return shared_->state != State::Opening; });
    return shared_->state == State::Playing;
}

std::shared_ptr<const VideoRaster> HostVideo::frame() {
    std::unique_lock<std::mutex> hold(shared_->mutex);
    auto& frames = shared_->frames;
    if (shared_->live) return frames.empty() ? nullptr : frames.back().raster;
    if (shared_->state == State::Opening) return nullptr;
    // the movie moves on only while something watches it
    const double now = seconds_ ? seconds_() : 0;
    const double passed = asked_ ? now - lastAsked_ : 0;
    if (passed > 0 && passed < kHold) position_ += passed;
    lastAsked_ = now;
    asked_ = true;
    // the frame on show is the last one due
    const auto due = [&] {
        while (frames.size() > 1 && frames[1].at <= position_) {
            frames.pop_front();
            shared_->changed.notify_all();
        }
        return frames.size() > 1 || shared_->state == State::Failed || shared_->done;
    };
    if (!due()) shared_->changed.wait_for(hold, kLateFrame, due);
    return frames.empty() ? nullptr : frames.front().raster;
}

// --- windows: media foundation ---

#ifdef _WIN32

namespace {

template <class T>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    void reset() {
        if (p_) p_->Release();
        p_ = nullptr;
    }
    T** out() {
        reset();
        return &p_;
    }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T* p_ = nullptr;
};

// loaded when first used: some editions of windows come without it
struct MediaFoundation {
    decltype(&MFStartup) startup = nullptr;
    decltype(&MFShutdown) shutdown = nullptr;
    decltype(&MFCreateAttributes) createAttributes = nullptr;
    decltype(&MFCreateMediaType) createMediaType = nullptr;
    decltype(&MFEnumDeviceSources) enumDeviceSources = nullptr;
    decltype(&MFCreateSourceReaderFromURL) readerFromUrl = nullptr;
    decltype(&MFCreateSourceReaderFromMediaSource) readerFromSource = nullptr;
    bool ready = false;

    MediaFoundation() {
        const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE mf = LoadLibraryExW(L"mf.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE reader = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!plat || !mf || !reader) return;
        find(plat, "MFStartup", startup);
        find(plat, "MFShutdown", shutdown);
        find(plat, "MFCreateAttributes", createAttributes);
        find(plat, "MFCreateMediaType", createMediaType);
        find(mf, "MFEnumDeviceSources", enumDeviceSources);
        find(reader, "MFCreateSourceReaderFromURL", readerFromUrl);
        find(reader, "MFCreateSourceReaderFromMediaSource", readerFromSource);
        ready = startup && shutdown && createAttributes && createMediaType && enumDeviceSources && readerFromUrl &&
                readerFromSource;
    }
    template <class F>
    static void find(HMODULE from, const char* name, F& to) {
        to = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(from, name)));
    }
};
MediaFoundation& media() {
    static MediaFoundation m;
    return m;
}

// com and media foundation, for one thread's use
class Session {
public:
    Session() {
        com_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        started_ = media().ready && SUCCEEDED(media().startup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~Session() {
        if (started_) media().shutdown();
        if (com_) CoUninitialize();
    }
    explicit operator bool() const { return started_; }

private:
    bool com_ = false, started_ = false;
};

std::wstring wide(const std::string& s) {
    std::wstring w(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}
std::string narrow(const wchar_t* s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    std::string to(size_t(std::max(n, 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, to.data(), n, nullptr, nullptr);
    to.resize(to.size() - 1);
    return to;
}

constexpr DWORD kVideoStream = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

// the computer's cameras, each given to `each` until it returns false
template <class Each>
void forEachCamera(Each each) {
    Com<IMFAttributes> want;
    if (FAILED(media().createAttributes(want.out(), 1))) return;
    want->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** found = nullptr;
    UINT32 count = 0;
    if (FAILED(media().enumDeviceSources(want.get(), &found, &count))) return;
    bool more = true;
    for (UINT32 i = 0; i < count; ++i) {
        const auto text = [&](const GUID& key) {
            wchar_t* s = nullptr;
            UINT32 n = 0;
            std::string to;
            if (SUCCEEDED(found[i]->GetAllocatedString(key, &s, &n))) to = narrow(s);
            CoTaskMemFree(s);
            return to;
        };
        if (more)
            more = each(HostVideo::Camera{text(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK),
                                          text(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME)},
                        found[i]);
        found[i]->Release();
    }
    CoTaskMemFree(found);
}

// the camera's format nearest the raster: enough lines, enough frames, no more
void chooseCameraFormat(IMFSourceReader* reader, unsigned lines) {
    double best = -1e9;
    DWORD chosen = 0;
    for (DWORD i = 0;; ++i) {
        Com<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(kVideoStream, i, type.out()))) break;
        UINT64 size = 0, rate = 0;
        type->GetUINT64(MF_MT_FRAME_SIZE, &size);
        type->GetUINT64(MF_MT_FRAME_RATE, &rate);
        const double height = double(size & 0xFFFFFFFF);
        const double hz = (rate & 0xFFFFFFFF) ? double(rate >> 32) / double(rate & 0xFFFFFFFF) : 0;
        const double score = -std::abs(height - lines) / lines - (height < lines ? 1 : 0) - (hz < 24 ? 4 : 0);
        if (score > best) best = score, chosen = i;
    }
    Com<IMFMediaType> type;
    if (SUCCEEDED(reader->GetNativeMediaType(kVideoStream, chosen, type.out())))
        reader->SetCurrentMediaType(kVideoStream, nullptr, type.get());
}

struct Format {
    unsigned width = 0, height = 0;  // as stored
    unsigned left = 0, top = 0, shownWidth = 0, shownHeight = 0;
    LONG stride = 0;
    double aspect = 0;
};

Format formatOf(IMFSourceReader* reader) {
    Format f;
    Com<IMFMediaType> type;
    if (FAILED(reader->GetCurrentMediaType(kVideoStream, type.out()))) return f;
    UINT64 size = 0, pixel = 0;
    type->GetUINT64(MF_MT_FRAME_SIZE, &size);
    f.width = unsigned(size >> 32);
    f.height = unsigned(size & 0xFFFFFFFF);
    UINT32 stride = 0;
    f.stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? LONG(INT32(stride)) : LONG(f.width * 4);
    double shape = 1;
    if (SUCCEEDED(type->GetUINT64(MF_MT_PIXEL_ASPECT_RATIO, &pixel)) && (pixel >> 32) && (pixel & 0xFFFFFFFF))
        shape = double(pixel >> 32) / double(pixel & 0xFFFFFFFF);
    // decoders store whole blocks; the aperture says which part is the picture
    f.shownWidth = f.width;
    f.shownHeight = f.height;
    MFVideoArea area{};
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area,
                                nullptr)) &&
        area.OffsetX.value >= 0 && area.OffsetY.value >= 0 && area.Area.cx > 0 && area.Area.cy > 0 &&
        area.OffsetX.value + area.Area.cx <= LONG(f.width) && area.OffsetY.value + area.Area.cy <= LONG(f.height)) {
        f.left = unsigned(area.OffsetX.value);
        f.top = unsigned(area.OffsetY.value);
        f.shownWidth = unsigned(area.Area.cx);
        f.shownHeight = unsigned(area.Area.cy);
    }
    f.aspect = f.shownHeight ? f.shownWidth * shape / f.shownHeight : 0;
    return f;
}

bool rasterOf(IMFSample* sample, const Format& f, bool sixtyHz, VideoRaster& to) {
    Com<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(buffer.out()))) return false;
    BYTE* bytes = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&bytes, nullptr, &length))) return false;
    const size_t pitch = size_t(std::abs(f.stride));
    const bool whole = f.width && pitch >= size_t(f.width) * 4 && length >= pitch * f.height;
    // a negative stride stores the bottom row first
    if (whole) {
        const uint8_t* first = f.stride < 0 ? bytes + pitch * (f.height - 1) : bytes;
        to = VideoRaster::fit(sixtyHz, first + ptrdiff_t(f.top) * f.stride + size_t(f.left) * 4, f.stride,
                              f.shownWidth, f.shownHeight, f.aspect);
    }
    buffer->Unlock();
    return whole;
}

}  // namespace

bool HostVideo::supported() { return true; }

std::vector<HostVideo::Camera> HostVideo::cameras() {
    std::vector<Camera> all;
    // on a thread of its own: the caller's may be set up for windows' other com model
    std::thread([&] {
        const Session session;
        if (session) forEachCamera([&](const Camera& c, IMFActivate*) { return all.push_back(c), true; });
    }).join();
    return all;
}

void HostVideo::read(std::shared_ptr<Shared> shared, std::string what) {
    const auto play = [&] {
        const Session session;
        if (!session) return shared->fail("Windows' Media Foundation is not installed");
        Com<IMFAttributes> options;
        if (FAILED(media().createAttributes(options.out(), 1))) return shared->fail("out of memory");
        options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

        Com<IMFMediaSource> source;
        Com<IMFSourceReader> reader;
        // the camera is let go when this ends
        struct Close {
            Com<IMFMediaSource>& source;
            ~Close() {
                if (source) source->Shutdown();
            }
        } close{source};
        if (shared->live) {
            bool found = false;
            forEachCamera([&](const Camera& c, IMFActivate* activate) {
                if (c.id != what) return true;
                found = true;
                activate->ActivateObject(IID_IMFMediaSource, reinterpret_cast<void**>(source.out()));
                return false;
            });
            if (!found) return shared->fail("the camera is not connected");
            if (!source || FAILED(media().readerFromSource(source.get(), options.get(), reader.out())))
                return shared->fail("the camera could not be opened; another program may be using it, or "
                                    "Windows' privacy settings may keep it from this one");
            chooseCameraFormat(reader.get(), shared->sixtyHz ? 480 : 576);
        } else if (GetFileAttributesW(wide(what).c_str()) == INVALID_FILE_ATTRIBUTES) {
            return shared->fail("the file was not found");
        } else if (FAILED(media().readerFromUrl(wide(what).c_str(), options.get(), reader.out()))) {
            return shared->fail("Windows cannot read this file as a movie");
        }
        reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        Com<IMFMediaType> rgb;
        if (FAILED(reader->SetStreamSelection(kVideoStream, TRUE)))
            return shared->fail("the file has no picture");
        if (FAILED(media().createMediaType(rgb.out()))) return shared->fail("out of memory");
        rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        if (FAILED(reader->SetCurrentMediaType(kVideoStream, nullptr, rgb.get())))
            return shared->fail("Windows has no decoder for its pictures");

        Format format = formatOf(reader.get());
        // each time round, the movie's times go on from the last
        double base = 0, first = 0, end = 0;
        bool any = false;
        for (;;) {
            DWORD flags = 0;
            LONGLONG stamp = 0;
            Com<IMFSample> sample;
            const HRESULT result =
                reader->ReadSample(kVideoStream, 0, nullptr, &flags, &stamp, sample.out());
            {
                std::lock_guard<std::mutex> hold(shared->mutex);
                if (shared->stop) return;
            }
            if (FAILED(result) || (flags & MF_SOURCE_READERF_ERROR))
                return shared->fail(shared->live ? "the camera stopped" : "the movie could not be read further");
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) format = formatOf(reader.get());
            if (sample) {
                VideoRaster raster;
                if (!rasterOf(sample.get(), format, shared->sixtyHz, raster))
                    return shared->fail("its pictures are in a form this program cannot use");
                LONGLONG lasts = 0;
                if (FAILED(sample->GetSampleDuration(&lasts)) || lasts <= 0) lasts = 333667;
                // media foundation's unit is 100 ns
                if (!any) first = double(stamp) / 1e7;
                const double at = base + double(stamp) / 1e7 - first;
                end = std::max(end, at + double(lasts) / 1e7);
                any = true;
                if (!shared->give(at, std::move(raster))) return;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (shared->live) return shared->fail("the camera stopped");
                if (!any) return shared->fail("the file has no pictures");
                any = false;
                base = end;
                PROPVARIANT start;
                PropVariantInit(&start);
                start.vt = VT_I8;
                start.hVal.QuadPart = 0;
                if (FAILED(reader->SetCurrentPosition(GUID{}, start)))
                    return shared->fail("the movie could not be started again");
            }
        }
    };
    play();
    std::lock_guard<std::mutex> hold(shared->mutex);
    shared->done = true;
    shared->changed.notify_all();
}

#else

// --- elsewhere: pictures only ---

bool HostVideo::supported() { return false; }
std::vector<HostVideo::Camera> HostVideo::cameras() { return {}; }
void HostVideo::read(std::shared_ptr<Shared> shared, std::string) {
    shared->fail("movies and cameras are read only on Windows");
    std::lock_guard<std::mutex> hold(shared->mutex);
    shared->done = true;
    shared->changed.notify_all();
}

#endif

}  // namespace happymac
