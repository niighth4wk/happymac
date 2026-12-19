// pangola.hpp - pangola, the powerbook 165c/180c video bridge, slot $C
// references: PowerBook 165c and 180c Developer Notes; WD90C26A data book 6.4.1.1; the 165c declaration ROM

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"
#include "happymac/devices/video/wd90c26.hpp"

namespace happymac {

// pangola bridges the 68030 and the wd90c26a, packing pixels
// +$40 0000 + port: the controller's i/o ports
// +$80 0000: control; bits 6-5 depth, bit 0 reset
// +$00 0000: the frame buffer through the packing
// +$FF 8000: the 32 KB declaration rom; the rest bus-errors
class Pangola : public Device {
public:
    static constexpr Address kFrameBufferWindow = 0x100000;
    static constexpr Address kIoBase = 0x400000;
    static constexpr Address kIoBytes = 0x10000;
    static constexpr Address kControl = 0x800000;
    static constexpr Address kSecondRegister = 0x840000;
    static constexpr Address kRegisterSelect = 0xFC0000;
    static constexpr size_t kDeclarationRomBytes = 32u * 1024u;  // "32K x 8-bit"
    static constexpr Address kDeclarationRomBase = 0x1000000 - kDeclarationRomBytes;
    // control register fields
    static constexpr uint16_t kControllerReset = 0x0001;
    static constexpr unsigned kDepthShift = 5;
    static constexpr uint16_t kDepthMask = 0x0060;

    explicit Pangola(Wd90c26& controller) : wd_(controller), rom_(kDeclarationRomBytes, 0xFF) {}

    // declaration rom image; unprogrammed bytes read $FF
    void fitDeclarationRom(std::vector<uint8_t> image) {
        rom_.assign(kDeclarationRomBytes, 0xFF);
        if (image.size() > kDeclarationRomBytes)
            image.erase(image.begin(), image.end() - kDeclarationRomBytes);
        std::copy(image.begin(), image.end(), rom_.end() - image.size());
        romFitted_ = !image.empty();
    }
    bool declarationRomFitted() const { return romFitted_; }

    const std::string& name() const override { return name_; }

    using Device::reset;  // the base reset(bool) stays visible
    // board reset clears registers and resets the controller
    void reset() {
        wd_.setReset(true);
        control_ = 0;
        second_ = 0;
        wd_.setReset(false);
    }

    // depth pangola packs for
    unsigned bitsPerPixel() const { return 8u >> ((control_ & kDepthMask) >> kDepthShift); }
    uint16_t control() const { return control_; }
    uint16_t secondRegister() const { return second_; }

    void access(BusCycle& c, Address a) override;

private:
    bool readFrameBuffer(Address offset, uint8_t& value);
    void writeFrameBuffer(Address offset, uint8_t value);
    void writeControl(uint16_t value);

    std::string name_ = "Pangola (slot $C)";
    Wd90c26& wd_;
    std::vector<uint8_t> rom_;
    bool romFitted_ = false;
    uint16_t control_ = 0;
    uint16_t second_ = 0;
};

}  // namespace happymac
