// ohare.hpp - o'hare, grand central's successor with ide, its own scc, mesh and swim iii
// references: Heathrow ERS 0.3 ("ERS"; a superset, "based on the O'Hare ERS v0.2") ch. 3, 4, 7;
//             ROM 6F5724C0 (its cold start and device tree); Power Macintosh 5400 Developer Note ch. 2

#pragma once

#include <cstdint>
#include <functional>

#include "happymac/devices/controllers/grand_central.hpp"

namespace happymac {

class OHare : public GrandCentral {
public:
    // --- past grand central's map (ERS table 7; the rom's device tree) ---
    static constexpr unsigned kIde0Window = 0x10, kIde1Window = 0x11;  // $20000, $21000
    static constexpr unsigned kNvramWindow = 0x50, kNvramWindows = 0x20;  // $60000 to $7FFFF
    // interrupt bits of its own (ERS 7.2.1)
    enum OwnSource : unsigned { kAnyButton = 11, kMeshInterrupt = 12, kIde0Interrupt = 13, kIde1Interrupt = 14 };

    // --- entry systems functions, ids and feature control ($30, $34, $38) ---
    static constexpr uint32_t kEntrySystems = 0x30, kIds = 0x34, kFeatureControl = 0x38;
    // the feature control bits that act here (ERS table 8)
    static constexpr uint32_t kIde0Enable = 1u << 5, kIde0ResetHigh = 1u << 6, kIoBusEnable = 1u << 8,
                              kIde1Enable = 1u << 3, kPwmEnable = 1u << 17, kButtonsEnable = 1u << 18, kSccReset = 1u << 0;
    // ERS's default, less what heathrow added; ide 0 starts in reset
    static constexpr uint32_t kFeatureDefault = 0x000AFE02;
    // the ids register's outputs; each field's three inputs are bits 4-6
    static constexpr uint32_t kIdOutputs = 0x0F0F0F0F, kIdInputs = 0x70707070,
                              kCpuId3 = 1u << 7;  // read only, pulled up (ERS 4.2; schematic 051-0577 sheet 21)
    static constexpr unsigned kButtons = 4;

    OHare() : OHare(kKind, kFeatureDefault) {}

    void reset() override {
        GrandCentral::reset();
        resetOwn();
    }
    // the features changed: ide's reset and enables are the board's to follow
    void onFeatures(std::function<void(uint32_t)> f) { features_ = std::move(f); }
    uint32_t featureControl() const { return control_; }

    // --- the front panel (ERS 4.3.1, 4.3.2) ---
    // a low pin sets its bit, again after a clear while held (the rom's handler debounces by that)
    void pressButton(unsigned n, bool down) {
        const uint32_t bit = 1u << n;
        if (down && !(held_ & bit) && (control_ & kButtonsEnable)) pressed_ |= bit;
        held_ = down ? held_ | bit : held_ & ~bit;
        updateButtons();
    }
    // duty cycles, 0 to 255; off with the counter stopped
    unsigned brightness() const { return control_ & kPwmEnable ? pwm_ >> 24 : 0; }
    unsigned contrast() const { return control_ & kPwmEnable ? pwm_ >> 16 & 0xFF : 0; }

    // the powerbooks' scsi link mode pin, read at its feature bit: low with a disk adapter on the port
    // (the 3400 rom's 'sdm ' selector, $FFEFFF9C)
    static constexpr uint32_t kScsiLinkMode = 1u << 21;
    void attachLinkMode() { linkModeFitted_ = linkMode_ = true; }
    void setLinkMode(bool level) { linkMode_ = level; }

    // --- the powerbooks' media bay (3400 DN ch. 4; ROM 276EC1F1's media-bay node) ---
    static constexpr uint32_t kBayPowerOff = 1u << 1, kBayPciEnable = 1u << 2, kBayFloppyEnable = 1u << 4,
                              kBayResetHigh = 1u << 7;
    static constexpr unsigned kBayIdShift = 12;  // DEV_ID(2-0) at the second id field's inputs
    // a module out turns its enables off
    void clearFeatures(uint32_t bits) {
        control_ &= ~bits;
        updateButtons();
        if (features_) features_(control_);
    }

    // the id pins' levels with nothing on them: pulled up, but where the board grounds one
    void groundIds(uint32_t pins) { groundedIds_ = pins & (kIdInputs | kCpuId3); }

    // the external monitor's sense lines, the third id field's (the 3400 rom's .Display_Video_Apple_Hooper):
    // the lines' levels, given a bit for each line the chip does not drive low
    static constexpr unsigned kMonitorIdShift = 20;
    void attachMonitorSense(std::function<uint8_t(uint8_t released)> f) { monitorSense_ = std::move(f); }

protected:
    static constexpr uint32_t kOHareChannels = 1u << kScsi0 | 1u << kFloppy | 1u << kSccATransmit | 1u << kSccAReceive |
                                               1u << kSccBTransmit | 1u << kSccBReceive | 1u << kAudioOut | 1u << kAudioIn |
                                               1u << kIde0 | 1u << kIde1;
    // a successor's own identity and feature control default
    OHare(const Kind& kind, uint32_t featureDefault) : GrandCentral(kind), featureDefault_(featureDefault) { resetOwn(); }

    std::string describeOther() const override {
        char line[80];
        std::snprintf(line, sizeof line, "\n    panel $%08X: brightness $%02X, contrast $%02X", unsigned(pwm_), brightness(), contrast());
        return line;
    }
    uint32_t readOther(uint32_t reg) const override {
        switch (reg) {
            case kEntrySystems: return pwm_ | buttons();
            case kIds: return idOutputs_ | ((kCpuId3 | kIdInputs) & ~groundedIds_ & ~drivenLow() & ~monitorLow());
            case kFeatureControl:
                return linkModeFitted_ ? (control_ & ~kScsiLinkMode) | (linkMode_ ? kScsiLinkMode : 0) : control_;
            default: return 0;
        }
    }
    bool writeOther(uint32_t reg, uint32_t v, uint32_t lanes) override {
        switch (reg) {
            case kEntrySystems:
                pwm_ = (pwm_ & ~lanes) | (v & lanes & 0xFFFFFF00);
                // bit 7 clear: a one clears its button
                if ((lanes & 0xFF) == 0xFF) pressed_ = v & 0x80 ? pressed_ | (v & 0xF) : pressed_ & ~v;
                updateButtons();
                return true;
            case kIds:
                idOutputs_ = (idOutputs_ & ~lanes) | (v & lanes & kIdOutputs);
                return true;
            case kFeatureControl:
                control_ = (control_ & ~lanes) | (v & lanes);
                updateButtons();
                if (features_) features_(control_);
                return true;
            default: return false;
        }
    }

private:
    static constexpr uint32_t kIdentityOHare = 0x0007106B, kRevisionOHare = 2;  // a powerbook g3's device tree
    // no ethernet and no second scsi; mesh on the first channel
    static constexpr Kind kKind{"O'Hare", kIdentityOHare, kClass | kRevisionOHare, 0x80000,
                                kOHareChannels, 0xE1};

    void resetOwn() {
        pwm_ = 0x0000FF00;  // the fan full on, the screen dark
        pressed_ = idOutputs_ = 0;
        control_ = featureDefault_;
        updateButtons();
        if (features_) features_(control_);
    }
    // a pin whose output is enabled and low reads low (ERS 4.2)
    uint32_t drivenLow() const {
        const uint32_t high = (idOutputs_ >> 3 & 0x01010101u) * 7u;
        return (idOutputs_ & 0x07070707u & ~high) << 4;
    }
    uint32_t monitorLow() const {
        if (!monitorSense_) return 0;
        const uint8_t released = uint8_t(~drivenLow() >> kMonitorIdShift & 7);
        return uint32_t(~monitorSense_(released) & 7) << kMonitorIdShift;
    }
    uint32_t buttons() const { return pressed_ | (control_ & kButtonsEnable ? held_ : 0); }
    void updateButtons() { setSource(kAnyButton, buttons() != 0); }

    uint32_t pwm_ = 0, pressed_ = 0, held_ = 0, idOutputs_ = 0, groundedIds_ = 0, control_ = 0;
    uint32_t featureDefault_;
    bool linkModeFitted_ = false, linkMode_ = false;
    std::function<void(uint32_t)> features_;
    std::function<uint8_t(uint8_t)> monitorSense_;
};

}  // namespace happymac
