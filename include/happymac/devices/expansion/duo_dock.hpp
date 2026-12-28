// duo_dock.hpp - the macintosh duo dock
// references: PowerBook Duo 210 and 230 Developer Note ch. 8, 14, app. A; Duo Dock declaration ROM; Designing Cards and Drivers 3rd ed. ch. 7

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "happymac/core/address_decoder.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/video/external_video_controller.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// the duo dock on the 152-pin connector
// registers derived from its declaration rom's code:
// docking handler: scc $FEE0 8000, scsi $FEE0 2000
// vsc bits: $FEE0 0000 lock, $0003 eject, $0021 power
// video as the powerbook 160's controller
// slot c and d interrupts at $FEE0 0002-0003
class DuoDock {
public:
    static constexpr size_t kRomBytes = 128u * 1024u;
    // 128 KB rom ending at $FEFF FFFF
    static constexpr Address kRomBase = 0xFEFE0000u;

    // $FEE0 0000 bit 2: the key, clear while locked
    static constexpr Address kLockRegister = 0x000;
    static constexpr uint8_t kUnlockedBit = 0x04;
    // $FEE0 0003 bit 2: eject, latched; 1 clears
    static constexpr Address kEjectRegister = 0x003;
    static constexpr uint8_t kEjectBit = 0x04;
    // $FEE0 0002 bits 3-4: slots c and d, low asking
    static constexpr uint8_t kSlotCLine = 0x08, kSlotDLine = 0x10;

    explicit DuoDock(Machine& machine) : video_(machine) {
        video_.readFilter = [this](Address a, uint8_t v) { return readFilter(a, v); };
        video_.writeObserver = [this](Address a, uint8_t v) { writeObserver(a, v); };
        video_.setSlotLines(kSlotCLine | kSlotDLine, 0);
        video_.answerForBothBanks();
    }

    // dock the duo with this rom; once, before attach
    void fit(std::vector<uint8_t> rom) {
        rom_.program(std::move(rom));
        fitted_ = true;
    }
    bool fitted() const { return fitted_; }
    // the optional vram simm
    void fitVramSimm(bool fitted) { video_.fitSecondBank(fitted); }

    // the 68882 socket, on the duo's own bus
    void fitFpu(bool fitted) { fpuFitted_ = fitted; }
    bool fpuFitted() const { return fpuFitted_; }
    Mc68881& fpu() { return fpu_; }

    // the dock's devices on the duo's bus
    // register windows ignore A23-A20 (DCD 3e ch. 7)
    void attach(AddressDecoder& d) {
        auto rule = [&](const char* name, Address base, Address significant, Address select,
                        Device* device, unsigned portBytes, Address deviceOffset = 0) {
            DecodeRule r;
            r.name = name;
            r.deviceOffset = deviceOffset;
            r.significant = significant;
            r.match = base;
            r.select = select;
            r.modes = MapMode::Any;
            r.device = device;
            r.portBytes = portBytes;
            d.addRule(r);
        };
        rule("Duo Dock declaration ROM", kRomBase, ~Address(kRomBytes - 1),
             Address(kRomBytes - 1), &rom_, 0);
        rule("Video RAM (slot E)", ExternalVideoController::kVideoRamBase,
             ~Address(video_.decodedVideoRam() - 1), Address(video_.decodedVideoRam() - 1),
             &video_.videoRam(), 0);
        // the scc, as the duo's combo lays it out
        rule("SCC (Duo Dock)", kSccBase & ~kIgnoredLines, 0xFFFFE000u & ~kIgnoredLines,
             kSccSelect, &scc_, 1);
        // the scsi 53c80, laid out as the duo's combo
        rule("SCSI (Duo Dock)", kScsiBase & ~kIgnoredLines, 0xFFFFE000u & ~kIgnoredLines,
             kScsiSelect, &scsi_, 1);
        rule("SCSI pseudo-DMA (Duo Dock)", kScsiDmaBase & ~kIgnoredLines,
             0xFFFFE000u & ~kIgnoredLines, kScsiSelect, &scsi_, 1, kScsiDack);
        rule("SCSI handshake (Duo Dock)", kScsiHandshakeBase & ~kIgnoredLines,
             0xFFFFE000u & ~kIgnoredLines, kScsiSelect, &scsi_, 1, kScsiDack);
        rule("Video controller (control)",
             (ExternalVideoController::kRegisterBase | ExternalVideoController::kControlOffset) &
                 ~kIgnoredLines,
             0xFFFFE000u & ~kIgnoredLines, Address(ExternalVideoController::kControlBytes - 1),
             &video_.control(), 1);
        rule("Video controller", ExternalVideoController::kRegisterBase & ~kIgnoredLines,
             0xFFFF0000u & ~kIgnoredLines, Address(ExternalVideoController::kRegisterBytes - 1),
             &video_.registers(), 1);
    }
    // A23-A20, not decoded by the register windows
    static constexpr Address kIgnoredLines = 0x00F00000u;
    static constexpr Address kSccBase = 0xFEE08000u;
    static constexpr Address kSccSelect = 0x0007u;
    static constexpr Address kScsiBase = 0xFEE02000u, kScsiDmaBase = 0xFEE04000u,
                             kScsiHandshakeBase = 0xFEE06000u;
    static constexpr Address kScsiSelect = 0x0270u, kScsiDack = 0x0200u;

    // the dock's scsi bus
    ScsiBus& scsiBus() { return scsiBus_; }
    void attachScsi(Scheduler& scheduler, const MasterClock& clock, Tick byteTime) {
        scsiBus_.useScheduler(scheduler, byteTime);
        scsiBus_.useClock(clock);
    }

    // the dock's scc, on the duo's clock and interrupt
    Scc& scc() { return scc_; }
    void attachScc(Scheduler& scheduler, const MasterClock& clock, Signal& interrupt) {
        scc_.attachInterrupt(interrupt);
        scc_.attachClock(scheduler, clock);
    }
    void reset() {
        scc_.reset(true);
        scc_.reset(false);
        scsi_.reset(true);
        scsi_.reset(false);
        // the socket's /I/O RST
        if (fpuFitted_) fpu_.reset();
        // the vsc on the same reset
        video_.reset();
    }

    ExternalVideoController& video() { return video_; }
    const ExternalVideoController& video() const { return video_; }

    // the key: locked or not
    void setLocked(bool locked) { locked_ = locked; }
    // eject button, latched until cleared
    void pressEject() { ejectLatched_ = true; }
    // power planes switched on ($21)
    uint8_t powerPlanes() const { return powerPlanes_; }

private:
    uint8_t readFilter(Address a, uint8_t v) const {
        if (a == kLockRegister) v = uint8_t((v & ~kUnlockedBit) | (locked_ ? 0u : kUnlockedBit));
        if (a == kEjectRegister) v = uint8_t((v & ~kEjectBit) | (ejectLatched_ ? kEjectBit : 0u));
        return v;
    }
    void writeObserver(Address a, uint8_t v) {
        if (a == kEjectRegister && (v & kEjectBit)) ejectLatched_ = false;
        if (a == kPowerRegister) powerPlanes_ = v;
    }
    static constexpr Address kPowerRegister = 0x021;

    Rom rom_{"Duo Dock declaration ROM", {}};
    ExternalVideoController video_;
    Scc scc_{"SCC (Duo Dock)", 1};
    ScsiBus scsiBus_;
    Ncr5380 scsi_{"SCSI (Duo Dock)", scsiBus_, 4, 9};
    Mc68881 fpu_{Mc68881::Variant::Mc68882};
    bool fpuFitted_ = false;
    bool fitted_ = false;
    bool locked_ = false;
    bool ejectLatched_ = false;
    uint8_t powerPlanes_ = 0;
};

}  // namespace happymac
