// powerbook150_battery.hpp - the powerbook 150's nicad pack and charger
// references: PowerBook 150 Developer Note and Service Source; PowerBook 140/170 Developer Note; 150 ROM's BORG image

#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>

#include "happymac/devices/power/duo_battery.hpp"

namespace happymac {

// the 150's nicad pack, read from the power manager image
// no id; present on PD7 while PI6 is high
// voltage on channel 0, thermistor on channel 4
// charger pins: PI3 trickle, PI2 fast, PG7 top-off
// 2.5 Ah, three hours running
class PowerBook150Battery {
public:
    static constexpr double kAmpHours = 2.5;                  ///< the 145's pack
    static constexpr double kCoulombs = kAmpHours * 3600.0;
    static constexpr double kRunningAmps = kAmpHours / 3.0;   ///< three hours
    static constexpr double kFastAmps = 2.0;                  ///< the adapter's current
    static constexpr double kTopOffAmps = kAmpHours / 10.0;   ///< C/10
    static constexpr double kTrickleAmps = kAmpHours / 30.0;  ///< C/30
    // for heat: near the 7.5 V top
    static constexpr double kVolts = 7.5;
    static constexpr double kChargeEfficiency = DuoBattery::kChargeEfficiency;
    static constexpr double kAmbientCelsius = DuoBattery::kAmbientCelsius;
    static constexpr double kHeatCapacity = DuoBattery::kHeatCapacity;
    static constexpr double kConductance = DuoBattery::kConductance;
    static constexpr double kLossBelowFull = DuoBattery::kLossBelowFull;

    bool fitted() const { return fitted_; }
    void setFitted(bool f) { fitted_ = f; }
    // 0 empty, 1 full
    double charge() const { return charge_; }
    void setCharge(double c) { charge_ = std::clamp(c, 0.0, 1.0); overcharge_ = 0; }
    double celsius() const { return celsius_; }

    // charger pins, true while driven high
    struct Charger {
        bool on = false;      ///< PI3
        bool fast = false;    ///< PI2
        bool topOff = false;  ///< PG7
    };
    struct Conditions {
        bool adapter = false;  ///< the power adapter is in
        Charger charger;
        bool running = false;  ///< the 150's supply is on
    };
    // run to seconds under the old conditions
    void advanceTo(double seconds, const Conditions& c) {
        if (seconds > now_) {
            double left = seconds - now_;
            while (left > 0) {
                const double dt = std::min(left, 1.0);
                step(dt);
                left -= dt;
            }
        }
        now_ = std::max(now_, seconds);
        conditions_ = c;
    }

    // current into the pack, amperes
    double chargeAmps() const {
        if (!fitted_ || !conditions_.adapter) return 0;
        const Charger& c = conditions_.charger;
        if (c.on && c.fast) return kFastAmps;
        double a = 0;
        if (c.topOff) a += kTopOffAmps;
        if (c.on) a += kTrickleAmps;
        return a;
    }

    // an a/d channel's count
    uint8_t channel(unsigned ch) const {
        switch (ch) {
        case 0: return fitted_ ? static_cast<uint8_t>(voltageCounts()) : 0;
        // no pack: thermistor open
        case 4: return fitted_ ? DuoBattery::thermistorCounts(celsius_) : 0xFF;
        // the image reads only channels 0 and 4
        default: return 0x80;
        }
    }

    // voltage in counts (channel 0)
    unsigned voltageCounts() const {
        double v = loadedCounts(charge_);
        if (!drawing()) v += kRestRise;
        const double amps = chargeAmps();
        if (amps > 0) {
            // charging lifts the voltage, steeply near full
            const double nearFull = std::clamp((charge_ - kKneeFrom) / (1.0 - kKneeFrom), 0.0, 1.0);
            v += kChargeStep + kRisePerAmp * amps +
                 kKneeRise * nearFull * nearFull * std::min(1.0, amps / kKneeAmps);
        }
        // a full nickel pack falls as it heats
        v -= kFallPerKelvin * overcharge_;
        return static_cast<unsigned>(std::clamp(v + 0.5, 0.0, 255.0));
    }

    // PD7 with PI6 raised: a pack is in
    bool presentLine(bool senseRaised) const { return senseRaised && fitted_; }

private:
    // loaded curve: warning near 5%, cutoff near 1%
    static constexpr double kRestRise = 10.0;
    // small enough that the knee ends a fast charge
    static constexpr double kChargeStep = 10.0;
    static constexpr double kRisePerAmp = 4.0;
    static constexpr double kKneeFrom = 0.9;
    static constexpr double kKneeRise = 20.0;
    static constexpr double kKneeAmps = 0.25;
    static constexpr double kFallPerKelvin = 0.5;
    static double loadedCounts(double soc) {
        struct Point { double soc, counts; };
        static constexpr Point kCurve[] = {
            {0.00, 150}, {0.02, 160}, {0.05, 172}, {0.15, 188}, {0.30, 195}, {0.90, 205}, {1.00, 212},
        };
        for (size_t i = 1; i < std::size(kCurve); ++i)
            if (soc <= kCurve[i].soc) {
                const Point& a = kCurve[i - 1];
                const Point& b = kCurve[i];
                return a.counts + (b.counts - a.counts) * (soc - a.soc) / (b.soc - a.soc);
            }
        return kCurve[std::size(kCurve) - 1].counts;
    }

    bool drawing() const { return fitted_ && !conditions_.adapter && conditions_.running; }

    void step(double dt) {
        double heat = 0;
        const double amps = chargeAmps();
        if (amps > 0) {
            const double watts = amps * kVolts;
            if (charge_ < 1.0) {
                charge_ = std::min(1.0, charge_ + amps * kChargeEfficiency * dt / kCoulombs);
                heat = watts * kLossBelowFull;
            } else {
                heat = watts;
            }
        } else if (drawing()) {
            charge_ = std::max(0.0, charge_ - kRunningAmps * dt / kCoulombs);
            heat = kRunningAmps * kVolts * kLossBelowFull;
        }
        const double before = celsius_;
        celsius_ += (heat - kConductance * (celsius_ - kAmbientCelsius)) * dt / kHeatCapacity;
        if (amps > 0 && charge_ >= 1.0) overcharge_ += std::max(0.0, celsius_ - before);
        else overcharge_ = std::max(0.0, overcharge_ - std::max(0.0, before - celsius_));
    }

    bool fitted_ = true;
    double charge_ = 1.0;
    double celsius_ = kAmbientCelsius;
    double overcharge_ = 0;
    double now_ = 0;
    Conditions conditions_;
};

}  // namespace happymac
