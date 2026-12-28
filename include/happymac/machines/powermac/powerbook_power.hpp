// powerbook_power.hpp - the pci powerbooks' power management unit: its pins, the keyboard's matrix, the battery
// references: PowerBook 3400 Developer Note ("DN") ch. 2, 3, 5; ROM 276EC1F1 (the unit's program at $320000,
//             from which every pin here is derived, and its loader at $3060B8)

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <utility>

#include "happymac/core/signal.hpp"
#include "happymac/devices/adb/adb_wire.hpp"
#include "happymac/devices/expansion/pc_card_ejectors.hpp"
#include "happymac/devices/power/duo_battery.hpp"
#include "happymac/devices/power/duo_power_manager.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/power/scanned_keyboard.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac {

// the 68hc05 where a desktop has cuda: its program comes from the machine's rom
class PowerBookPower {
public:
    // via1's port B: the acknowledge in, the request out (the loader)
    static constexpr unsigned kViaAcknowledge = 3, kViaRequest = 4;

    PowerBookPower(Machine& machine, Via& via, PowerSupply& supply, Signal& adbLine)
        : machine_(machine), via_(via), supply_(supply), adbLine_(adbLine) {}
    PowerBookPower(const PowerBookPower&) = delete;
    PowerBookPower& operator=(const PowerBookPower&) = delete;

    // the processor's power or reset changed; its interrupt line, NMI
    void onProcessorPower(std::function<void()> f) { powerChanged_ = std::move(f); }
    void onNmi(std::function<void(bool asserted)> f) { nmi_ = std::move(f); }

    void wire() {
        via_.attachPortB(kViaAcknowledge, ackLine_);
        via_.attachPortB(kViaRequest, reqLine_);
        // the shift register's clock is apart from CB1, the unit's interrupt, as on the duos
        via_.attachShiftClock(clockLine_);
        via_.attachCb1(interruptLine_);
        via_.attachCb2(dataLine_);
        via_.setPortAccessClearsFlags(false);
        clockLine_.driveTristate(clockDriver_, true, false);
        dataLine_.driveTristate(dataDriver_, true, false);
        ackLine_.driveTristate(ackDriver_, true, false);
        interruptLine_.driveTristate(interruptDriver_, true, false);
        reqLine_.observe([this](bool) { chip_.pinsChanged(); });
        interruptLine_.observe([this](bool) { chip_.inputChanged(); });

        DuoPowerManager::Pins pins;
        pins.portLevel = [this](unsigned port) { return portLevel(port); };
        pins.portDriven = [this](unsigned port, uint8_t driven, uint8_t level) { portDriven(port, driven, level); };
        pins.analog = [this](unsigned channel) { return battery().channel(channel); };
        // bit 6 lets the program charge while the machine runs ($A0B5), as it does on
        // the 45 w adapter: "four hours while the computer is running" (3400 DN ch. 1)
        pins.moreInputs = [this] { return uint8_t(adapter_ ? 0xFF : 0xFF & ~kFullAdapter); };
        pins.charger = [this](uint8_t control, uint8_t level) {
            runBattery();
            charger_ = control & kChargerEnable ? level : 0;
            runBattery();
        };
        pins.serialClock = [this](bool level) { clockLine_.drive(clockDriver_, level); };
        pins.serialDataOut = [this](bool level) { dataLine_.driveTristate(dataDriver_, level, !via_.shiftsOut()); };
        pins.serialDataIn = [this] { return dataLine_.level(); };
        adbLine_.driveTristate(adbDriver_, false, false);
        pins.adbPullLow = [this](bool low) { adbLine_.driveTristate(adbDriver_, false, low); };
        pins.adbLevel = [this] { return adbLine_.level(); };
        adbLine_.observe([this](bool) { chip_.adbLineChanged(); });
        chip_.setPins(pins);

        supplyLine_.drive(supplyDriver_, false);
        supply_.attachPowerFailWarning(supplyLine_);
        supply_.observe([this](bool) {
            chip_.pinsChanged();
            changed();
        });
        battery_.setPack(DuoBattery::k3400LithiumPack);
    }
    void powerOn() {
        chip_.reset();
        chip_.runOn(machine_.scheduler(), machine_.clock().ticksPerCycle(DuoPowerManager::kFastHz));
    }
    void setRunAhead(bool on) { chip_.setRunAhead(on); }
    DuoPowerManager& chip() { return chip_; }

    // --- the processor's side ---
    // SLEEP high with the main supply on: the clocks stopped, everything keeps its state (DN ch. 4, the power sequences)
    bool asleep() const { return sleep_ && supply_.on(); }
    bool stateLost() const { return !supply_.on() || systemReset_; }
    bool processorHeld() const { return stateLost() || asleep(); }

    // --- what the user does ---
    void key(uint8_t transitionCode, bool down) {
        keyboard_.key(transitionCode >> 1 & 0x7F, down);
        chip_.pinsChanged();
    }
    void powerKey(bool down) {
        powerKeyDown_ = down;
        chip_.pinsChanged();
    }
    // the case's buttons share the keyboard's matrix, on points the keyboard has no key for (DN figures 1-1, 1-2)
    // the program's scan picks their codes out: $8E35 the ejects, $8E4C the others
    static constexpr std::array<uint8_t, 6> kButtonCodes = {0x75, 0x74, 0x71, 0x70, 0x73, 0x72};
    static constexpr std::array<const char*, kButtonCodes.size()> kButtonNames = {
        "Eject PC Card, Slot 1", "Eject PC Card, Slot 2", "Volume Down", "Volume Up", "Brightness Down", "Brightness Up"};
    void button(unsigned n, bool down) {
        if (n >= kButtonCodes.size()) return;
        keyboard_.button(kButtonCodes[n], down);
        chip_.pinsChanged();
    }
    void setAdapter(bool in) {
        runBattery();
        adapter_ = in;
        chip_.pinsChanged();
    }
    DuoBattery& battery() {
        runBattery();
        return battery_;
    }

    // --- the pc card sockets' ejectors: a heated nitinol wire each (PowerBook 2400c DN ch. 1) ---
    // the program heats it until the switch opens, or some seven seconds
    static constexpr unsigned kCardSockets = PcCardEjectors::kSockets;
    void setCardIn(unsigned socket, bool in) {
        ejectors_.setCardIn(socket, in);
        chip_.pinsChanged();
    }
    void onCardEjected(std::function<void(unsigned)> f) { ejectors_.onEjected(std::move(f)); }

    // --- nvram: 8 KB of the unit's sram, a page of it in ram while it runs (the write command, $9267) ---
    static constexpr uint16_t kNvramBase = 0xDF00;

private:
    // the power key: row 10 by column 0, which the low power poll reads ($8027), and
    // port A bit 5 with no column driven ($91C4), which the chip's own start reads
    static constexpr unsigned kPowerRow = 10, kPowerColumn = 0, kPowerDirect = 5;

    // --- the pins (port, bit) ---
    static constexpr uint8_t kResetReleased = 1u << 2, kWire = 1u << 7;                      // E
    // the start ($9B10), sleep ($9D38) and off ($9C4E) routines step through the DN's sequences;
    // /CFW (F1), the clocks' stop (H4) and J1, low only in sleep, move with these and are not read here
    static constexpr uint8_t kSupplyOff = 1u << 0, kInterrupt = 1u << 2, kRequest = 1u << 6;  // F
    static constexpr uint8_t kSleep = 1u << 5, kPowerGood = 1u << 3, kAdapter = 1u << 6;      // G
    static constexpr uint8_t kNmi = 1u << 2, kAcknowledge = 1u << 6;                          // H
    static constexpr uint8_t kFirstCardOut = 1u << 7;                                         // D
    static constexpr uint8_t kSecondCardOut = 1u << 5;                                        // I
    static constexpr uint8_t kEjector[kCardSockets] = {1u << 0, 1u << 1};                     // I
    // nothing is wired to it here, so it keeps its last level; the 2400c's motor pulls it, and the program looks ($8211)
    static constexpr uint8_t kEjectorKind = 1u << 5;                                          // H
    static constexpr uint8_t kFullAdapter = 1u << 6;                                          // $2C
    static constexpr uint8_t kChargerEnable = 1u << 3;                                        // $2D

public:
    // the chip's ports, seen from the board: the levels it reads, the levels it drives
    uint8_t portLevel(unsigned port) {
        uint8_t v = 0xFF;
        const auto low = [&v](uint8_t bits, bool when) { if (when) v &= uint8_t(~bits); };
        switch (port) {
        case DuoPowerManager::kA:
            v = keyboard_.portA();
            low(1u << kPowerDirect, powerKeyDown_);
            return v;
        case DuoPowerManager::kB:
            v = keyboard_.portB();
            low(1u << (kPowerRow - 8), powerKeyDown_ && (keyboard_.columnsLow() >> kPowerColumn & 1));
            return v;
        case DuoPowerManager::kD: low(kFirstCardOut, ejectors_.cardIn(0)); break;
        case DuoPowerManager::kE: low(kWire, battery_.wireLow(microseconds())); break;
        case DuoPowerManager::kF:
            low(kRequest, !reqLine_.level());
            low(kInterrupt, !interruptLine_.level());
            break;
        case DuoPowerManager::kG:
            low(kPowerGood, !supply_.on());
            low(kAdapter, !adapter_);
            break;
        case DuoPowerManager::kH: low(kEjectorKind, !kindLevel_); break;
        case DuoPowerManager::kI:
            low(kSecondCardOut, ejectors_.cardIn(1));
            // the wires' gates are pulled down while the chip leaves them alone
            low(kEjector[0] | kEjector[1], true);
            break;
        default: break;
        }
        return v;
    }
    void portDriven(unsigned port, uint8_t driven, uint8_t level) {
        const auto low = [&](uint8_t bit) { return (driven & bit) && !(level & bit); };
        const auto high = [&](uint8_t bit) { return (driven & bit) && (level & bit); };
        switch (port) {
        case DuoPowerManager::kC: keyboard_.drive(driven, level); break;
        case DuoPowerManager::kE:
            if (low(kWire) != wireLow_) {
                wireLow_ = !wireLow_;
                battery_.wireDriven(wireLow_, microseconds());
            }
            systemReset_ = !high(kResetReleased);
            changed();
            break;
        case DuoPowerManager::kF:
            interruptLine_.driveTristate(interruptDriver_, false, low(kInterrupt));
            supplyLine_.drive(supplyDriver_, low(kSupplyOff));
            break;
        case DuoPowerManager::kG:
            sleep_ = high(kSleep);
            changed();
            break;
        case DuoPowerManager::kH:
            ackLine_.driveTristate(ackDriver_, false, low(kAcknowledge));
            if (nmi_) nmi_(low(kNmi));
            if (driven & kEjectorKind) kindLevel_ = level & kEjectorKind;
            break;
        case DuoPowerManager::kI:
            for (unsigned i = 0; i < kCardSockets; ++i) ejectors_.heat(i, high(kEjector[i]));
            break;
        default: break;
        }
    }

private:
    void changed() {
        if (powerChanged_) powerChanged_();
    }
    double microseconds() {
        return double(machine_.scheduler().now()) * 1e6 / double(machine_.clock().masterRate());
    }
    void runBattery() {
        DuoBattery::Conditions c;
        c.adapter = adapter_;
        c.charger = charger_;
        c.running = supply_.on() && !asleep();
        battery_.advanceTo(microseconds() / 1e6, c);
    }

    Machine& machine_;
    Via& via_;
    PowerSupply& supply_;
    Signal& adbLine_;
    int adbDriver_ = adbLine_.addDriver();
    DuoPowerManager chip_;
    DuoBattery battery_;
    std::function<void()> powerChanged_;
    std::function<void(bool)> nmi_;
    Signal& clockLine_ = machine_.addSignal("PMU serial clock", Combine::WiredAnd, true);
    Signal& dataLine_ = machine_.addSignal("PMU serial data", Combine::WiredAnd, true);
    Signal& reqLine_ = machine_.addSignal("PMU_REQ*", Combine::WiredAnd, true);
    Signal& ackLine_ = machine_.addSignal("PMU_ACK*", Combine::WiredAnd, true);
    Signal& interruptLine_ = machine_.addSignal("PMU_INT*", Combine::WiredAnd, true);
    Signal& supplyLine_ = machine_.addSignal("main power", Combine::Exclusive);
    int clockDriver_ = clockLine_.addDriver(), dataDriver_ = dataLine_.addDriver(), ackDriver_ = ackLine_.addDriver();
    int interruptDriver_ = interruptLine_.addDriver(), supplyDriver_ = supplyLine_.addDriver();

    PcCardEjectors ejectors_{machine_.scheduler(), machine_.clock()};
    bool kindLevel_ = true;
    ScannedKeyboard keyboard_{ScannedKeyboard::kPowerBook};
    bool powerKeyDown_ = false;
    bool wireLow_ = false, adapter_ = true;
    bool systemReset_ = true, sleep_ = false;
    uint8_t charger_ = 0;
};

}  // namespace happymac
