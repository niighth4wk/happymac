// duo_battery.hpp - the powerbook duo and 190 battery packs
// references: PowerBook Duo 210/230 and 250 Developer Notes; PowerBook 190 Developer Note; Apple Power Manager images (BORG)

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace happymac {

// the duo's pack, read from the power manager image
// one-wire id on port E bit 7; type 16 picks a charge row
// voltage is channel 0 plus 1, in counts
// temperature through the image's thermistor table ($C565)
// charger enable $2D bit 3, level $2E
// three hours running, an hour to charge
// heat from charge the pack cannot store
class DuoBattery {
public:
    static constexpr unsigned kType = 16;
    // a point on the loaded voltage curve
    struct CurvePoint { double soc, counts; };
    static constexpr uint32_t kSerial = 1;
    // one-wire family code, unread by the image
    static constexpr uint8_t kFamily = 0x01;

    static constexpr double kAmbientCelsius = 25.0;
    static constexpr double kChargerFullWatts = 10.0;  // DN: "approximately 10 watts"
    static constexpr double kChargeEfficiency = 0.95;
    static constexpr double kHourAtFullScale = 3600.0;
    static constexpr double kEnergyJoules = kChargerFullWatts * kChargeEfficiency * kHourAtFullScale;
    static constexpr double kRunningSeconds = 3.0 * 3600.0;  ///< "three-hour"
    static constexpr double kRunningWatts = kEnergyJoules / kRunningSeconds;
    static constexpr double kHeatCapacity = 250.0;      ///< J/K
    static constexpr double kConductance = 0.1;         ///< W/K
    static constexpr double kLossBelowFull = 0.05;
    // channel 2 while running on the pack
    static constexpr double kRunningCurrentCounts = 64.0;

    // a pack: type, voltage in counts, size, charger
    struct Pack {
        unsigned type;
        // loaded voltage by charge, in counts
        std::array<CurvePoint, 6> curve;
        double restRise;       ///< counts above the curve with no load
        double chargeRise;     ///< counts at the charger's full level
        double kneeFrom;  // charge where the nickel knee starts
        double kneeRise;  // the knee's climb at full, counts
        double kneeCurrent;  // share of the charger range giving all of it
        double fallPerKelvin;  // a full nickel pack's fall per kelvin
        double chargerFullWatts;
        double energyJoules;
        double runningWatts;
        // an intelligent pack answers register reads
        bool intelligent;
        // the 3400's program also checks who answers, and reads the cells
        bool identified;
        // power at the lowest charger level
        double chargerBaseWatts;
    };

    // the duo's pack, type 16
    static constexpr Pack kDuoPack{
        kType,
        {{{0.00, 110}, {0.03, 132}, {0.15, 175}, {0.25, 183}, {0.90, 200}, {1.00, 210}}},
        6.0, 14.0, 0.85, 50.0, 0.3, 0.5,
        kChargerFullWatts, kEnergyJoules, kRunningWatts, false, false, 0};

    // the 190's packs: types 1-2 nickel, 3 lithium
    // volts = 7 + counts x 14 / 512 (rom $7EB0)
    static constexpr double k190EnergyJoules = 36.0 * 3600.0;  ///< a scale
    static constexpr double k190FastLevel = 0xD1 / 255.0;
    static constexpr double k190ChargerFullWatts =
        k190EnergyJoules / (kChargeEfficiency * 2.0 * 3600.0 * k190FastLevel);
    static constexpr double k190RunningWatts = k190EnergyJoules / (3.0 * 3600.0);
    static constexpr Pack k190NickelPack{
        1,
        {{{0.00, 194}, {0.03, 216}, {0.15, 263}, {0.25, 271}, {0.90, 285}, {1.00, 296}}},
        7.0, 18.0, 0.85, 66.0, 0.3, 0.5,
        k190ChargerFullWatts, k190EnergyJoules, k190RunningWatts, false, false, 0};
    static constexpr Pack k190LithiumPack{
        3,
        {{{0.00, 146}, {0.03, 205}, {0.10, 241}, {0.50, 285}, {0.90, 325}, {1.00, 344}}},
        5.0, 29.0, 1.0, 0.0, 1.0, 0.0,
        k190ChargerFullWatts, k190EnergyJoules, k190RunningWatts, true, false, 0};
    // the 3400's: the same cells; its program wants fixed answers from the pack (276EC1F1's unit, $AFFA, row 3 at $CC07)
    // its two levels ($275, $276) fill it in four hours running, two off or asleep (3400 DN ch. 1)
    static constexpr double k3400RunningLevel = 0x3E / 255.0, k3400FastLevel = 0xB9 / 255.0;
    static constexpr double k3400RunningCharge = k190EnergyJoules / (kChargeEfficiency * 4.0 * 3600.0);
    static constexpr Pack k3400LithiumPack = [] {
        Pack p = k190LithiumPack;
        p.identified = true;
        const double slope = k3400RunningCharge / (k3400FastLevel - k3400RunningLevel);
        p.chargerBaseWatts = k3400RunningCharge - slope * k3400RunningLevel;
        p.chargerFullWatts = p.chargerBaseWatts + slope;
        return p;
    }();

    DuoBattery() { buildRom(); }

    // the pack's type, from its id
    unsigned type() const { return pack_.type; }
    const Pack& pack() const { return pack_; }
    void setPack(const Pack& p) { pack_ = p; buildRom(); }

    bool fitted() const { return fitted_; }
    void setFitted(bool f) { fitted_ = f; wireState_ = Wire::Idle; presenceUntil_ = holdUntil_ = 0; }
    // 0 empty, 1 full
    double charge() const { return charge_; }
    void setCharge(double c) { charge_ = std::clamp(c, 0.0, 1.0); overcharge_ = 0; }
    double celsius() const { return celsius_; }

    // --- what the pack is drawn on and charged by ---
    struct Conditions {
        bool adapter = false;  // the power adapter is in
        uint8_t charger = 0;      ///< the charger's level, 0 off
        bool running = false;  // the supply is on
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

    // an a/d channel's count
    uint8_t channel(unsigned ch) const {
        if (!fitted_) {
            // no pack: no voltage, thermistor open
            if (ch <= 2) return 0;
            if (ch == 3) return 0xFF;
        }
        switch (ch) {
        case 0: case 1: {
            const unsigned v = voltageCounts();
            return static_cast<uint8_t>(ch == 0 ? v / 2 : v - v / 2);
        }
        case 2:
            return drawing() ? static_cast<uint8_t>(kRunningCurrentCounts) : 0;
        case 3: return thermistorCounts(celsius_);
        case 4: return thermistorCounts(kAmbientCelsius);
        default: return 0x80;
        }
    }

    // voltage: channel 0 plus channel 1
    unsigned voltageCounts() const {
        double v = loadedCounts(charge_);
        if (!drawing()) v += pack_.restRise;
        if (charging()) {
            // charging lifts the voltage, steeply near full
            const double f = double(conditions_.charger) / 255.0;
            v += pack_.chargeRise * f;
            if (pack_.kneeRise > 0) {
                const double nearFull =
                    std::clamp((charge_ - pack_.kneeFrom) / (1.0 - pack_.kneeFrom), 0.0, 1.0);
                v += pack_.kneeRise * nearFull * nearFull * std::min(1.0, f / pack_.kneeCurrent);
            }
        }
        // a full nickel pack falls as it heats
        v -= pack_.fallPerKelvin * overcharge_;
        return static_cast<unsigned>(std::clamp(v + 0.5, 0.0, 510.0));
    }

    // an intelligent pack's registers ($B260); unused ones read 0
    // $13 fast-charge ready, $20/$21 energy, $23 volts x 10
    // $25 full or wants charge, $27 current, $28 degrees
    int registerValue(uint8_t reg) const {
        const double volts = 7.0 + voltageCounts() * 14.0 / 512.0;
        const double full = pack_.energyJoules / kQuarterWattHour;
        auto byte = [](double x) { return int(std::clamp(x + 0.5, 0.0, 254.0)); };
        if (pack_.identified) switch (reg) {
            case 0x10: return 0x1E;
            case 0x12: return 0x0E;
            case 0x14: return 0x10;
            case 0x15: return 0x32;
            case 0x16: return 0;
            // a three byte write, each acknowledged
            case 0x4F: case 0x01: case 0x29: return 0xAA;
            // four cells, 20 mv a count: the row's limit, $DA, is then 4.36 v
            case 0x9C: case 0x9D: case 0x9E: case 0x9F: return byte(volts / 4.0 / 0.02);
            default: break;
        }
        switch (reg) {
        case 0x13: return 0x10;
        case 0x20: return byte(full);
        case 0x21: return byte(full * charge_);
        case 0x23: return byte(volts * 10.0);
        case 0x25: return charge_ >= 1.0 ? 0x12 : 0x01;
        case 0x27: return drawing() ? byte(pack_.runningWatts / volts * 100.0) : 0;
        case 0x28: return byte(celsius_);
        case 0x11: case 0x12: case 0x14: case 0x15: case 0x22: case 0x24: case 0x26: return 0;
        default: return -1;
        }
    }

    // --- the one-wire id chip ---
    // the power manager pulls or releases the line
    void wireDriven(bool low, double us) {
        if (!fitted_) return;
        if (low) {
            fellAt_ = us;
            if (wireState_ == Wire::Send) {
                // read slot: a 0 holds the line low
                const unsigned bit = sendBit_++;
                if (!((send_[bit / 8] >> (bit % 8)) & 1u)) holdUntil_ = us + kZeroHold;
                if (sendBit_ == sendBits_) wireState_ = Wire::Idle;
            }
            return;
        }
        const double held = us - fellAt_;
        if (held >= kResetLow) {
            wireState_ = Wire::Command;
            command_ = 0;
            commandBits_ = 0;
            presenceFrom_ = us + kPresenceWait;
            presenceUntil_ = presenceFrom_ + kPresenceLow;
            return;
        }
        if (wireState_ != Wire::Command) return;
        if (held < kWriteThreshold) command_ = static_cast<uint8_t>(command_ | (1u << commandBits_));
        if (++commandBits_ == 8) {
            // read rom: $0F (the image's) or $33
            if (command_ == 0x0F || command_ == 0x33) {
                wireState_ = Wire::Send;
                send_ = rom_;
                sendBits_ = 64;
                sendBit_ = 0;
            } else if (pack_.intelligent && registerValue(command_) >= 0) {
                // a register read: number, then byte
                wireState_ = Wire::Send;
                send_[0] = static_cast<uint8_t>(registerValue(command_));
                sendBits_ = 8;
                sendBit_ = 0;
            } else {
                wireState_ = Wire::Idle;
            }
        }
    }
    // whether the chip holds the line low
    bool wireLow(double us) const {
        if (!fitted_) return false;
        if (us >= presenceFrom_ && us < presenceUntil_) return true;
        return us < holdUntil_;
    }

    const std::array<uint8_t, 8>& rom() const { return rom_; }

    // thermistor counts: the image's table inverted
    static uint8_t thermistorCounts(double celsius) {
        struct Point { double celsius, counts; };
        static constexpr Point kTable[] = {
            {0, 195}, {10, 170}, {20, 142}, {25, 128}, {30, 114}, {35, 101}, {40, 88},
            {45, 77}, {50, 67}, {55, 58}, {60, 50}, {70, 37}, {80, 28}, {100, 16},
        };
        if (celsius <= kTable[0].celsius) return static_cast<uint8_t>(kTable[0].counts);
        for (size_t i = 1; i < std::size(kTable); ++i)
            if (celsius <= kTable[i].celsius) {
                const Point& a = kTable[i - 1];
                const Point& b = kTable[i];
                const double c = a.counts + (b.counts - a.counts) * (celsius - a.celsius) /
                                                (b.celsius - a.celsius);
                return static_cast<uint8_t>(c + 0.5);
            }
        return static_cast<uint8_t>(kTable[std::size(kTable) - 1].counts);
    }

private:
    // one-wire timing inside the image's windows
    static constexpr double kResetLow = 480.0;
    static constexpr double kPresenceWait = 30.0;
    static constexpr double kPresenceLow = 120.0;
    static constexpr double kWriteThreshold = 30.0;
    static constexpr double kZeroHold = 30.0;

    static constexpr double kQuarterWattHour = 900.0;  // J, an intelligent pack's unit

    // loaded curve, rest and charge rises, knee from 85%
    double loadedCounts(double soc) const {
        const auto& curve = pack_.curve;
        for (size_t i = 1; i < curve.size(); ++i)
            if (soc <= curve[i].soc) {
                const CurvePoint& a = curve[i - 1];
                const CurvePoint& b = curve[i];
                return a.counts + (b.counts - a.counts) * (soc - a.soc) / (b.soc - a.soc);
            }
        return curve.back().counts;
    }

    bool charging() const { return fitted_ && conditions_.adapter && conditions_.charger != 0; }
    bool drawing() const { return fitted_ && !conditions_.adapter && conditions_.running; }

    void step(double dt) {
        double heat = 0;
        if (charging()) {
            const double watts = pack_.chargerBaseWatts + (pack_.chargerFullWatts - pack_.chargerBaseWatts) *
                                                              double(conditions_.charger) / 255.0;
            if (charge_ < 1.0) {
                charge_ = std::min(1.0, charge_ + watts * kChargeEfficiency * dt / pack_.energyJoules);
                heat = watts * kLossBelowFull;
            } else {
                heat = watts;
            }
        } else if (drawing()) {
            charge_ = std::max(0.0, charge_ - pack_.runningWatts * dt / pack_.energyJoules);
            heat = pack_.runningWatts * kLossBelowFull;
        }
        const double before = celsius_;
        celsius_ += (heat - kConductance * (celsius_ - kAmbientCelsius)) * dt / kHeatCapacity;
        // overcharge heat raises the rise
        if (charging() && charge_ >= 1.0) overcharge_ += std::max(0.0, celsius_ - before);
        else overcharge_ = std::max(0.0, overcharge_ - std::max(0.0, before - celsius_));
    }

    void buildRom() {
        // family, six serial bytes, crc
        rom_ = {kFamily, static_cast<uint8_t>(kSerial), static_cast<uint8_t>(kSerial >> 8),
                static_cast<uint8_t>(kSerial >> 16), static_cast<uint8_t>((pack_.type & 0x0F) << 4),
                static_cast<uint8_t>(pack_.type >> 4), 0, 0};
        uint8_t crc = 0;
        for (unsigned i = 0; i < 7; ++i) {
            uint8_t b = rom_[i];
            for (unsigned k = 0; k < 8; ++k) {
                const bool mix = ((crc ^ b) & 1u) != 0;
                crc = static_cast<uint8_t>(crc >> 1);
                if (mix) crc ^= 0x8C;
                b = static_cast<uint8_t>(b >> 1);
            }
        }
        rom_[7] = crc;
    }

    enum class Wire { Idle, Command, Send };

    Pack pack_ = kDuoPack;
    bool fitted_ = true;
    double charge_ = 1.0;
    double celsius_ = kAmbientCelsius;
    double overcharge_ = 0;
    double now_ = 0;
    Conditions conditions_;

    std::array<uint8_t, 8> rom_{};
    std::array<uint8_t, 8> send_{};
    unsigned sendBits_ = 64;
    Wire wireState_ = Wire::Idle;
    double fellAt_ = 0;
    double presenceFrom_ = 0, presenceUntil_ = 0, holdUntil_ = 0;
    uint8_t command_ = 0;
    unsigned commandBits_ = 0, sendBit_ = 0;
};

}  // namespace happymac
