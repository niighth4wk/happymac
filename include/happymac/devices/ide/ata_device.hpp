// ata_device.hpp - a drive on an ide cable, as its host sees it
// references: ATA-1 X3T10 791D rev 4c, clauses 6 and 7

#pragma once

#include <cstdint>
#include <functional>
#include <utility>

#include "happymac/core/scheduler.hpp"
#include "happymac/core/types.hpp"

namespace happymac {

// the command and control blocks, the data register, INTRQ and RESET-
class AtaDevice {
public:
    virtual ~AtaDevice() = default;
    // register read on DD7-0; false when undriven
    virtual bool readRegister(bool controlBlock, unsigned da, uint8_t& value) = 0;
    virtual void writeRegister(bool controlBlock, unsigned da, uint8_t value) = 0;
    // the low byte of a word is the earlier one
    virtual bool readData(uint16_t& word) = 0;
    virtual void writeData(uint16_t word) = 0;
    virtual void setResetLine(bool asserted) = 0;
    virtual void onInterrupt(std::function<void(bool)> f) = 0;
};

// the time a drive's controller holds BSY before it acts; at once with no clock
class AtaBusyTimer {
public:
    // no source gives it: apple's ata manager needs INTRQ after its send routine has returned
    static constexpr double kSeconds = 100e-6;

    AtaBusyTimer() = default;
    AtaBusyTimer(const AtaBusyTimer&) = delete;
    AtaBusyTimer& operator=(const AtaBusyTimer&) = delete;
    ~AtaBusyTimer() { cancel(); }

    void attach(Scheduler& scheduler, Tick masterRate) {
        scheduler_ = &scheduler;
        delay_ = Tick(kSeconds * double(masterRate));
    }
    void after(std::function<void()> act) {
        cancel();
        if (!scheduler_) return act();
        act_ = std::move(act);
        event_ = scheduler_->scheduleAfter(delay_, [this] {
            event_ = 0;
            const std::function<void()> now = std::move(act_);
            act_ = nullptr;
            now();
        }, "ATA drive busy");
    }
    void cancel() {
        if (event_) scheduler_->cancel(event_);
        event_ = 0;
        act_ = nullptr;
    }

private:
    Scheduler* scheduler_ = nullptr;
    Tick delay_ = 0;
    Scheduler::Handle event_ = 0;
    std::function<void()> act_;
};

}  // namespace happymac
