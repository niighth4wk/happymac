// alsa.hpp - linux sound through alsa, loaded when first used
// references: the ALSA library's PCM interface (alsa-lib, pcm.h)
//
// libasound is opened with dlopen, so building needs no sound headers and a
// computer without alsa runs the machine silent. On a desktop with
// PulseAudio or PipeWire, alsa's default device is routed to it.

#pragma once

#if defined(__linux__)

#include <dlfcn.h>

#include <cerrno>
#include <cstdint>
#include <string>
#include <type_traits>

namespace happymac::alsa {

// alsa-lib's own values (pcm.h)
inline constexpr int kStreamPlayback = 0;
inline constexpr int kStreamCapture = 1;
inline constexpr int kNonBlock = 1;
inline constexpr int kFormatU8 = 1;
inline constexpr int kFormatS16Le = 2;
inline constexpr int kAccessRwInterleaved = 3;

struct Pcm;  // snd_pcm_t, never looked inside

struct Library {
    int (*open)(Pcm**, const char*, int, int) = nullptr;
    int (*setParams)(Pcm*, int, int, unsigned, unsigned, int, unsigned) = nullptr;
    long (*writei)(Pcm*, const void*, unsigned long) = nullptr;
    long (*readi)(Pcm*, void*, unsigned long) = nullptr;
    long (*avail)(Pcm*) = nullptr;
    int (*recover)(Pcm*, int, int) = nullptr;
    int (*drop)(Pcm*) = nullptr;
    int (*prepare)(Pcm*) = nullptr;
    int (*start)(Pcm*) = nullptr;
    int (*close)(Pcm*) = nullptr;
    const char* (*strerror)(int) = nullptr;
    bool loaded = false;
};

// the library, or null when this computer has none
inline const Library* library() {
    static Library lib = [] {
        Library l;
        void* handle = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!handle) return l;
        auto get = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(handle, name));
            return fn != nullptr;
        };
        l.loaded = get(l.open, "snd_pcm_open") && get(l.setParams, "snd_pcm_set_params") &&
                   get(l.writei, "snd_pcm_writei") && get(l.readi, "snd_pcm_readi") &&
                   get(l.avail, "snd_pcm_avail_update") && get(l.recover, "snd_pcm_recover") &&
                   get(l.drop, "snd_pcm_drop") && get(l.prepare, "snd_pcm_prepare") &&
                   get(l.start, "snd_pcm_start") && get(l.close, "snd_pcm_close") &&
                   get(l.strerror, "snd_strerror");
        return l;
    }();
    return lib.loaded ? &lib : nullptr;
}

// a device at rate, or null with why; latency in microseconds
inline Pcm* openPcm(int stream, int format, unsigned channels, unsigned rate, unsigned latencyUs,
                    std::string& why) {
    const Library* lib = library();
    if (!lib) {
        why = "the ALSA library (libasound.so.2) is not installed";
        return nullptr;
    }
    Pcm* pcm = nullptr;
    int err = lib->open(&pcm, "default", stream, kNonBlock);
    if (err < 0) {
        why = lib->strerror(err);
        return nullptr;
    }
    // alsa resamples the machine's own rate to what the device takes
    err = lib->setParams(pcm, format, kAccessRwInterleaved, channels, rate, 1, latencyUs);
    if (err < 0) {
        why = lib->strerror(err);
        lib->close(pcm);
        return nullptr;
    }
    return pcm;
}

}  // namespace happymac::alsa

#endif
