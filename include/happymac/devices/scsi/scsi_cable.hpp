// scsi_cable.hpp - a scsi cable between emulated machines
// references: PowerBook 160/180 Developer Note "SCSI Disk Mode"

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/core/scheduler.hpp"

namespace happymac {

// machines on cable N share one scsi bus
// every line carried, nothing interpreted (open drain, or'd)
// ends kept within a lookahead: tight in a transaction
// an end that stops publishing is not waited for
// shared memory on this computer, nothing leaves it
class ScsiCable {
public:
    static constexpr unsigned kCables = 8;
    // eight ends: a bus has eight ids
    static constexpr unsigned kEnds = 8;

    // join cable `number`; null with `error` on failure
    static std::unique_ptr<ScsiCable> join(unsigned number, ScsiBus& bus,
                                           Scheduler& scheduler, Hertz masterRate,
                                           std::string& error);
    ~ScsiCable();
    ScsiCable(const ScsiCable&) = delete;
    ScsiCable& operator=(const ScsiCable&) = delete;

    unsigned number() const { return number_; }
    unsigned end() const { return end_; }   ///< 0-based
    // changes sent and taken, and waits
    unsigned long long sent() const { return sent_; }
    unsigned long long received() const { return received_; }
    unsigned long long waits() const { return waits_; }
    // one line for a report
    std::string summary() const;

    struct Shared;

private:
    ScsiCable(unsigned number, unsigned end, Shared* shared, void* mapping,
              ScsiBus& bus, Scheduler& scheduler, Hertz masterRate);
    uint64_t cableTime() const;
    void publish(uint32_t lines);
    void sync();
    bool busy() const;
    struct Pace { uint64_t lookahead, period; };   // picoseconds
    Pace pace();

    unsigned number_;
    unsigned end_;
    Shared* shared_;
    void* mapping_;
    ScsiBus& bus_;
    Scheduler& scheduler_;
    Hertz rate_;
    // this machine's offset on the cable's clock (ps)
    uint64_t offsetPs_ = 0;
    // how far each other end has been read
    uint64_t read_[kEnds] = {};
    uint32_t remote_[kEnds] = {};
    Scheduler::Handle next_ = 0;
    // both ends driving since the bus went busy: one transaction
    bool localSeen_ = false, remoteSeen_ = false;
    bool closing_ = false;
    unsigned long long sent_ = 0, received_ = 0, waits_ = 0;
};

}  // namespace happymac
