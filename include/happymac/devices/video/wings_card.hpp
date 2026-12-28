// wings_card.hpp - the power macintosh g3's audio/video personality card: what it adds to the audio-only one
// references: Wings ERS version 1.0 (February 1997); Mac OS 8.1's digitizer (the scaler's address)

#pragma once

#include "happymac/devices/video/mach64.hpp"
#include "happymac/devices/video/saa7110.hpp"
#include "happymac/devices/video/saa7140.hpp"

namespace happymac {

// the decoder's picture goes through the scaler to the graphics chip's video port
class WingsCard : public Mach64::VideoPort {
public:
    // --- the scaler's port pins (ERS pp. 9 to 11, 15) ---
    static constexpr uint8_t kAudioSource = 0x03;  // 0 dav, 1 tuner, 2 the video jacks, 3 the internal cd
    static constexpr uint8_t kMicrophoneFlat = 1u << 2, kNoBoseModule = 1u << 3;
    static constexpr double kMicrophoneGain = 15.848931924611135;  // 24 dB

    // the ers has the scaler at $70; Mac OS finds it at $72
    WingsCard(Signal& data, Signal& clock) : decoder_(data, clock), scaler_(data, clock, Saa7140::kAddressHigh) {
        scaler_.setPins(0x0F);  // no bose module; the rest pulled up
    }

    Saa7110& decoder() { return decoder_; }
    Saa7140& scaler() { return scaler_; }
    void reset() {
        decoder_.reset();
        scaler_.reset();
    }

    // --- the analog routing ahead of the codec ---
    bool cdHeard() const { return (scaler_.ports() & kAudioSource) == 3; }
    double microphoneGain() const {
        const uint8_t p = scaler_.ports();
        return !(p & 1) ? 0 : p & kMicrophoneFlat ? 1 : kMicrophoneGain;
    }

    // --- the video port: the scaler's vram port ---
    // the graphics chip's even fields are the scaler's odd ones: Mac OS lets only those out and keeps only those
    bool sending(bool odd) const override {
        return decoder_.sending() && scaler_.passes(!odd) && scaler_.sendsDecoder(!odd);
    }
    bool sixtyHz() const override { return decoder_.sixtyHz(); }
    unsigned pixels(bool odd) const override { return scaler_.pixels(!odd); }
    unsigned lines(bool odd) const override { return scaler_.lines(!odd); }
    void line(bool odd, unsigned number, VideoLine& to) override {
        scaler_.line(!odd, number, [this, odd](unsigned from, VideoLine& in) {
            // past the picture the decoder gives black
            const unsigned first = kLinesToPicture[decoder_.sixtyHz()];
            decoder_.line(!odd, from >= first ? from - first : ~0u, in);
        }, to);
    }

private:
    // from the vertical sync to the first line with a picture, where Mac OS starts the scaler's window: 50, 60 Hz
    static constexpr unsigned kLinesToPicture[2] = {23, 19};

    Saa7110 decoder_;
    Saa7140 scaler_;
};

}  // namespace happymac
