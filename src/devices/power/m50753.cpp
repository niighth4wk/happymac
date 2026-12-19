// m50753.cpp - the mitsubishi m50753 power manager chip
// references: Mitsubishi single-chip microcomputer data book 1989, pp. 2-199 to 2-221

#include "happymac/devices/power/m50753.hpp"

namespace happymac {

namespace {

// vectors, table 1
constexpr uint16_t kVectorInt1 = 0xFFFC;
constexpr uint16_t kVectorTimerX = 0xFFFA;
constexpr uint16_t kVectorTimer1 = 0xFFF8;
constexpr uint16_t kVectorTimer2 = 0xFFF6;
constexpr uint16_t kVectorInt2 = 0xFFF4;

// timers count f(XIN)/16, four phi
constexpr unsigned kPhiPerSourceClock = 4;

// a-d control $F3: channel, interrupt source
constexpr uint8_t kAdInterrupt = 0x08;
// serial mode $F6: clock, port, SRDY
constexpr uint8_t kSerialPort = 0x04;

}  // namespace

M50753::M50753(std::vector<uint8_t> rom) : rom_(std::move(rom)) {
    rom_.resize(kRomBytes, 0xFF);
}

void M50753::reset() {
    // reset state, fig. 14; latches and ram keep
    dir_.fill(0);
    serialMode_ = 0;
    prescalerXLatch_ = prescalerX_ = 0xFF;
    timerXLatch_ = timerX_ = 0x01;
    timerXZero_ = false;
    interruptControl_ = 0;
    timerControl_ = 0;
    adControl_ = 0;
    adRemaining_ = 0;
    pwmControl_ = 0;
    serialCount_ = 0;
    oscillatorStopped_ = false;
    stopWake_ = false;
    for (unsigned p = 0; p < kPorts; ++p) drivePort(p);
    if (pins_.pwmDriven) pins_.pwmDriven(false);
    cpu_.reset();
}

// --- memory ---

uint8_t M50753::read(uint16_t a) {
    if (a < kRamBytes) return ram_[a];
    if (a >= kRomBase) return rom_[a - kRomBase];
    switch (a) {
    case 0xE0: case 0xE2: case 0xE4: case 0xE8: case 0xEA:
        return readPort((a == 0xE8) ? 3u : (a == 0xEA) ? 4u : (a - 0xE0u) / 2u);
    case 0xE1: case 0xE3: case 0xE5: case 0xE9: case 0xEB:
        return dir_[(a == 0xE9) ? 3u : (a == 0xEB) ? 4u : (a - 0xE1u) / 2u];
    case kIn:
        return pins_.inLevel ? pins_.inLevel() : 0;
    case kAd: return adResult_;
    case kAdControl: return adControl_;
    case kPwmControl: return pwmControl_;
    case kSerialMode: return serialMode_;
    case kSerial: return serialData_;
    case kPrescaler12: return prescaler12_;
    case kTimer1: return timer1_;
    case kTimer2: return timer2_;
    case kPrescalerX: return prescalerX_;
    case kTimerX: return timerX_;
    case kInterruptControl: return interruptControl_;
    case kTimerControl: return timerControl_;
    default:
        // unused addresses read 0; undocumented
        return 0;
    }
}

void M50753::write(uint16_t a, uint8_t v) {
    if (a < kRamBytes) { ram_[a] = v; return; }
    switch (a) {
    case 0xE0: case 0xE2: case 0xE4: case 0xE8: case 0xEA: {
        const unsigned p = (a == 0xE8) ? 3u : (a == 0xEA) ? 4u : (a - 0xE0u) / 2u;
        // input port writes go only to the latch
        latch_[p] = static_cast<uint8_t>(v & kPortWidthMask[p]);
        drivePort(p);
        return;
    }
    case 0xE1: case 0xE3: case 0xE5: case 0xE9: case 0xEB: {
        const unsigned p = (a == 0xE9) ? 3u : (a == 0xEB) ? 4u : (a - 0xE1u) / 2u;
        dir_[p] = static_cast<uint8_t>(v & kPortWidthMask[p]);
        drivePort(p);
        return;
    }
    case kAdStart:
        // writing $F2 starts a conversion
        adRemaining_ = kConversionPhi;
        return;
    case kAdControl: adControl_ = static_cast<uint8_t>(v & 0x0F); return;
    case kPwmControl: {
        const bool was = pwmEnabled();
        pwmControl_ = static_cast<uint8_t>(v & 0x01);
        if (was != pwmEnabled()) {
            // pwm bit 0 clear turns the outputs off
            pwmHigh_ = true;
            if (pins_.pwmDriven) pins_.pwmDriven(false);
        }
        return;
    }
    case kSerialMode: serialMode_ = static_cast<uint8_t>(v & 0x0F); return;
    case kSerial:
        // loading the register starts eight clocks
        serialData_ = v;
        serialCount_ = 8;
        return;
    // a write loads latch and counter both
    case kPrescaler12: prescaler12Latch_ = prescaler12_ = v; return;
    case kTimer1: timer1Latch_ = timer1_ = v; timer1Zero_ = false; return;
    case kTimer2: timer2Latch_ = timer2_ = v; timer2Zero_ = false; return;
    case kPrescalerX: prescalerXLatch_ = prescalerX_ = v; return;
    case kTimerX: timerXLatch_ = timerX_ = v; timerXZero_ = false; return;
    case kInterruptControl:
        // request bits can be cleared, not set
        interruptControl_ = static_cast<uint8_t>(
            (v & ~kInterruptRequests) |
            (interruptControl_ & v & kInterruptRequests));
        return;
    case kTimerControl:
        timerControl_ = static_cast<uint8_t>(
            (v & ~kTxRequest) | (timerControl_ & v & kTxRequest));
        return;
    default:
        return;  // rom and unused: nothing written
    }
}

uint8_t M50753::readPort(unsigned p) {
    // outputs read the latch, inputs the pin
    const uint8_t pins = pins_.portLevel ? pins_.portLevel(p) : 0;
    return static_cast<uint8_t>(((latch_[p] & dir_[p]) | (pins & ~dir_[p])) &
                                kPortWidthMask[p]);
}

void M50753::drivePort(unsigned p) {
    // open drain: a 0 pulls low
    if (pins_.portDriven)
        pins_.portDriven(p, static_cast<uint8_t>(dir_[p] & ~latch_[p] &
                                                 kPortWidthMask[p]));
}

// --- interrupts ---

uint16_t M50753::pendingInterrupt() {
    // table 1's priority
    const uint8_t icr = interruptControl_;
    if ((icr & kInt1Request) && (icr & kInt1Enable)) return kVectorInt1;
    if ((timerControl_ & kTxRequest) && (timerControl_ & kTxEnable))
        return kVectorTimerX;
    if ((icr & kT1Request) && (icr & kT1Enable)) return kVectorTimer1;
    if ((icr & kT2Request) && (icr & kT2Enable)) return kVectorTimer2;
    if ((icr & kInt2Request) && (icr & kInt2Enable)) return kVectorInt2;
    return 0;
}

void M50753::acceptInterrupt(uint16_t vector) {
    // accepting clears the request
    switch (vector) {
    case kVectorInt1: interruptControl_ &= uint8_t(~kInt1Request); break;
    case kVectorTimerX: timerControl_ &= uint8_t(~kTxRequest); break;
    case kVectorTimer1: interruptControl_ &= uint8_t(~kT1Request); break;
    case kVectorTimer2: interruptControl_ &= uint8_t(~kT2Request); break;
    case kVectorInt2: interruptControl_ &= uint8_t(~kInt2Request); break;
    default: break;
    }
}

void M50753::setInt1(bool level) {
    if (int1Level_ && !level) interruptControl_ |= kInt1Request;
    int1Level_ = level;
}

void M50753::setInt2(bool level) {
    if (int2Level_ && !level) interruptControl_ |= kInt2Request;
    int2Level_ = level;
}

// --- time ---

unsigned M50753::run(unsigned phi) {
    unsigned done = 0;
    while (done < phi) {
        if (oscillatorStopped_) {
            // STP stops phi until an accepted interrupt and timer x
            const bool wanted = pendingInterrupt() != 0 &&
                                (cpu_.registers().ps & M740::kI) == 0;
            if (!wanted && !stopWake_) return phi;   // no clock: nothing moves
            stopWake_ = true;
            tickClocks(1);
            ++done;
            continue;
        }
        const unsigned cycles = cpu_.step();
        if (cpu_.stopped() && !oscillatorStopped_ && !stopWake_) {
            // STP loads prescaler x FF and timer x 01
            prescalerXLatch_ = prescalerX_ = 0xFF;
            timerXLatch_ = timerX_ = 0x01;
            timerXZero_ = false;
            oscillatorStopped_ = true;
        }
        tickClocks(cycles);
        done += cycles;
    }
    return done;
}

void M50753::tickClocks(unsigned phi) {
    if (adRemaining_ != 0) {
        if (adRemaining_ <= phi) {
            adRemaining_ = 0;
            adResult_ = pins_.analog ? pins_.analog(adControl_ & 0x07u) : 0;
            // a-d done can request on timer 1's bit
            if (adControl_ & kAdInterrupt) interruptControl_ |= kT1Request;
        } else {
            adRemaining_ -= phi;
        }
    }
    sourceRemainder_ += phi;
    while (sourceRemainder_ >= kPhiPerSourceClock) {
        sourceRemainder_ -= kPhiPerSourceClock;
        tickTimerSource();
    }
}

void M50753::tickTimerSource() {
    // down counters reload after the zero cycle
    auto clockTimer = [](uint8_t& t, uint8_t latch, bool& zero) {
        if (zero) { t = latch; zero = false; return true; }
        if (--t == 0) zero = true;
        return false;
    };

    // timer x: its prescaler, stop bit and modes
    const unsigned mode = (timerControl_ & kTxMode) >> 2;
    const bool counts = stopWake_ ||
        (!(timerControl_ & kTxStop) &&
         (mode == 0 || mode == 1 || (mode == 3 && !cntrIn_)));
    if (counts && --prescalerX_ == 0) {
        prescalerX_ = prescalerXLatch_;
        if (clockTimer(timerX_, timerXLatch_, timerXZero_)) {
            timerControl_ |= kTxRequest;
            if (stopWake_) {
                // the timer x request ends the wake
                stopWake_ = false;
                oscillatorStopped_ = false;
            } else if (mode == 1) {
                // pulse output toggles CNTR at zero
                cntrOut_ = !cntrOut_;
                if (pins_.cntrDriven) pins_.cntrDriven(!cntrOut_);
            }
        }
    }

    // timers 1 and 2 share one prescaler
    if (--prescaler12_ == 0) {
        prescaler12_ = prescaler12Latch_;
        if (clockTimer(timer1_, timer1Latch_, timer1Zero_)) {
            if (!(adControl_ & kAdInterrupt)) interruptControl_ |= kT1Request;
            if (pwmEnabled() && pins_.pwmDriven) {
                // timer 1 sets the pwm, timer 2 resets it (fig. 11)
                pwmHigh_ = true;
                pins_.pwmDriven(false);
            }
        }
        if (clockTimer(timer2_, timer2Latch_, timer2Zero_)) {
            if (!(serialMode_ & kSerialPort)) interruptControl_ |= kT2Request;
            if (pwmEnabled() && pins_.pwmDriven) {
                pwmHigh_ = false;
                pins_.pwmDriven(true);
            }
            // mode 10: timer 2 overflow halved
            timer2Toggle_ = !timer2Toggle_;
            if ((serialMode_ & 0x03) == 0x02 && serialCount_ != 0)
                shiftSerial(timer2Toggle_);
        }
    }

    // mode 11: f(XIN)/16
    if ((serialMode_ & 0x03) == 0x03 && serialCount_ != 0) {
        serialClock_ = !serialClock_;
        shiftSerial(serialClock_);
    }
}

void M50753::setCntr(bool level) {
    const bool rising = !cntrIn_ && level;
    cntrIn_ = level;
    const unsigned mode = (timerControl_ & kTxMode) >> 2;
    if (mode == 2 && rising && !(timerControl_ & kTxStop) &&
        --prescalerX_ == 0) {
        prescalerX_ = prescalerXLatch_;
        uint8_t& t = timerX_;
        if (timerXZero_) {
            t = timerXLatch_;
            timerXZero_ = false;
            timerControl_ |= kTxRequest;
        } else if (--t == 0) {
            timerXZero_ = true;
        }
    }
}

void M50753::portLevelChanged(unsigned port) {
    // P36 clocks in when external clock and bit 2
    if (port != 3 || (serialMode_ & 0x03) >= 0x02 ||
        !(serialMode_ & kSerialPort) || serialCount_ == 0)
        return;
    const bool level = (readPort(3) & 0x40u) != 0;
    if (level != serialClock_) {
        serialClock_ = level;
        shiftSerial(level);
    }
}

void M50753::shiftSerial(bool risingEdge) {
    // out on the fall, in on the rise, lsb first
    if (!(serialMode_ & kSerialPort)) return;
    if (!risingEdge) {
        const uint8_t bit = static_cast<uint8_t>((serialData_ & 1u) << 5);
        // SOUT on P35: low for 0
        if (pins_.portDriven) {
            const uint8_t base = static_cast<uint8_t>(dir_[3] & ~latch_[3] & 0xDFu);
            pins_.portDriven(3, static_cast<uint8_t>(base | (bit ? 0u : 0x20u)));
        }
        return;
    }
    const bool in = (readPort(3) & 0x10u) != 0;     // SIN on P34
    serialData_ = static_cast<uint8_t>((serialData_ >> 1) | (in ? 0x80u : 0u));
    if (--serialCount_ == 0) {
        interruptControl_ |= kT2Request;
        drivePort(3);
    }
}

}  // namespace happymac
