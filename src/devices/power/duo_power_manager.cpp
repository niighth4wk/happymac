// duo_power_manager.cpp - the powerbook duo's 68hc05 power manager
// references: PowerBook Duo 210/230 Developer Note; M68HC05 Technical Book; GMFH ch. 8; Duo ROM's BORG image

#include "happymac/core/developer.hpp"
#include "happymac/devices/power/duo_power_manager.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <initializer_list>
#include <string>
#include <utility>

namespace happymac {

namespace {

// the mask rom, an experimental fiction in the image's idiom
// reset starts a running image, else powers up and loads one
// $FE00 low power polls the image each second or key
struct Segment { uint16_t at; std::initializer_list<uint8_t> bytes; };
const Segment kMaskRom[] = {
    {0xFE00, {
        0x9B,                    // lowpower: SEI
        0x1D, 0x07,              // BCLR6 $07               ; the slow clock, as the image's $96B3
        0x17, 0x07,              // BCLR3 $07
        0x4F,                    // lp_loop: CLRA
        0xC7, 0x0F, 0xF0,        // STA $0FF0               ; the COP
        0x0C, 0x0D, 0x05,        // BRSET6 $0D,lp_call      ; a second has passed
        0x0E, 0x0F, 0x02,        // BRSET7 $0F,lp_call      ; a key
        0x20, 0xF4,              // BRA lp_loop
        0xCD, 0x80, 0x08,        // lp_call: JSR $8008      ; the image decides; RTS = stay down
        0x1D, 0x0D,              // BCLR6 $0D               ; that second is dealt with
        0x3D, 0x0F,              // TST $0F                 ; clear the key flag, as the image's $873C
        0x3D, 0x02,              // TST $02
        0x1D, 0x07,              // BCLR6 $07               ; the slow clock again
        0x17, 0x07,              // BCLR3 $07
        0x20, 0xE5,              // BRA lp_loop
    }},
    {0xFEC1, {
        0xCC, 0xFF, 0x3A,        // powerkey: JMP reset
    }},
    {0xFF22, {
        0xA6, 0x81,              // download: LDA #$81      ; RTS after the store
        0xB7, 0x44,              // STA $44
        0xCD, 0xFF, 0xBC,        // dl_loop: JSR xfer       ; the next byte
        0xBD, 0x41,              // JSR $41                 ; stored
        0x4F,                    // CLRA
        0xC7, 0x0F, 0xF0,        // STA $0FF0               ; the COP
        0x3C, 0x43,              // INC $43
        0x26, 0xF3,              // BNE dl_loop
        0x3C, 0x42,              // INC $42
        0x26, 0xEF,              // BNE dl_loop             ; until the address passes $FFFF
        0xCC, 0x80, 0x05,        // JMP $8005               ; the image's cold start
        0x9C,                    // reset: RSP
        0x9B,                    // SEI
        0xB6, 0x91,              // LDA $91                 ; the image's own "running" mark
        0xA1, 0x62,              // CMP #$62
        0x26, 0x03,              // BNE rs_cold
        0xCC, 0x80, 0x05,        // JMP $8005
        0x1D, 0x07,              // rs_cold: BCLR6 $07      ; the fast clock: the image's $9695 with $1F
        0x17, 0x07,              // BCLR3 $07
        0xA6, 0x1F,              // LDA #$1F
        0xB7, 0x07,              // STA $07
        0xA6, 0x05,              // LDA #$05
        0xCD, 0xFF, 0xCE,        // JSR delay
        0x19, 0x07,              // BCLR4 $07
        0xA6, 0x03,              // LDA #$03
        0xCD, 0xFF, 0xCE,        // JSR delay
        0x1C, 0x07,              // BSET6 $07
        0x4F,                    // rs_key: CLRA
        0xC7, 0x0F, 0xF0,        // STA $0FF0               ; the COP
        0x0A, 0x00, 0xF9,        // BRSET5 $00,rs_key       ; the power key, port A bit 5 (the image's $934A)
        0x12, 0x2A,              // BSET1 $2A               ; power the system in the image's order ($9D74)
        0x12, 0x2B,              // BSET1 $2B
        0x11, 0x22,              // BCLR0 $22
        0x10, 0x23,              // BSET0 $23
        0x1B, 0x24,              // BCLR5 $24
        0x1A, 0x25,              // BSET5 $25
        0x12, 0x22,              // BSET1 $22
        0x12, 0x23,              // BSET1 $23
        0x07, 0x24, 0xFD,        // rs_good: BRCLR3 $24,rs_good ; power good ($9D8E)
        0x13, 0x23,              // BCLR1 $23
        0x14, 0x21,              // BSET2 $21               ; MSCRESET* an output, as the mask ROM's $FE4F
        0x14, 0x20,              // BSET2 $20               ; the processor's reset released (the mask ROM's $FEF2)
        0x1C, 0x26,              // BSET6 $26               ; acknowledge idle
        0x16, 0x26,              // BSET3 $26
        0x16, 0x27,              // BSET3 $27
        0x14, 0x22,              // BSET2 $22               ; the interrupt idle ($9DBF)
        0x14, 0x23,              // BSET2 $23
        0xA6, 0x5C,              // LDA #$5C                ; the SPI, as the image's $8141
        0xB7, 0x0A,              // STA $0A
        0x4F,                    // serve: CLRA
        0xC7, 0x0F, 0xF0,        // STA $0FF0               ; the COP
        0x0C, 0x22, 0xF9,        // BRSET6 $22,serve        ; a command
        0xCD, 0xFF, 0xBC,        // JSR xfer
        0xA1, 0xE2,              // CMP #$E2
        0x27, 0x1F,              // BEQ sv_status
        0xA1, 0xE1,              // CMP #$E1
        0x26, 0xEE,              // BNE serve
        0x5F,                    // CLRX
        0xCD, 0xFF, 0xBC,        // sv_tag: JSR xfer
        0xD1, 0xFF, 0xD7,        // CMP tag,X
        0x26, 0xE5,              // BNE serve
        0x5C,                    // INCX
        0xA3, 0x04,              // CPX #$04
        0x26, 0xF3,              // BNE sv_tag
        0xA6, 0xC7,              // LDA #$C7                ; STA $8000, as the image's $977F
        0xB7, 0x41,              // STA $41
        0xA6, 0x80,              // LDA #$80
        0xB7, 0x42,              // STA $42
        0x3F, 0x43,              // CLR $43
        0xCC, 0xFF, 0x22,        // JMP download
        0x4F,                    // sv_status: CLRA         ; not running: anything but $62
        0xCD, 0xFF, 0xBC,        // JSR xfer
        0x20, 0xCD,              // BRA serve
        0x0C, 0x22, 0xFD,        // xfer: BRSET6 $22,xfer   ; the image's $961F, interrupts left alone
        0xB7, 0x0C,              // STA $0C
        0x1D, 0x26,              // BCLR6 $26
        0x0F, 0x0B, 0xFD,        // xf_done: BRCLR7 $0B,xf_done
        0xB6, 0x0C,              // LDA $0C
        0x0D, 0x22, 0xFD,        // xf_up: BRCLR6 $22,xf_up
        0x1C, 0x26,              // BSET6 $26
        0x81,                    // RTS
        0xAE, 0x3C,              // delay: LDX #$3C         ; the image's $96AA
        0x5A,                    // dl_x: DECX
        0x26, 0xFD,              // BNE dl_x
        0x4A,                    // DECA
        0x26, 0xF8,              // BNE delay
        0x81,                    // RTS
        0x42, 0x4F, 0x52, 0x47,  // tag: FCB 'B','O','R','G'
        0x80,                    // ignore: RTI
    }},
    {0xFFF0, {
        0xFF, 0xDB, 0xFF, 0xDB, 0xFF, 0xDB,  // the mask ROM's vectors: ignore
        0xFF, 0xDB, 0xFF, 0xDB, 0xFF, 0xDB,
        0xFF, 0xDB,                          // SWI: ignore
        0xFF, 0x3A,                          // reset
    }},
};

std::array<uint8_t, 0x200> buildMaskRom() {
    std::array<uint8_t, 0x200> rom{};
    for (const Segment& s : kMaskRom) {
        uint16_t a = s.at;
        for (uint8_t b : s.bytes) rom[a++ - DuoPowerManager::kMaskRomBase] = b;
    }
    return rom;
}

const std::array<uint8_t, 0x200>& maskRom() {
    static const std::array<uint8_t, 0x200> rom = buildMaskRom();
    return rom;
}

// the resident-program fiction starts $8005 instead of serving
std::array<uint8_t, 0x200> buildResidentMaskRom() {
    std::array<uint8_t, 0x200> rom = buildMaskRom();
    // spi setup, then serve
    static constexpr uint8_t kServe[] = {0xA6, 0x5C, 0xB7, 0x0A, 0x4F, 0xC7, 0x0F, 0xF0};
    for (size_t i = 0; i + sizeof kServe <= rom.size(); ++i) {
        if (!std::equal(std::begin(kServe), std::end(kServe), rom.begin() + long(i))) continue;
        rom[i + 4] = 0xCC;   // JMP $8005
        rom[i + 5] = 0x80;
        rom[i + 6] = 0x05;
        return rom;
    }
    return rom;
}

const std::array<uint8_t, 0x200>& residentMaskRom() {
    static const std::array<uint8_t, 0x200> rom = buildResidentMaskRom();
    return rom;
}

}  // namespace

DuoPowerManager::DuoPowerManager() : sram_(kSramBytes, 0) {
    cpu_.setMemory(kRegisterTop, kRamTop, ram_.data(), true);
    cpu_.setMemory(kSramBase, kMaskRomBase, sram_.data(), true);
}

bool DuoPowerManager::fitMaskRom(const std::vector<uint8_t>& image) {
    std::array<uint8_t, 0x200> rom{};
    if (image.size() != rom.size()) return false;
    std::copy(image.begin(), image.end(), rom.begin());
    fittedMaskRom_ = rom;
    return true;
}

bool DuoPowerManager::loadResidentProgram(const std::vector<uint8_t>& image) {
    if (image.size() != kSramBytes) return false;
    std::copy(image.begin(), image.end(), sram_.begin());
    residentProgram_ = true;
    return true;
}

void DuoPowerManager::reset() {
    settle();
    // reset clears the ddrs; $1C bit 7 gives the mask rom vectors
    ddr_.fill(0);
    irqLatched_ = false;
    clock_ = 0;
    timers_ = 0;
    keyWake_ = 0;
    control_ = kMaskRomVectorsBit;
    spiControl_ = 0;
    spiStatus_ = 0;
    spiEdge_ = 0;
    if (scheduler_) scheduler_->cancel(spiEvent_);
    adcControl_ = 0;
    copPhase_ = 0;
    adbControl_ = 0;
    adbStatus_ = 0;
    adbTxFull_ = false;
    adbPhase_ = AdbPhase::Idle;
    ++adbGeneration_;
    if (scheduler_) {
        scheduler_->cancel(adbEvent_);
        scheduler_->cancel(adbTimeout_);
        scheduler_->cancel(adbResetEvent_);
    }
    adbPull(false);
    for (unsigned p = 0; p < kPorts; ++p) drive(p);
    if (pins_.serialClock) pins_.serialClock(true);
    cpu_.reset();
}

uint8_t DuoPowerManager::read(uint16_t a) {
    if (a < kRegisterTop) return readRegister(static_cast<uint8_t>(a));
    if (a < kRamTop) return ram_[a - kRegisterTop];
    if (a >= kMaskRomBase) {
        // $1C bit 7 maps the mask rom over the sram: every image sets it before a jump there
        if (maskRomVectors() || a >= kSwiVector)
            return (fittedMaskRom_ ? *fittedMaskRom_
                    : residentProgram_ ? residentMaskRom() : maskRom())[a - kMaskRomBase];
    }
    if (a >= kSramBase) return sram_[a - kSramBase];
    // $0400-$7FFF: nothing fitted, reads high
    if (unknownHook_) unknownHook_(a, false, 0xFF, cpu_.registers().pc);
    return 0xFF;
}

void DuoPowerManager::write(uint16_t a, uint8_t v) {
    if (a < kRegisterTop) { writeRegister(static_cast<uint8_t>(a), v); return; }
    if (a < kRamTop) { ram_[a - kRegisterTop] = v; return; }
    if (a >= kSramBase) { sram_[a - kSramBase] = v; return; }
    if (a == kCop) { copPhase_ = 0 - owed_; return; }
    if (unknownHook_) unknownHook_(a, true, v, cpu_.registers().pc);
}

uint8_t DuoPowerManager::readRegister(uint8_t r) {
    auto portIndex = [](uint8_t reg) -> int {
        if (reg <= 0x02) return reg;
        if (reg == 0x03) return kD;
        if (reg >= kPortPairs && reg < kPortPairs + 12 && !(reg & 1)) return kE + (reg - kPortPairs) / 2;
        return -1;
    };
    if (const int p = portIndex(r); p >= 0) {
        // outputs read the latch, inputs the pin (K3 7.3.1)
        const uint8_t pins = pins_.portLevel ? kept([&] { return pins_.portLevel(unsigned(p)); }) : 0xFF;
        const uint8_t out = static_cast<uint8_t>(ddr_[p] | fixedOutputs_[p]);
        const uint8_t v = static_cast<uint8_t>((latch_[p] & out) | (pins & ~out));
        if (r == 0x02 && (keyWake_ & kKeyFlag) && keyFlagRead_) {
            keyWake_ = static_cast<uint8_t>(keyWake_ & ~kKeyFlag);
            keyFlagRead_ = false;
        }
        return v;
    }
    if (r >= 0x04 && r <= 0x06) return ddr_[r - 4];
    if (r >= kPortPairs && r < kPortPairs + 12) return ddr_[kE + (r - kPortPairs) / 2];
    switch (r) {
    case kClock: return clock_;
    case kSpiControl: return spiControl_;
    case kSpiStatus:
        spiStatusRead_ = (spiStatus_ & kSpiDone) != 0;
        return spiStatus_;
    case kSpiData:
        // SPIF clears by status read then data access
        if (spiStatusRead_) { spiStatus_ = static_cast<uint8_t>(spiStatus_ & ~kSpiDone); spiStatusRead_ = false; }
        return spiIn_;
    case kTimers: return timers_;
    case kKeyWake:
        keyFlagRead_ = (keyWake_ & kKeyFlag) != 0;
        return keyWake_;
    case kControl: return control_;
    case kTrackball:
        return static_cast<uint8_t>((trackballControl_ & ~kTrackballButtonUp) |
                                    (trackballButton_ ? 0 : kTrackballButtonUp));
    case kTrackballX: case kTrackballY: {
        // a read takes the signed count
        int& count = r == kTrackballX ? trackballX_ : trackballY_;
        const int v = count < -128 ? -128 : count > 127 ? 127 : count;
        count = 0;
        return static_cast<uint8_t>(v);
    }
    case kAdbControl: return adbControl_;
    case kAdbStatus:
        return static_cast<uint8_t>((adbStatus_ & ~kAdbTxEmpty) | (adbTxFull_ ? 0 : kAdbTxEmpty));
    case kAdbData:
        // reading the received byte empties it
        adbStatus_ = static_cast<uint8_t>(adbStatus_ & ~kAdbRxFull);
        return adbRx_;
    case kAdcResult: return adcResult_;
    case kAdcControl: return adcControl_;
    case kChargerControl: case kChargerLevel: return registers_[r];
    case kSeconds: case kSeconds + 1: case kSeconds + 2: case kSeconds + 3:
        return static_cast<uint8_t>(seconds_ >> (8 * (3 - (r - kSeconds))));
    case kMoreInputs:
        if (pins_.moreInputs) return kept([&] { return pins_.moreInputs(); });
        [[fallthrough]];
    default:
        if (unknownHook_) unknownHook_(r, false, registers_[r], cpu_.registers().pc);
        return registers_[r];
    }
}

void DuoPowerManager::writeRegister(uint8_t r, uint8_t v) {
    if (r <= 0x02) { latch_[r] = v; drive(r); return; }
    if (r >= 0x04 && r <= 0x06) { ddr_[r - 4] = v; drive(r - 4); return; }
    if (r >= kPortPairs && r < kPortPairs + 12) {
        const unsigned p = kE + (r - kPortPairs) / 2;
        if (r & 1) ddr_[p] = v; else latch_[p] = v;
        drive(p);
        return;
    }
    switch (r) {
    case kClock: clock_ = v; return;
    case kSpiControl: spiControl_ = v; return;
    case kSpiStatus: return;
    case kSpiData:
        if (spiStatusRead_) { spiStatus_ = static_cast<uint8_t>(spiStatus_ & ~kSpiDone); spiStatusRead_ = false; }
        spiOut_ = v;
        startTransfer();
        return;
    case kTimers: {
        // flags clear by writing 0
        const uint8_t flags = kTimerFlag | kSecondFlag;
        timers_ = static_cast<uint8_t>((v & ~flags) | (timers_ & v & flags));
        return;
    }
    case kKeyWake: {
        keyWake_ = static_cast<uint8_t>((v & ~kKeyFlag) | (keyWake_ & kKeyFlag));
        pinsChanged();
        return;
    }
    case kControl: control_ = v; return;
    case kTrackball: trackballControl_ = v; return;
    case kTrackballX: case kTrackballY: return;
    case kAdbControl: {
        // global reset: timed here for 3 ms, then cleared
        const bool start = (v & kAdbReset) && !(adbControl_ & kAdbReset);
        adbControl_ = v;
        if (start && adbPhase_ == AdbPhase::Idle && scheduler_) {
            adbPull(true);
            scheduler_->cancel(adbResetEvent_);
            adbResetEvent_ = scheduler_->scheduleQuietAfter(
                microseconds(kAdbGlobalResetUs),
                [this] {
                    settle();
                    adbControl_ = static_cast<uint8_t>(adbControl_ & ~kAdbReset);
                    if (adbPhase_ == AdbPhase::Idle) adbPull(false);
                },
                "Duo Power Manager ADB reset");
        }
        return;
    }
    case kAdbStatus: {
        // no answer and service request clear by writing 0
        const uint8_t clearable = kAdbNoAnswer | kAdbServiceRequest;
        adbStatus_ = static_cast<uint8_t>(adbStatus_ & (v | ~clearable));
        return;
    }
    case kAdbData: adbWriteData(v); return;
    case kChargerControl: case kChargerLevel:
        registers_[r] = v;
        if (pins_.charger) pins_.charger(registers_[kChargerControl], registers_[kChargerLevel]);
        return;
    case kAdcControl:
        adcControl_ = static_cast<uint8_t>(v & ~kAdcDone);
        if (v & kAdcStart) {
            // conversion done at once
            adcResult_ = pins_.analog ? pins_.analog(v & kAdcChannel) : 0x80;
            adcControl_ = static_cast<uint8_t>(adcControl_ | kAdcDone);
        }
        return;
    case kSeconds: case kSeconds + 1: case kSeconds + 2: case kSeconds + 3: {
        const unsigned shift = 8 * (3 - (r - kSeconds));
        seconds_ = (seconds_ & ~(0xFFu << shift)) | (uint32_t(v) << shift);
        return;
    }
    default:
        if (unknownHook_) unknownHook_(r, true, v, cpu_.registers().pc);
        registers_[r] = v;
        return;
    }
}

void DuoPowerManager::drive(unsigned p) {
    if (!pins_.portDriven) return;
    const uint8_t out = static_cast<uint8_t>(ddr_[p] | fixedOutputs_[p]);
    // its events are quiet: a drive that changes is what the board can see
    const uint32_t now = uint32_t(out) << 8 | latch_[p];
    if (now != driven_[p] && scheduler_) scheduler_->noteSeen();
    driven_[p] = now;
    pins_.portDriven(p, out, latch_[p]);
}

void DuoPowerManager::pinsChanged() {
    settle();
    // key wake: a low on ports A or B sets bit 7
    if (keyWake_ & kKeyLatch) {
        const uint8_t a = pins_.portLevel ? pins_.portLevel(kA) : 0xFF;
        const uint8_t b = pins_.portLevel ? pins_.portLevel(kB) : 0xFF;
        const uint8_t inA = static_cast<uint8_t>(a | ddr_[kA]);
        const uint8_t inB = static_cast<uint8_t>(b | ddr_[kB]);
        if (inA != 0xFF || inB != 0xFF) keyWake_ = static_cast<uint8_t>(keyWake_ | kKeyFlag);
    }
    // irq is negative-edge sensitive; an edge latches
    const bool level = irqPinHigh();
    if (irqLevel_ && !level) irqLatched_ = true;
    irqLevel_ = level;
}

void DuoPowerManager::startTransfer() {
    if (!(spiControl_ & kSpiEnable) || !(spiControl_ & kSpiMaster)) return;
    if (spiEdge_) return;                         // a write collision: ignored
    spiEdge_ = 1;
    spiIn_ = 0;
    transferEdge();
}

void DuoPowerManager::transferEdge() {
    settle();
    // spi mode $5C: change on fall, sample on rise
    const unsigned bit = (spiEdge_ - 1) / 2;
    if (spiEdge_ & 1) {
        if (pins_.serialDataOut) pins_.serialDataOut(((spiOut_ << bit) & 0x80u) != 0);
        if (pins_.serialClock) pins_.serialClock(false);
    } else {
        if (pins_.serialClock) pins_.serialClock(true);
        const bool in = pins_.serialDataIn ? pins_.serialDataIn() : true;
        spiIn_ = static_cast<uint8_t>((spiIn_ << 1) | (in ? 1u : 0u));
    }
    if (spiEdge_ == 16) {
        spiEdge_ = 0;
        spiStatus_ = static_cast<uint8_t>(spiStatus_ | kSpiDone);
        return;
    }
    ++spiEdge_;
    if (!scheduler_) return;
    const uint64_t unit = fastClock() ? 1u : kSlowCycle;
    spiEvent_ = scheduler_->scheduleAfter(ticksPerFastCycle_ * unit, [this] { transferEdge(); },
                                          "Duo Power Manager SPI");
}

void DuoPowerManager::advance(uint64_t fastCycles) {
    // the second counts the crystal
    secondPhase_ += fastCycles;
    while (secondPhase_ >= kFastHz) {
        secondPhase_ -= kFastHz;
        timers_ = static_cast<uint8_t>(timers_ | kSecondFlag);
        ++seconds_;
    }
    turnBall(ballX_, trackballX_, fastCycles);
    turnBall(ballY_, trackballY_, fastCycles);
    timerPhase_ += fastCycles;
    while (timerPhase_ >= kTimerPeriod) {
        timerPhase_ -= kTimerPeriod;
        timers_ = static_cast<uint8_t>(timers_ | kTimerFlag);
    }
    copPhase_ += fastCycles;
    if (copPhase_ >= kCopTimeout) {
        ++copResets_;
        reset();
    }
}

namespace {

// instrument: HAPPYMAC_PMGR_TRACE branch trace from reset
void armBranchTrace(M68hc05& cpu, bool atPowerOn) {
    const char* path = developerSetting("HAPPYMAC_PMGR_TRACE");
    if (!path) return;
    static const bool tail = developerSetting("HAPPYMAC_PMGR_TRACE_TAIL") != nullptr;
    if (atPowerOn && !tail) return;
    static FILE* out = std::fopen(path, "w");
    static const std::string file = path;
    if (!out) return;
    std::fprintf(out, atPowerOn ? "--- power on\n" : "--- RESET released\n");
    auto last = std::make_shared<uint16_t>(0xFFFF);
    auto lines = std::make_shared<unsigned>(0);
    cpu.onInstruction([last, lines](uint16_t pc) {
        if (tail && *lines == 200000 && out) {
            std::fclose(out);
            std::remove((file + ".old").c_str());
            std::rename(file.c_str(), (file + ".old").c_str());
            out = std::fopen(file.c_str(), "w");
            *lines = 0;
        }
        if (out && *lines < 200000 && (pc < *last || pc > *last + 3)) {
            std::fprintf(out, "%04X\n", pc);
            ++*lines;
        }
        *last = pc;
    });
}

}  // namespace

void DuoPowerManager::holdReset(bool low) {
    if (low == resetHeld_) return;
    resetHeld_ = low;
    if (low) {
        reset();
        if (scheduler_) scheduler_->cancel(next_);
    } else if (scheduler_) {
        armBranchTrace(cpu_, false);
        step();
    }
}

void DuoPowerManager::runOn(Scheduler& scheduler, Tick ticksPerFastCycle) {
    if (scheduler_) {
        settle();
        scheduler_->cancel(next_);
    }
    scheduler_ = &scheduler;
    ticksPerFastCycle_ = ticksPerFastCycle;
    if (!resetHeld_) {
        armBranchTrace(cpu_, true);
        step();
    }
}

// one instruction, interrupt or waiting cycle; the fast cycles it took
uint64_t DuoPowerManager::stepOnce() {
    const uint64_t unit = fastClock() ? 1u : kSlowCycle;
    const unsigned cycles = cpu_.step();
    const uint64_t spent = uint64_t(cycles ? cycles : 1u) * unit;
    advance(spent);
    return spent;
}

void DuoPowerManager::step() {
    // time has reached every instruction run ahead of it
    if (ahead_) {
        ahead_ = false;
        if (aheadCount_ == aheadLimit_) aheadLimit_ = std::min(aheadLimit_ * 2, kAheadMost);
    }
    Tick begin = scheduler_->now();
    if (!mayRunAhead() || reachesOutsideNext()) begin += ticksPerFastCycle_ * stepOnce();
    if (mayRunAhead())
        runAhead(begin);
    else
        scheduleStep(begin);
}

// a write the board may see is said before it comes, for idle passes that repeat up to it
void DuoPowerManager::scheduleStep(Tick begin) {
    const bool shows = !mayRunAhead() || copDue() || (reachesOutsideNext() && cpu_.nextOperand().writes);
    auto run = [this] { step(); };
    next_ = shows ? scheduler_->scheduleShown(begin, run, "Duo Power Manager")
                  : scheduler_->scheduleQuiet(begin, run, "Duo Power Manager");
}

// --- running ahead ---

void DuoPowerManager::setRunAhead(bool on) {
    if (!on) settle();
    runAheadOn_ = on;
}

bool DuoPowerManager::mayRunAhead() const {
    // never past an instrument
    return runAheadOn_ && scheduler_ && !unknownHook_ && !cpu_.hooked();
}

// whether the next instruction does something outside the chip, or something
// only the board's own instant can answer
bool DuoPowerManager::reachesOutsideNext() {
    return copDue() || outside(cpu_.nextOperand());
}

// a cop reset lets go of every port
bool DuoPowerManager::copDue() const {
    const uint64_t unit = fastClock() ? 1u : kSlowCycle;
    return copPhase_ + kLongestInstruction * unit >= kCopTimeout;
}

bool DuoPowerManager::outside(const M68hc05::Operand& next) {
    if (next.address < 0) return false;
    const unsigned a = unsigned(next.address) & 0xFFFFu;
    // port E: the battery's one-wire line answers by the clock
    if (next.reads && a == kPortPairs) return true;
    if (!next.writes) return false;
    if (a >= kSramBase) return true;    // the program itself: not kept
    if (a >= kRegisterTop) return false;
    switch (a) {
    case kClock: case kTimers: case kControl: case kSpiControl: case kSpiStatus:
    case kTrackball: case kTrackballX: case kTrackballY: case kAdbStatus:
    case kSeconds: case kSeconds + 1: case kSeconds + 2: case kSeconds + 3:
        return false;
    default:
        return true;
    }
}

void DuoPowerManager::save(Core& s) const {
    s.cpu = cpu_.state();
    s.ram = ram_;
    s.registers = registers_;
    s.clock = clock_;
    s.timers = timers_;
    s.keyWake = keyWake_;
    s.control = control_;
    s.spiControl = spiControl_;
    s.spiStatus = spiStatus_;
    s.trackballControl = trackballControl_;
    s.adbStatus = adbStatus_;
    s.spiStatusRead = spiStatusRead_;
    s.keyFlagRead = keyFlagRead_;
    s.irqLatched = irqLatched_;
    s.seconds = seconds_;
    s.secondPhase = secondPhase_;
    s.timerPhase = timerPhase_;
    s.copPhase = copPhase_;
    s.trackballX = trackballX_;
    s.trackballY = trackballY_;
    s.ballX = ballX_;
    s.ballY = ballY_;
}

void DuoPowerManager::load(const Core& s) {
    cpu_.setState(s.cpu);
    ram_ = s.ram;
    registers_ = s.registers;
    clock_ = s.clock;
    timers_ = s.timers;
    keyWake_ = s.keyWake;
    control_ = s.control;
    spiControl_ = s.spiControl;
    spiStatus_ = s.spiStatus;
    trackballControl_ = s.trackballControl;
    adbStatus_ = s.adbStatus;
    spiStatusRead_ = s.spiStatusRead;
    keyFlagRead_ = s.keyFlagRead;
    irqLatched_ = s.irqLatched;
    seconds_ = s.seconds;
    secondPhase_ = s.secondPhase;
    timerPhase_ = s.timerPhase;
    copPhase_ = s.copPhase;
    trackballX_ = s.trackballX;
    trackballY_ = s.trackballY;
    ballX_ = s.ballX;
    ballY_ = s.ballY;
}

// how many cycles may pass before a timer, a second or the ball has something to do
uint64_t DuoPowerManager::untilDue() const {
    if (ballX_.pending || ballY_.pending) return 0;
    return std::min(kFastHz - secondPhase_, kTimerPeriod - timerPhase_);
}

// up to `most` instructions, none starting after lastStart, stopping before one
// that reaches outside (not looked for again when they are run again)
unsigned DuoPowerManager::runCore(unsigned most, uint64_t lastStart, bool again, uint64_t& fastCycles) {
    unsigned ran = 0;
    uint64_t due = untilDue(), spent = 0;
    for (; ran < most && spent <= lastStart; ++ran) {
        const uint64_t unit = fastClock() ? 1u : kSlowCycle;
        const bool interrupted = cpu_.interruptible() && pendingInterrupt() != 0;
        if (!again) {
            if (copPhase_ + owed_ + kLongestInstruction * unit >= kCopTimeout) break;
            if (!interrupted && outside(cpu_.operandOfNext())) break;
        }
        const uint64_t cycles = (interrupted ? cpu_.step() : cpu_.stepUninterrupted()) * unit;
        spent += cycles;
        owed_ += cycles;
        if (owed_ >= due) {
            advance(std::exchange(owed_, 0));
            due = untilDue();
        }
    }
    advance(std::exchange(owed_, 0));
    fastCycles = spent;
    return ran;
}

// from an instruction starting at begin up to the next that reaches outside,
// which gets its own event at its start, as every instruction had
void DuoPowerManager::runAhead(Tick begin) {
    savedBegin_ = begin;
    aheadCount_ = 0;
    if (!reachesOutsideNext()) {
        save(saved_);
        reads_.clear();
        recording_ = true;
        uint64_t fastCycles = 0;
        aheadCount_ = runCore(aheadLimit_, ~uint64_t(0), false, fastCycles);
        begin += ticksPerFastCycle_ * fastCycles;
        recording_ = false;
        ahead_ = true;
        aheadInstructions_ += aheadCount_;
    }
    scheduleStep(begin);
}

// back to the run's start, then forward again to now with the pins read then;
// an instruction due on this very tick ran before the change
void DuoPowerManager::settle() {
    if (!ahead_) return;
    ahead_ = false;
    ++aheadSettles_;
    aheadLimit_ = std::max(aheadLimit_ / 2, kAheadLeast);
    const Tick now = scheduler_->now();
    scheduler_->cancel(next_);
    load(saved_);
    replaying_ = true;
    replayAt_ = 0;
    Tick begin = savedBegin_;
    if (begin <= now) {
        uint64_t fastCycles = 0;
        runCore(aheadCount_, uint64_t((now - begin) / ticksPerFastCycle_), true, fastCycles);
        begin += ticksPerFastCycle_ * fastCycles;
    }
    replaying_ = false;
    scheduleStep(begin);
}

uint16_t DuoPowerManager::pendingInterrupt() {
    if (irqLatched_) return kVectorIrq;
    {
        const uint8_t status = static_cast<uint8_t>(adbStatus_ | (adbTxFull_ ? 0 : kAdbTxEmpty));
        if (status & adbControl_ & kAdbInterrupts) return kVectorAdb;
    }
    if ((timers_ & kTimerFlag) && (timers_ & kTimerEnable)) return kVectorTimer;
    if ((timers_ & kSecondFlag) && (timers_ & kSecondEnable)) return kVectorSecond;
    if ((keyWake_ & kKeyFlag) && (keyWake_ & kKeyInterruptEnable)) return kVectorKey;
    return 0;
}

void DuoPowerManager::trackballMove(int dx, int dy) {
    settle();
    // the ball turns travel out over a frame
    auto queue = [](Ball& ball, int d) {
        ball.pending += d;
        const uint64_t counts = uint64_t(std::abs(ball.pending));
        ball.every = counts ? (kBallFrame / counts ? kBallFrame / counts : 1u) : 0;
        if (!counts) ball.phase = 0;
    };
    queue(ballX_, dx);
    queue(ballY_, dy);
}

void DuoPowerManager::turnBall(Ball& ball, int& count, uint64_t fastCycles) {
    if (!ball.pending) return;
    ball.phase += fastCycles;
    while (ball.pending && ball.phase >= ball.every) {
        ball.phase -= ball.every;
        const int step = ball.pending > 0 ? 1 : -1;
        ball.pending -= step;
        // the counter stops at eight bits
        if (count + step <= 127 && count + step >= -128) count += step;
    }
    if (!ball.pending) ball.phase = 0;
}

// --- the adb transceiver ---
// bus timing from GMFH table 8-14
namespace {
constexpr unsigned kAdbAttentionUs = 800, kAdbSyncUs = 65;
constexpr unsigned kAdbOneLowUs = 35, kAdbOneHighUs = 65;
constexpr unsigned kAdbZeroLowUs = 65, kAdbZeroHighUs = 35;
constexpr unsigned kAdbStopUs = 65;
constexpr unsigned kAdbTurnaroundUs = 200;      // within 140-260
constexpr unsigned kAdbAnswerMaxUs = 260;
// 50 us splits a 1 from a 0
constexpr unsigned kAdbOneZeroSplitUs = 50;
// a long high ends the answer
constexpr unsigned kAdbAnswerEndUs = 200;
}  // namespace

Tick DuoPowerManager::microseconds(double us) const {
    return Tick(double(ticksPerFastCycle_) * double(kFastHz) * us / 1e6);
}

void DuoPowerManager::adbPull(bool low) {
    if (adbPulling_ == low) return;
    adbPulling_ = low;
    if (pins_.adbPullLow) pins_.adbPullLow(low);
}

void DuoPowerManager::adbWriteData(uint8_t v) {
    adbTx_ = v;
    adbTxFull_ = true;
    if (adbPhase_ == AdbPhase::Idle) adbStart();
}

void DuoPowerManager::adbQueueBits(uint8_t byte) {
    for (int bit = 7; bit >= 0; --bit) {
        const bool one = (byte >> bit) & 1u;
        adbSteps_.push_back({true, one ? kAdbOneLowUs : kAdbZeroLowUs});
        adbSteps_.push_back({false, one ? kAdbOneHighUs : kAdbZeroHighUs});
    }
}

void DuoPowerManager::adbStart() {
    // the command leaves the data register at once
    adbCommand_ = adbTx_;
    adbTxFull_ = false;
    adbStatus_ = static_cast<uint8_t>(adbStatus_ & ~(kAdbDone | kAdbNoAnswer | kAdbServiceRequest | kAdbRxFull));
    adbPhase_ = AdbPhase::Sending;
    adbListenStarted_ = false;
    adbSteps_.clear();
    adbStepAt_ = 0;
    adbSteps_.push_back({true, kAdbAttentionUs});
    adbSteps_.push_back({false, kAdbSyncUs});
    adbQueueBits(adbCommand_);
    adbSteps_.push_back({true, kAdbStopUs});
    adbRunSteps();
}

void DuoPowerManager::adbRunSteps() {
    settle();
    if (adbStepAt_ >= adbSteps_.size()) { adbStepsDone(); return; }
    const auto [low, us] = adbSteps_[adbStepAt_++];
    adbPull(low);
    if (!scheduler_) return;
    adbEvent_ = scheduler_->scheduleQuietAfter(microseconds(us), [this] { adbRunSteps(); },
                                          "Duo Power Manager ADB");
}

void DuoPowerManager::adbStepsDone() {
    adbPull(false);
    adbSteps_.clear();
    adbStepAt_ = 0;
    if (!adbListenStarted_) {
        // a service request stretches the stop bit
        adbPhase_ = AdbPhase::CommandStop;
        if (pins_.adbLevel && !pins_.adbLevel()) {
            adbStatus_ = static_cast<uint8_t>(adbStatus_ | kAdbServiceRequest);
            return;                               // adbLineChanged continues
        }
        adbAfterCommand();
        return;
    }
    // listen: next byte, or the stop bit
    if (adbTxFull_) {
        adbTxFull_ = false;
        adbQueueBits(adbTx_);
        adbRunSteps();
        return;
    }
    if (adbPhase_ == AdbPhase::Sending) {
        adbPhase_ = AdbPhase::Receiving;      // the stop bit, then done
        adbSteps_.push_back({true, kAdbStopUs});
        adbRunSteps();
        return;
    }
    adbFinish(kAdbDone);
}

void DuoPowerManager::adbAfterCommand() {
    const unsigned kind = (adbCommand_ >> 2) & 3u;
    if (kind == 3) {                                   // Talk
        adbPhase_ = AdbPhase::AwaitAnswer;
        adbBits_ = 0;
        const uint64_t generation = ++adbGeneration_;
        if (scheduler_)
            adbTimeout_ = scheduler_->scheduleQuietAfter(
                microseconds(kAdbAnswerMaxUs),
                [this, generation] {
                    if (generation == adbGeneration_ && adbPhase_ == AdbPhase::AwaitAnswer)
                        adbFinish(kAdbNoAnswer);
                },
                "Duo Power Manager ADB answer");
        return;
    }
    if (kind == 2 && adbTxFull_) {                     // Listen with data
        adbPhase_ = AdbPhase::Sending;
        adbListenStarted_ = true;
        adbTxFull_ = false;
        adbSteps_.push_back({false, kAdbTurnaroundUs});
        adbSteps_.push_back({true, kAdbOneLowUs});     // the start bit, a 1
        adbSteps_.push_back({false, kAdbOneHighUs});
        adbQueueBits(adbTx_);
        adbRunSteps();
        return;
    }
    adbFinish(kAdbDone);
}

void DuoPowerManager::adbFinish(uint8_t status) {
    settle();
    adbPhase_ = AdbPhase::Idle;
    adbListenStarted_ = false;
    ++adbGeneration_;
    if (scheduler_) scheduler_->cancel(adbTimeout_);
    adbPull(false);
    adbStatus_ = static_cast<uint8_t>(adbStatus_ | status);
}

void DuoPowerManager::adbLineChanged() {
    if (!pins_.adbLevel || !scheduler_) return;
    settle();
    const bool level = pins_.adbLevel();
    const Tick now = scheduler_->now();
    switch (adbPhase_) {
    case AdbPhase::CommandStop:
        // service request released: go on
        if (level) adbAfterCommand();
        return;
    case AdbPhase::AwaitAnswer:
        if (level) return;
        adbPhase_ = AdbPhase::Receiving;
        ++adbGeneration_;
        scheduler_->cancel(adbTimeout_);
        adbBits_ = 0;
        adbShift_ = 0;
        adbFellAt_ = now;
        return;
    case AdbPhase::Receiving: {
        if (adbListenStarted_) return;                 // our own stop bit
        if (!level) { adbFellAt_ = now; ++adbGeneration_; return; }
        const bool one = (now - adbFellAt_) < microseconds(kAdbOneZeroSplitUs);
        // start bit, whole bytes, then the stop bit
        if (adbBits_++ > 0) {
            adbShift_ = static_cast<uint8_t>((adbShift_ << 1) | (one ? 1u : 0u));
            if ((adbBits_ - 1) % 8 == 0) {
                adbRx_ = adbShift_;
                adbStatus_ = static_cast<uint8_t>(adbStatus_ | kAdbRxFull);
            }
        }
        const uint64_t generation = adbGeneration_;
        scheduler_->scheduleQuietAfter(
            microseconds(kAdbAnswerEndUs),
            [this, generation] {
                if (generation == adbGeneration_ && adbPhase_ == AdbPhase::Receiving)
                    adbFinish(kAdbDone);
            },
            "Duo Power Manager ADB answer end");
        return;
    }
    default:
        return;
    }
}

void DuoPowerManager::acceptInterrupt(uint16_t vector) {
    if (vector == kVectorIrq) irqLatched_ = false;
}

}  // namespace happymac
