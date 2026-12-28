// serial_cable.hpp - a serial cable between two emulated machines
// references: Guide to the Macintosh Family Hardware, 2nd ed., ch. 10 table 10-1;
//             Z8530 SCC User's Manual (1992) 4.2

#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <string>

#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc.hpp"

namespace happymac {

// a crossed cable: each end's TxD to the other's RxD, HSKo to HSKi, GPi open.
// characters cross as bits with their length, and the receiver samples them at its own speed.
// shared memory on this computer, nothing leaves it
class SerialCable final : public Scc::Line {
public:
    static constexpr unsigned kCables = 8;
    static constexpr unsigned kEnds = 2;

    // put `channel` on cable `number`; null with `error` on failure.
    // `scope` keeps cables of the same number apart (tests)
    static std::unique_ptr<SerialCable> join(unsigned number, Scc& scc, Scc::Channel channel, Scheduler& scheduler,
                                             Hertz masterRate, std::string& error, const std::string& scope = {});
    ~SerialCable() override;
    SerialCable(const SerialCable&) = delete;
    SerialCable& operator=(const SerialCable&) = delete;

    unsigned number() const { return number_; }
    unsigned end() const { return end_; }   ///< 0-based
    // one line for a report
    std::string summary() const;

    // --- what this end's scc puts on the line ---
    void character(const Scc::LineCharacter& sent) override;
    void pins(bool dtr, bool rts, bool sendBreak) override;

    struct Shared;

private:
    // a stretch of the line at one level, in picoseconds
    struct Run {
        bool high;
        double length;
    };
    SerialCable(unsigned number, unsigned end, Shared* shared, void* mapping, Scc& scc, Scc::Channel channel,
                Scheduler& scheduler, Hertz masterRate);
    void publish(uint64_t event);
    void poll();
    void take();
    void add(bool high, double length);
    void seek();
    void sampled(uint8_t value, bool parityError, bool framingError, bool isBreak, double upTo);
    void consume(double upTo);
    void waitForHigh();
    bool levelAt(double t) const;
    bool otherAlive() const;
    double now() const { return double(scheduler_.now()) * toPs_; }
    void at(double t, Scheduler::Action action);

    unsigned number_, end_;
    Shared* shared_;
    void* mapping_;
    Scc& scc_;
    Scc::Channel channel_;
    Scheduler& scheduler_;
    const double toPs_;
    uint64_t read_ = 0;
    bool ready_ = false;  // the far end's /dtr as last seen

    // --- sending ---
    bool driving_ = false, breaking_ = false;
    uint32_t pins_ = 0;
    double breakSince_ = 0;

    // --- receiving ---
    std::deque<Run> runs_;
    double lineAt_ = 0;      // when the first run began, by this machine's clock
    bool waiting_ = false;   // a sample or an end of break is due
    bool inBreak_ = false;
    Scheduler::Handle pollEvent_ = 0, sampleEvent_ = 0;
    unsigned long long sent_ = 0, received_ = 0, errors_ = 0, lost_ = 0;
};

}  // namespace happymac
