// speaker.hpp - the host's sound output
// references: Inside Macintosh Vol III ch. 2 (the sound generator)

#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#endif
#include "alsa.hpp"

#include "happymac/devices/sound/classic_sound.hpp"
#include "happymac/core/log.hpp"

namespace happymac {

// the machine's samples as they are, 16-bit stereo with the byte on top;
// a mono source plays on both sides
// a ring of small buffers, one frame of machine time each
class Speaker {
public:
    // one buffer per frame: 370 samples, about 16.6 ms
    static constexpr unsigned kSamplesPerBuffer = ClassicSound::kWordsPerFrame;
    // eight buffers, about 130 ms: late-tolerant, not laggy
    static constexpr unsigned kBuffers = 8;
    // past this samples are dropped, not delayed
    static constexpr size_t kMaxQueued = kSamplesPerBuffer * kBuffers;

    ~Speaker() { close(); }

    // open the host output at the machine's rate; never fatal
    bool open(unsigned sampleRate) {
        close();
        rate_ = sampleRate;
#ifdef _WIN32
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = kChannels;
        format.nSamplesPerSec = sampleRate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = kChannels * sizeof(int16_t);
        format.nAvgBytesPerSec = sampleRate * kChannels * sizeof(int16_t);
        format.cbSize = 0;
        if (waveOutOpen(&device_, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) !=
            MMSYSERR_NOERROR) {
            device_ = nullptr;
            Log::info("sound", "No audio output device; the machine will be "
                               "silent");
            return false;
        }
        storage_.assign(kBuffers, std::vector<int16_t>(kSamplesPerBuffer * kChannels, 0));
        headers_.assign(kBuffers, WAVEHDR{});
        for (unsigned i = 0; i < kBuffers; ++i) {
            headers_[i].lpData = reinterpret_cast<LPSTR>(storage_[i].data());
            headers_[i].dwBufferLength = kSamplesPerBuffer * kChannels * sizeof(int16_t);
            waveOutPrepareHeader(device_, &headers_[i], sizeof(WAVEHDR));
            headers_[i].dwFlags |= WHDR_DONE;  // free to fill
        }
        char detail[96];
        std::snprintf(detail, sizeof detail,
                      "Speaker open at %u Hz, 16-bit stereo", sampleRate);
        Log::info("sound", detail);
        return true;
#elif defined(__linux__)
        std::string why;
        // eight buffers' worth of latency, as on windows
        const unsigned latencyUs = unsigned(1000000ull * kSamplesPerBuffer * kBuffers / sampleRate);
        pcm_ = alsa::openPcm(alsa::kStreamPlayback, alsa::kFormatS16Le, kChannels, sampleRate,
                             latencyUs, why);
        if (!pcm_) {
            Log::info("sound", "No audio output (" + why + "); the machine will be silent");
            return false;
        }
        buffer_.assign(kSamplesPerBuffer * kChannels, 0);
        char detail[96];
        std::snprintf(detail, sizeof detail, "Speaker open at %u Hz, 16-bit stereo (ALSA)", sampleRate);
        Log::info("sound", detail);
        return true;
#else
        Log::info("sound", "No audio output on this platform");
        return false;
#endif
    }

    void close() {
#ifdef _WIN32
        if (!device_) return;
        waveOutReset(device_);
        for (WAVEHDR& header : headers_)
            waveOutUnprepareHeader(device_, &header, sizeof(WAVEHDR));
        waveOutClose(device_);
        device_ = nullptr;
        headers_.clear();
        storage_.clear();
#elif defined(__linux__)
        if (pcm_) {
            alsa::library()->drop(pcm_);
            alsa::library()->close(pcm_);
            pcm_ = nullptr;
        }
#endif
        pending_.clear();
    }

    bool isOpen() const {
#ifdef _WIN32
        return device_ != nullptr;
#elif defined(__linux__)
        return pcm_ != nullptr;
#else
        return false;
#endif
    }

    // muting drops samples after the generator; the machine cannot tell
    void setMuted(bool muted) {
        if (muted_ == muted) return;
        muted_ = muted;
#ifdef _WIN32
        if (device_) {
            if (muted_) waveOutReset(device_);  // drop what is already queued
            for (WAVEHDR& header : headers_) header.dwFlags |= WHDR_DONE;
        }
#elif defined(__linux__)
        // drop what is already queued, ready to play again
        if (pcm_ && muted_) {
            alsa::library()->drop(pcm_);
            alsa::library()->prepare(pcm_);
        }
#endif
        pending_.clear();
    }
    bool muted() const { return muted_; }

    // one 8-bit sample, in the top byte
    void push(uint8_t level) {
        push16(int16_t((int(level) - ClassicSound::kRest) * 256));
    }

    // one 16-bit sample: cd audio mixed after the chip
    void push16(int16_t level) { pushStereo16(level, level); }

    // one 8-bit sample per side
    void pushStereo(uint8_t left, uint8_t right) {
        pushStereo16(int16_t((int(left) - ClassicSound::kRest) * 256),
                     int16_t((int(right) - ClassicSound::kRest) * 256));
    }

    // one 16-bit sample per side
    void pushStereo16(int16_t left, int16_t right) {
        if (muted_ || !isOpen()) return;
        pending_.push_back({left, right});
        // falling behind drops the oldest, to stay with the picture
        while (pending_.size() > kMaxQueued) {
            pending_.pop_front();
            ++dropped_;
        }
    }

    // hand whole buffers to the host; once per slice
    void flush() {
#ifdef _WIN32
        if (muted_ || !device_) return;
        for (unsigned i = 0; i < headers_.size(); ++i) {
            if (pending_.size() < kSamplesPerBuffer) return;
            if (!(headers_[i].dwFlags & WHDR_DONE)) continue;
            for (unsigned s = 0; s < kSamplesPerBuffer; ++s) {
                storage_[i][kChannels * s] = pending_.front().left;
                storage_[i][kChannels * s + 1] = pending_.front().right;
                pending_.pop_front();
            }
            headers_[i].dwFlags &= ~WHDR_DONE;
            headers_[i].dwBufferLength = kSamplesPerBuffer * kChannels * sizeof(int16_t);
            if (waveOutWrite(device_, &headers_[i], sizeof(WAVEHDR)) !=
                MMSYSERR_NOERROR)
                headers_[i].dwFlags |= WHDR_DONE;
            else
                ++delivered_;
        }
#elif defined(__linux__)
        if (muted_ || !pcm_) return;
        const alsa::Library* lib = alsa::library();
        while (pending_.size() >= kSamplesPerBuffer) {
            long room = lib->avail(pcm_);
            if (room < 0) {
                // an underrun: start again from here
                if (lib->recover(pcm_, int(room), 1) < 0) return;
                continue;
            }
            if (room < long(kSamplesPerBuffer)) return;
            for (unsigned s = 0; s < kSamplesPerBuffer; ++s) {
                buffer_[kChannels * s] = pending_.front().left;
                buffer_[kChannels * s + 1] = pending_.front().right;
                pending_.pop_front();
            }
            const long wrote = lib->writei(pcm_, buffer_.data(), kSamplesPerBuffer);
            if (wrote < 0 && wrote != -EAGAIN) lib->recover(pcm_, int(wrote), 1);
            if (wrote > 0) ++delivered_;
        }
#endif
    }

    unsigned sampleRate() const { return rate_; }
    unsigned long long dropped() const { return dropped_; }
    // buffers handed to the host
    unsigned long long delivered() const { return delivered_; }

private:
    static constexpr unsigned kChannels = 2;
    struct Frame { int16_t left, right; };
    std::deque<Frame> pending_;
    bool muted_ = false;
    unsigned rate_ = 0;
    unsigned long long dropped_ = 0;
    unsigned long long delivered_ = 0;
#ifdef _WIN32
    HWAVEOUT device_ = nullptr;
    std::vector<WAVEHDR> headers_;
    std::vector<std::vector<int16_t>> storage_;
#elif defined(__linux__)
    alsa::Pcm* pcm_ = nullptr;
    std::vector<int16_t> buffer_;
#endif
};

}  // namespace happymac
