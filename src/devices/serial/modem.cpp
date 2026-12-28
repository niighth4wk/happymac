// modem.cpp - an at-command modem on an scc channel, its telephone socket empty
// references: Rockwell AT Command Reference Manual for the RC288ACi and RC288ACL, order no. 1048 rev 1 ("RW")

#include "happymac/devices/serial/modem.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace happymac {

namespace {

// chosen: apple's driver looks every 50 ms and gives up after 1.2 s
constexpr double kStartSeconds = 0.2;
// chosen: a receiver this far off the modem's speed still reads it
constexpr double kSpeedTolerance = 0.04;
// "2 seconds after off-hook" the answering side's timer starts (RW, S7)
constexpr double kAnswerDelay = 2.0;

enum Register : unsigned {
    kAutoAnswer = 0, kEscape = 2, kReturn = 3, kLineFeed = 4, kBackspace = 5, kDialToneWait = 6, kCarrierWait = 7,
    kComma = 8, kToneLength = 11, kGeneral = 14, kTest = 16, kV24 = 21, kSpeaker = 22, kGeneral23 = 23, kSync = 27,
    kPulse = 28, kSpeeds = 31, kFlow = 39, kMnp = 40, kCompression = 41, kCompression46 = 46,
};
enum General : uint8_t { kEcho = 1u << 1, kQuiet = 1u << 2, kVerbose = 1u << 3, kPulseDial = 1u << 5 };

struct Default {
    unsigned reg;
    uint8_t value;
};
// RW table 4-1
constexpr Default kDefaults[] = {
    {2, 43}, {3, 13}, {4, 10}, {5, 8}, {6, 2}, {7, 50}, {8, 2}, {9, 6}, {10, 14}, {11, 95}, {12, 50}, {14, 138},
    {21, 4}, {22, 117}, {23, 54}, {25, 5}, {26, 1}, {27, 9}, {31, 2}, {32, 17}, {33, 19}, {36, 7}, {38, 20}, {39, 3},
    {40, 105}, {41, 131}, {46, 138}, {48, 7}, {82, 128}, {91, 10}, {92, 10}, {201, 58},
};
// a bit-mapped register changes by its command, not by S (RW 4)
constexpr unsigned kReadOnly[] = {14, 16, 21, 22, 23, 27, 28, 31, 39, 40, 41, 46, 86, 201};
constexpr unsigned kHighestRegister = 95, kCellularRegister = 201;

bool number(const std::string& line, size_t& at, unsigned& value) {
    const size_t from = at;
    unsigned v = 0;
    for (; at < line.size() && line[at] >= '0' && line[at] <= '9'; ++at) v = std::min(v * 10 + unsigned(line[at] - '0'), 100000u);
    value = v;  // "a missing parameter is evaluated as 0" (RW 3.1.2)
    return at != from;
}

}  // namespace

Modem::Modem(Scc& scc, Scc::Channel channel, Scheduler& scheduler, Tick masterRate)
    : scc_(scc), channel_(channel), scheduler_(scheduler), masterRate_(masterRate) {
    factory();
    stored_ = {s_, s_};
    scc_.attachLine(channel_, this);
}

Modem::~Modem() {
    for (Scheduler::Handle h : {startEvent_, waitEvent_, sendEvent_}) scheduler_.cancel(h);
    scc_.attachLine(channel_, nullptr);
}

// --- the board's pins ---

void Modem::setPower(bool on) {
    if (powered_ == on) return;
    powered_ = on;
    if (on && !reset_) start();
    if (!on) stop();
}

void Modem::setReset(bool asserted) {
    if (reset_ == asserted) return;
    reset_ = asserted;
    if (asserted) stop();
    else if (powered_) start();
}

void Modem::setConnected(bool on) {
    connected_ = on;
    setClearToSend();
}

void Modem::start() {
    startEvent_ = scheduler_.scheduleAfter(Tick(kStartSeconds * double(masterRate_)), [this] {
        startEvent_ = 0;
        ready();
    }, "modem start");
}

void Modem::stop() {
    for (Scheduler::Handle* h : {&startEvent_, &waitEvent_, &sendEvent_}) {
        scheduler_.cancel(*h);
        *h = 0;
    }
    ready_ = sending_ = offHook_ = false;
    out_.clear();
    setClearToSend();
}

void Modem::ready() {
    ready_ = true;
    s_ = stored_[0];
    faxClass_ = 0;
    state_ = Line::Header;
    previous_ = 0;
    line_.clear();
    last_.clear();
    setClearToSend();
}

// &R1: always on in command state (RW, &R)
// rr0's bit set means hold (apple's modem driver waits for 0)
void Modem::setClearToSend() { scc_.clearToSend(channel_, !(ready_ && connected_)); }

void Modem::factory() {
    s_ = {};
    for (const Default& d : kDefaults) s_[d.reg] = d.value;
}

void Modem::pins(bool dtr, bool rts, bool) {
    const bool dropped = dtr_ && !dtr;
    dtr_ = dtr;
    rts_ = rts;
    if (!ready_) return;
    const unsigned onDrop = s_[kV24] >> 3 & 3;
    if (dropped && onDrop >= 2 && state_ == Line::Busy) finish(kNoCarrier);  // &D2, &D3: hang up
    if (dropped && onDrop == 3) s_ = stored_[0];
    pump();
}

// --- characters in ---

void Modem::character(const Scc::LineCharacter& sent) {
    if (!ready_ || !connected_) return;
    const uint8_t raw = uint8_t(sent.bits >> 1);
    const uint8_t c = raw & 0x7F;
    if (state_ == Line::Busy) {
        finish(kNoCarrier);  // "any character aborts" (RW, A and D)
        return;
    }
    // the speed is the last "A"'s; the pair's top bits give the parity
    const char up = char(std::toupper(c));
    if (state_ == Line::Header) {
        if (up == 'A') bit_ = sent.bit;
        if (up == 'T' && (previous_ & 0x7F) == (c == 'T' ? 'A' : 'a')) {
            const bool a = previous_ & 0x80, t = raw & 0x80;
            const bool oddOnes = c == 'T';  // "T" has three ones, "t" four; "A" two, "a" three
            parity_ = a && t ? Parity::Mark : !a && !t ? Parity::None : (t == oddOnes) ? Parity::Even : Parity::Odd;
        }
    }
    if (!bit_) return;
    take(c);
    if (state_ == Line::Header) previous_ = raw;
}

void Modem::take(uint8_t c) {
    if (s_[kGeneral] & kEcho) {
        if (c == s_[kBackspace] && state_ == Line::Collecting) say({char(c), ' ', char(c)});
        else say(std::string(1, char(c)));
    }
    if (state_ == Line::Header) {
        const uint8_t before = previous_ & 0x7F;
        if ((before == 'A' && c == 'T') || (before == 'a' && c == 't')) {
            state_ = Line::Collecting;
            line_.clear();
        } else if ((before == 'A' || before == 'a') && c == '/') {
            execute(last_);
        }
        return;
    }
    if (c == s_[kReturn]) {
        state_ = Line::Header;
        previous_ = 0;
        last_ = line_;
        execute(last_);
    } else if (c == s_[kBackspace]) {
        if (!line_.empty()) line_.pop_back();
    } else if (c == 0x18) {
        state_ = Line::Header;
        previous_ = 0;
    } else if (c > ' ' && c < 0x7F) {
        line_ += char(std::toupper(c));
    }
}

// --- commands ---

void Modem::execute(const std::string& line) {
    ++commandLines_;
    if (line.size() + 2 > kLineLength) {
        result(kError);
        return;
    }
    bool answered = false;
    for (size_t at = 0; at < line.size() && !answered;)
        if (!command(line, at, answered)) {
            result(kError);
            return;
        }
    if (!answered) result(kOk);
}

void Modem::setBits(unsigned reg, unsigned shift, unsigned width, unsigned value) {
    const unsigned mask = ((1u << width) - 1) << shift;
    s_[reg] = uint8_t((s_[reg] & ~mask) | (value << shift & mask));
}

bool Modem::command(const std::string& line, size_t& at, bool& answered) {
    const char c = line[at++];
    unsigned n = 0;
    // a command with one bit field and its highest value
    const auto field = [&](unsigned highest, unsigned reg, unsigned shift, unsigned width) {
        number(line, at, n);
        if (n > highest) return false;
        setBits(reg, shift, width, n);
        return true;
    };
    switch (c) {
        case 'A':
            offHook_ = true;
            answered = true;
            waitThen(kAnswerDelay + s_[kCarrierWait], kNoCarrier);
            return true;
        case 'D':
            answered = true;
            dial(line.substr(at));
            return true;
        case 'Z':
            number(line, at, n);
            if (n > 1) return false;
            s_ = stored_[n];
            faxClass_ = 0;
            offHook_ = false;
            at = line.size();
            return true;
        case 'B': return field(1, kSync, 6, 1);
        case 'C': number(line, at, n); return n == 1;
        case 'E': return field(1, kGeneral, 1, 1);
        case 'H':
            number(line, at, n);
            if (n > 1) return false;
            offHook_ = n != 0;
            return true;
        // what each names is the maker's own, and apple's is not known: the OK alone
        case 'I': number(line, at, n); return n <= 7;
        case 'L': return field(3, kSpeaker, 0, 2);
        case 'M': return field(3, kSpeaker, 2, 2);
        case 'N': return field(1, kSpeeds, 1, 1);
        case 'O': return false;  // no connection to return to
        case 'P': s_[kGeneral] |= kPulseDial; return true;
        case 'T': s_[kGeneral] &= uint8_t(~kPulseDial); return true;
        case 'Q': return field(1, kGeneral, 2, 1);
        case 'V': return field(1, kGeneral, 3, 1);
        case 'W': return field(2, kSpeeds, 2, 2);
        case 'X':
            number(line, at, n);
            if (n > 4) return false;
            setBits(kSpeaker, 4, 3, n ? n + 3 : 0);  // X1 to X4 are 100b to 111b
            return true;
        case 'Y': return field(1, kV24, 7, 1);
        case 'S':
            number(line, at, n);
            if (n > kHighestRegister && n != kCellularRegister) return false;
            selected_ = n;
            [[fallthrough]];
        case '=': case '?':
            if (c != 'S') --at;
            return registerCommand(line, at);
        case '&': return ampersand(line, at);
        case '+': return plus(line, at);
        case '%':
            if (at >= line.size()) return false;
            switch (line[at++]) {
                case 'C':
                    if (!field(3, kCompression, 0, 2)) return false;
                    setBits(kCompression46, 1, 1, n >= 2);
                    return true;
                case 'E':
                    number(line, at, n);
                    if (n > 2) return false;
                    setBits(kCompression, 2, 1, n & 1);
                    setBits(kCompression, 6, 1, n >> 1);
                    return true;
                default: return false;  // %L and %Q want a line
            }
        case '\\':
            if (at >= line.size()) return false;
            switch (line[at++]) {
                case 'A': return field(3, kMnp, 6, 2);
                case 'K': return field(5, kMnp, 3, 3);
                case 'N': {
                    number(line, at, n);
                    if (n > 5) return false;
                    // the &Q each forces, and S36 and S48 (RW, \N)
                    static constexpr uint8_t kMode[6] = {6, 0, 5, 5, 5, 5};
                    static constexpr uint8_t kSyncBits[7] = {0, 1, 2, 3, 8, 9, 10};
                    setBits(kSync, 0, 2, kSyncBits[kMode[n]]);
                    setBits(kSync, 3, 1, kSyncBits[kMode[n]] >> 3);
                    if (n == 2 || n == 3) s_[36] = n == 2 ? 4 : 7, s_[48] = 7;
                    if (n == 4) s_[48] = 0;
                    if (n == 5) s_[36] = 4, s_[48] = 128;
                    return true;
                }
                default: return false;
            }
        case '-':
            if (at >= line.size()) return false;
            switch (line[at++]) {
                case 'K': return field(2, kMnp, 0, 2);
                case 'Q': return field(1, kCompression, 7, 1);
                default: return false;
            }
        default: return false;
    }
}

bool Modem::ampersand(const std::string& line, size_t& at) {
    if (at >= line.size()) return false;
    const char c = line[at++];
    unsigned n = 0;
    number(line, at, n);
    const auto field = [&](unsigned highest, unsigned reg, unsigned shift, unsigned width) {
        if (n > highest) return false;
        setBits(reg, shift, width, n);
        return true;
    };
    switch (c) {
        case 'C': return field(1, kV24, 5, 1);
        case 'D': return field(3, kV24, 3, 2);
        case 'F':
            if (n > 1) return false;
            factory();
            faxClass_ = 0;
            return true;
        case 'G': return field(2, kGeneral23, 6, 2);
        case 'J': return field(1, kV24, 0, 1);
        case 'K': return n != 1 && n != 2 && field(6, kFlow, 0, 3);
        case 'L': return field(1, kSync, 2, 1);
        case 'M': case 'Q':
            if (n > (c == 'M' ? 3u : 6u)) return false;
            // bits 3, 1 and 0: &Q4 on are 100b on
            setBits(kSync, 0, 2, n & 3);
            setBits(kSync, 3, 1, n >> 2);
            return true;
        case 'P': return field(3, kPulse, 3, 2);
        case 'R': return field(1, kV24, 2, 1);
        case 'S': return field(1, kV24, 6, 1);
        case 'T':
            // the loopbacks want a connection, or a data state without one
            if (n == 4 || n == 5) {
                setBits(kGeneral23, 0, 1, n == 4);
                return true;
            }
            return n == 0;
        case 'V': return true;  // its listing is not modelled
        case 'W':
            if (n > 1) return false;
            stored_[n] = s_;
            return true;
        case 'X': return field(2, kSync, 4, 2);
        case 'Y': return n <= 1;
        default: return false;
    }
}

// the fax and modulation commands; a fax's own want a call
bool Modem::plus(const std::string& line, size_t& at) {
    const std::string rest = line.substr(at);
    static const std::string kClass = "FCLASS";
    if (rest.compare(0, kClass.size(), kClass) != 0) return false;
    at += kClass.size();
    if (line.compare(at, 2, "=?") == 0) {
        at += 2;
        information("0,1");  // class 1 only (3400 DN ch. 3)
        return true;
    }
    if (at < line.size() && line[at] == '?') {
        ++at;
        information(std::to_string(faxClass_));
        return true;
    }
    unsigned n = 0;
    if (at >= line.size() || line[at++] != '=' || !number(line, at, n) || n > 1) return false;
    faxClass_ = n;
    return true;
}

bool Modem::registerCommand(const std::string& line, size_t& at) {
    if (at >= line.size()) return true;
    if (line[at] == '?') {
        ++at;
        char text[8];
        std::snprintf(text, sizeof text, "%03u", unsigned(s_[selected_]));
        information(text);
        return true;
    }
    if (line[at] != '=') return true;
    ++at;
    unsigned v = 0;
    number(line, at, v);
    if (std::find(std::begin(kReadOnly), std::end(kReadOnly), selected_) == std::end(kReadOnly)) s_[selected_] = uint8_t(v);
    return true;
}

// --- the line that is not there ---

void Modem::dial(const std::string& digits) {
    offHook_ = true;
    const unsigned level = s_[kSpeaker] >> 4 & 7;
    const bool listens = level == 5 || level == 7;  // X2 and X4 wait for a dial tone
    double seconds = std::max<unsigned>(2, s_[kDialToneWait]);
    if (listens) {
        waitThen(seconds, kNoDialTone);
        return;
    }
    bool commandAfter = false;
    for (char c : digits) {
        if (c == 'W') {  // a tone again, for S7 (RW, the W modifier)
            waitThen(seconds + s_[kCarrierWait], level >= 5 ? kNoDialTone : kNoCarrier);
            return;
        }
        if (c == ',') seconds += s_[kComma];
        else if (std::isdigit(uint8_t(c)) || c == '*' || c == '#') seconds += 2 * s_[kToneLength] / 1000.0;
        else if (c == ';') commandAfter = true;
    }
    if (commandAfter) waitThen(seconds, kOk);
    else waitThen(seconds + s_[kCarrierWait], kNoCarrier);
}

void Modem::waitThen(double seconds, Result r) {
    state_ = Line::Busy;
    waitEvent_ = scheduler_.scheduleAfter(Tick(seconds * double(masterRate_)), [this, r] {
        waitEvent_ = 0;
        finish(r);
    }, "modem line");
}

void Modem::finish(Result r) {
    scheduler_.cancel(waitEvent_);
    waitEvent_ = 0;
    state_ = Line::Header;
    previous_ = 0;
    if (r != kOk) offHook_ = false;
    result(r);
}

// --- characters out ---

void Modem::result(Result r) {
    if (s_[kGeneral] & kQuiet) return;
    const char cr = char(s_[kReturn]), lf = char(s_[kLineFeed]);
    // X0 and X1 have no NO DIALTONE (RW table 3-1)
    if (r == kNoDialTone && (s_[kSpeaker] >> 4 & 7) < 5) r = kNoCarrier;
    if (!(s_[kGeneral] & kVerbose)) {
        say(std::to_string(unsigned(r)) + cr);
        return;
    }
    const char* text = r == kOk ? "OK" : r == kNoCarrier ? "NO CARRIER" : r == kNoDialTone ? "NO DIALTONE" : "ERROR";
    say(std::string{cr, lf} + text + cr + lf);
}

void Modem::information(const std::string& text) {
    const char cr = char(s_[kReturn]), lf = char(s_[kLineFeed]);
    say(std::string{cr, lf} + text + cr + lf);
}

void Modem::say(const std::string& text) {
    out_.insert(out_.end(), text.begin(), text.end());
    pump();
}

void Modem::pump() {
    // &K3 and &K6: the terminal's RTS holds the modem's output
    const bool held = (s_[kFlow] & 7) == 3 && !rts_;
    if (sending_ || out_.empty() || held || !ready_ || !bit_) return;
    sending_ = true;
    constexpr unsigned kCharacterBits = 10;
    sendEvent_ = scheduler_.scheduleAfter(kCharacterBits * bit_, [this] {
        sendEvent_ = 0;
        deliver();
    }, "modem character");
}

void Modem::deliver() {
    sending_ = false;
    uint8_t c = out_.front();
    out_.pop_front();
    bool odd = false;
    for (unsigned i = 0; i < 7; ++i) odd ^= c >> i & 1;
    if (parity_ == Parity::Mark || (parity_ == Parity::Even && odd) || (parity_ == Parity::Odd && !odd)) c |= 0x80;
    const Scc::ReceiverFormat f = scc_.receiverFormat(channel_);
    if (connected_ && f.bit != 0) {
        const double off = double(f.bit) / double(bit_) - 1;
        const bool framingError = off > kSpeedTolerance || off < -kSpeedTolerance;
        const bool ones = odd != bool(c & 0x80);
        scc_.lineCharacter(channel_, c, f.parity && f.dataBits == 7 && ones == f.even, framingError);
    }
    pump();
}

std::string Modem::describe() const {
    char text[160];
    std::snprintf(text, sizeof text, "modem: %s, %s, CTS %s, %llu command lines, last \"AT%s\"",
                  !powered_ ? "off" : reset_ ? "in reset" : ready_ ? "ready" : "starting", offHook_ ? "off hook" : "on hook",
                  ready_ && connected_ ? "on" : "off", commandLines_, last_.c_str());
    return text;
}

}  // namespace happymac
