// modem.hpp - an at-command modem on an scc channel, its telephone socket empty
// references: Rockwell AT Command Reference Manual for the RC288ACi and RC288ACL, order no. 1048 rev 1 ("RW");
//             ITU-T V.250 (the "043" form of a register's value); Apple's "PowerBook 3400 Internal 33.6" modem script

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>

#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc.hpp"

namespace happymac {

// command state only: with no line there is no dial tone, no ring and no carrier
class Modem final : public Scc::Line {
public:
    static constexpr unsigned kRegisters = 256;
    static constexpr unsigned kLineLength = 39;  // "AT" and all (RW 3.1.2)
    // the result codes a modem without a line gives, by their short form (RW table 3-1)
    enum Result : unsigned { kOk = 0, kNoCarrier = 3, kError = 4, kNoDialTone = 6 };

    Modem(Scc& scc, Scc::Channel channel, Scheduler& scheduler, Tick masterRate);
    ~Modem() override;
    Modem(const Modem&) = delete;
    Modem& operator=(const Modem&) = delete;

    // --- the board's pins ---
    void setPower(bool on);
    void setReset(bool asserted);
    // the serial signals' buffers between the two (o'hare's SccAEnable)
    void setConnected(bool on);
    bool running() const { return ready_; }

    // --- the line from the scc ---
    void character(const Scc::LineCharacter& sent) override;
    void pins(bool dtr, bool rts, bool sendBreak) override;

    uint8_t registerValue(unsigned n) const { return s_[n & 0xFF]; }
    unsigned long long commandLines() const { return commandLines_; }
    std::string describe() const;

private:
    enum class Line { Header, Collecting, Busy };
    void start();
    void stop();
    void ready();
    void setClearToSend();
    void factory();
    void take(uint8_t c);
    void execute(const std::string& line);
    // the commands from `at`; false for a syntax error
    bool command(const std::string& line, size_t& at, bool& answered);
    bool ampersand(const std::string& line, size_t& at);
    bool plus(const std::string& line, size_t& at);
    bool registerCommand(const std::string& line, size_t& at);
    void dial(const std::string& digits);
    void waitThen(double seconds, Result result);
    void finish(Result result);
    void result(Result r);
    void information(const std::string& text);
    void setBits(unsigned reg, unsigned shift, unsigned width, unsigned value);
    void say(const std::string& text);
    void pump();
    void deliver();

    Scc& scc_;
    const Scc::Channel channel_;
    Scheduler& scheduler_;
    const Tick masterRate_;

    bool powered_ = false, reset_ = true, connected_ = false, ready_ = false;
    bool dtr_ = false, rts_ = false;
    std::array<uint8_t, kRegisters> s_{};
    std::array<std::array<uint8_t, kRegisters>, 2> stored_{};
    unsigned selected_ = 0;   // the register AT= and AT? act on
    unsigned faxClass_ = 0;
    bool offHook_ = false;

    Line state_ = Line::Header;
    uint8_t previous_ = 0;
    std::string line_, last_;
    // the terminal's speed and parity, from "AT"
    enum class Parity { None, Even, Odd, Mark };
    Tick bit_ = 0;
    Parity parity_ = Parity::None;

    std::deque<uint8_t> out_;
    bool sending_ = false;
    Scheduler::Handle startEvent_ = 0, waitEvent_ = 0, sendEvent_ = 0;
    unsigned long long commandLines_ = 0;
};

}  // namespace happymac
