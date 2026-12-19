// host_router.cpp - a router from an ethernet cable to this computer's network
// references: RFC 826 (ARP), 791 (IP), 768 (UDP), 793 (TCP), 951 (BOOTP),
// 2131 and 2132 (DHCP), 1035 (DNS)

// more sockets than winsock's default 64 in one select
#define FD_SETSIZE 1024
#include "happymac/core/developer.hpp"
#include "happymac/devices/network/host_router.hpp"

#include "happymac/devices/network/ethernet_cable.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <tuple>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace happymac {

namespace {

#ifdef _WIN32
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
bool wouldBlock() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY;
}
void nonBlocking(Socket s) {
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
}
#else
using Socket = int;
const Socket kNoSocket = -1;
void closeSocket(Socket s) { close(s); }
bool wouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS; }
void nonBlocking(Socket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

double seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// --- packet bytes ---

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void put16(std::vector<uint8_t>& v, size_t at, uint16_t x) {
    v[at] = uint8_t(x >> 8);
    v[at + 1] = uint8_t(x);
}
void put32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
    for (int k = 0; k < 4; ++k) v[at + size_t(k)] = uint8_t(x >> (24 - 8 * k));
}
void add16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(uint8_t(x >> 8));
    v.push_back(uint8_t(x));
}
void add32(std::vector<uint8_t>& v, uint32_t x) {
    for (int k = 0; k < 4; ++k) v.push_back(uint8_t(x >> (24 - 8 * k)));
}

// the internet checksum (RFC 1071), over bytes, from a running sum
uint32_t sumBytes(const uint8_t* p, size_t n, uint32_t sum = 0) {
    for (size_t i = 0; i + 1 < n; i += 2) sum += uint32_t(p[i] << 8 | p[i + 1]);
    if (n & 1) sum += uint32_t(p[n - 1] << 8);
    return sum;
}
uint16_t fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return uint16_t(~sum);
}
// the tcp/udp pseudo-header sum
uint32_t pseudo(uint32_t src, uint32_t dst, uint8_t protocol, size_t length) {
    return (src >> 16) + (src & 0xFFFFu) + (dst >> 16) + (dst & 0xFFFFu) + protocol + uint32_t(length);
}

// --- constants ---

constexpr uint16_t kTypeIp = 0x0800, kTypeArp = 0x0806;
constexpr uint8_t kProtoTcp = 6, kProtoUdp = 17;
constexpr size_t kEthHeader = 14, kIpHeader = 20, kTcpHeader = 20, kUdpHeader = 8;
// tcp flags
constexpr uint8_t kFin = 0x01, kSyn = 0x02, kRst = 0x04, kPsh = 0x08, kAck = 0x10;
constexpr uint16_t kBootServer = 67, kBootClient = 68, kDnsPort = 53;
constexpr uint32_t kDhcpCookie = 0x63825363u;
// dhcp message types (RFC 2132 9.6)
constexpr uint8_t kDiscover = 1, kOffer = 2, kRequest = 3, kDecline = 4, kAckMessage = 5, kRelease = 7,
                  kInform = 8;
constexpr uint32_t kLeaseSeconds = 86400;
// the router's station address: locally administered (IEEE 802 U/L bit), "HMRT"
constexpr uint8_t kRouterMac[6] = {0x02, 'H', 'M', 'R', 'T', 0x02};
constexpr uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
// what the router offers and takes in one segment
constexpr uint16_t kRouterMss = 1460;
constexpr uint16_t kDefaultMss = 536;  // RFC 1122 4.2.2.6, with no option
constexpr size_t kBufferLimit = 64 * 1024;
constexpr uint16_t kRouterWindow = 32 * 1024;
constexpr double kFirstRto = 1.5, kLongestRto = 16.0, kGiveUpSeconds = 120.0;
constexpr double kUdpIdleSeconds = 120.0;

}  // namespace

// --- the engine: everything the router thread touches ---

class HostRouter::Engine {
public:
    Engine(HostRouter& owner, std::unique_ptr<LoopbackCable> wire, uint32_t network)
        : owner_(owner), wire_(std::move(wire)), network_(network), router_(network | kRouterHost),
          nameServer_(network | kNameServerHost), dns_(std::make_shared<DnsResults>()) {
        std::random_device seed;
        random_.seed(seed());
        // HAPPYMAC_ROUTER_LOG=FILE: every tcp segment both ways, for diagnosis
        if (const char* path = developerSetting("HAPPYMAC_ROUTER_LOG")) log_ = std::fopen(path, "w");
    }
    ~Engine() {
        for (auto& [k, u] : udp_) closeSocket(u.socket);
        for (auto& [k, t] : tcp_) closeSocket(t.socket);
        if (log_) std::fclose(log_);
    }

    // one pass: wait up to a few milliseconds for anything, then handle it
    void step();

private:
    // --- frames ---
    void frameFromCable(const std::vector<uint8_t>& frame);
    void sendFrame(const uint8_t* dstMac, uint16_t type, const std::vector<uint8_t>& payload);
    void sendIp(uint32_t dst, uint8_t protocol, uint32_t src, const std::vector<uint8_t>& body);
    void sendUdp(uint32_t src, uint16_t srcPort, uint32_t dst, uint16_t dstPort, const std::vector<uint8_t>& data,
                 const uint8_t* dstMac = nullptr);
    void arp(const uint8_t* p, size_t n);
    void ip(const uint8_t* srcMac, const uint8_t* p, size_t n);
    bool ours(uint32_t address) const { return (address & 0xFFFFFF00u) == network_; }
    // the router's own address reaches this computer itself
    uint32_t outward(uint32_t address) const { return address == router_ ? 0x7F000001u : address; }
    uint32_t inward(uint32_t address) const { return address == 0x7F000001u ? router_ : address; }

    // --- bootp and dhcp ---
    void boot(const uint8_t* p, size_t n);
    uint32_t leaseFor(const uint8_t* mac, uint32_t wanted);

    // --- dns ---
    struct DnsResults {
        std::mutex lock;
        std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> done;  // query frame data, answer
    };
    void dnsQuery(uint32_t src, uint16_t srcPort, const uint8_t* p, size_t n);
    void dnsAnswers();

    // --- udp ---
    struct UdpFlow {
        Socket socket = kNoSocket;
        uint32_t mac = 0;
        uint16_t macPort = 0;
        double lastUse = 0;
    };
    void udpOut(uint32_t src, uint16_t srcPort, uint32_t dst, uint16_t dstPort, const uint8_t* data, size_t n);
    void udpIn(UdpFlow& flow);

    // --- tcp ---
    struct TcpKey {
        uint32_t mac, peer;
        uint16_t macPort, peerPort;
        bool operator<(const TcpKey& o) const {
            return std::tie(mac, peer, macPort, peerPort) < std::tie(o.mac, o.peer, o.macPort, o.peerPort);
        }
    };
    enum class TcpState { Connecting, SynSent, Open };
    struct TcpFlow {
        Socket socket = kNoSocket;
        TcpState state = TcpState::Connecting;
        uint32_t rcvNxt = 0;              // next byte wanted from the mac
        uint32_t iss = 0, sndUna = 0, sndNxt = 0;
        uint32_t sndMax = 0;              // the furthest ever sent, past a go-back
        uint32_t finSeq = 0;              // where the fin went, once it has
        bool finEver = false;
        uint32_t window = 0;              // the mac's
        uint16_t mss = kDefaultMss;
        std::deque<uint8_t> toMac;        // from sndUna (with the fin past it once sent)
        std::vector<uint8_t> toHost;
        bool hostEof = false, finSent = false, macFin = false, hostShut = false;
        bool probing = false;             // one byte sent into a closed window
        double lastSend = 0, rto = kFirstRto, firstUnacked = 0;
    };
    void tcpFromMac(uint32_t src, uint32_t dst, const uint8_t* p, size_t n);
    void tcpSegment(const TcpKey& k, TcpFlow& f, uint8_t flags, uint32_t seq, const uint8_t* data, size_t n,
                    bool mssOption = false);
    void tcpReset(uint32_t mac, uint16_t macPort, uint32_t peer, uint16_t peerPort, uint32_t seq, uint32_t ack,
                  bool withAck);
    void tcpPump(const TcpKey& k, TcpFlow& f, double now);
    bool tcpHost(const TcpKey& k, TcpFlow& f, bool readable, bool writable, bool failed);

    HostRouter& owner_;
    std::unique_ptr<LoopbackCable> wire_;
    uint32_t network_, router_, nameServer_;
    std::map<uint32_t, std::array<uint8_t, 6>> macs_;          // ip -> station address
    std::map<std::array<uint8_t, 6>, uint32_t> leases_;        // station address -> ip
    std::map<std::pair<uint32_t, uint16_t>, UdpFlow> udp_;
    std::map<TcpKey, TcpFlow> tcp_;
    std::shared_ptr<DnsResults> dns_;
    uint16_t ipId_ = 1;
    std::mt19937 random_;
    std::FILE* log_ = nullptr;
    void logSegment(const char* way, const uint8_t* t, size_t n, const char* note = "") {
        if (!log_) return;
        const size_t header = size_t(t[12] >> 4) * 4;
        std::fprintf(log_, "%.3f %s %u>%u seq %u ack %u len %u win %u %s%s%s%s%s %s\n", seconds(), way, get16(t),
                     get16(t + 2), get32(t + 4), get32(t + 8), unsigned(n - header), get16(t + 14),
                     (t[13] & kSyn) ? "S" : "", (t[13] & kAck) ? "A" : "", (t[13] & kFin) ? "F" : "",
                     (t[13] & kRst) ? "R" : "", (t[13] & kPsh) ? "P" : "", note);
        std::fflush(log_);
    }
};

// --- the cable side ---

void HostRouter::Engine::step() {
    fd_set readable, writable, failed;
    FD_ZERO(&readable);
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    const Socket wire = Socket(wire_->nativeSocket());
    FD_SET(wire, &readable);
    Socket highest = wire;
    auto watch = [&](Socket s, bool read, bool write) {
        if (read) FD_SET(s, &readable);
        if (write) FD_SET(s, &writable);
        FD_SET(s, &failed);
        highest = std::max(highest, s);
    };
    for (auto& [k, u] : udp_) watch(u.socket, true, false);
    for (auto& [k, t] : tcp_) {
        const bool connecting = t.state == TcpState::Connecting;
        const bool room = t.toMac.size() < kBufferLimit && !t.hostEof && !connecting;
        watch(t.socket, room, connecting || !t.toHost.empty());
    }
    timeval wait{0, 5000};
    const int ready = select(int(highest + 1), &readable, &writable, &failed, &wait);
    const double now = seconds();

    std::vector<uint8_t> frame;
    for (int n = 0; n < 256 && wire_->receive(frame); ++n) frameFromCable(frame);

    if (ready > 0) {
        for (auto it = udp_.begin(); it != udp_.end(); ++it)
            if (FD_ISSET(it->second.socket, &readable)) udpIn(it->second);
        for (auto it = tcp_.begin(); it != tcp_.end();) {
            const Socket s = it->second.socket;
            const bool keep = tcpHost(it->first, it->second, FD_ISSET(s, &readable) != 0,
                                      FD_ISSET(s, &writable) != 0, FD_ISSET(s, &failed) != 0);
            if (keep) {
                ++it;
            } else {
                closeSocket(it->second.socket);
                it = tcp_.erase(it);
            }
        }
    }
    for (auto it = tcp_.begin(); it != tcp_.end();) {
        tcpPump(it->first, it->second, now);
        const TcpFlow& f = it->second;
        const bool done = f.state == TcpState::Open && f.finSent && f.sndUna == f.sndNxt && f.macFin &&
                          f.toHost.empty();
        const bool stuck = f.sndUna != f.sndNxt && f.firstUnacked > 0 && now - f.firstUnacked > kGiveUpSeconds;
        if (done || stuck) {
            if (stuck) tcpReset(it->first.mac, it->first.macPort, it->first.peer, it->first.peerPort, f.sndNxt,
                                f.rcvNxt, true);
            closeSocket(f.socket);
            it = tcp_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = udp_.begin(); it != udp_.end();) {
        if (now - it->second.lastUse > kUdpIdleSeconds) {
            closeSocket(it->second.socket);
            it = udp_.erase(it);
        } else {
            ++it;
        }
    }
    dnsAnswers();
}

void HostRouter::Engine::frameFromCable(const std::vector<uint8_t>& frame) {
    // the chips send the fcs; a frame whose fcs is wrong was damaged
    if (frame.size() < kEthHeader + 4) return;
    const size_t n = frame.size() - 4;
    const uint32_t fcs = ethernet::fcs(std::vector<uint8_t>(frame.begin(), frame.begin() + long(n)));
    for (int k = 0; k < 4; ++k)
        if (frame[n + size_t(k)] != uint8_t(fcs >> (8 * k))) return;
    const uint8_t* p = frame.data();
    const bool forUs = std::memcmp(p, kRouterMac, 6) == 0 || std::memcmp(p, kBroadcastMac, 6) == 0;
    if (!forUs) return;
    ++owner_.framesIn_;
    const uint16_t type = get16(p + 12);
    if (type == kTypeArp) arp(p + kEthHeader, n - kEthHeader);
    else if (type == kTypeIp) ip(p + 6, p + kEthHeader, n - kEthHeader);
}

void HostRouter::Engine::sendFrame(const uint8_t* dstMac, uint16_t type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> f(dstMac, dstMac + 6);
    f.insert(f.end(), kRouterMac, kRouterMac + 6);
    add16(f, type);
    f.insert(f.end(), payload.begin(), payload.end());
    // padded to the shortest frame, then the fcs, least significant byte first
    if (f.size() < ethernet::kMinimumFrame - 4) f.resize(ethernet::kMinimumFrame - 4, 0);
    const uint32_t fcs = ethernet::fcs(f);
    for (int k = 0; k < 4; ++k) f.push_back(uint8_t(fcs >> (8 * k)));
    wire_->send(f);
    ++owner_.framesOut_;
}

void HostRouter::Engine::sendIp(uint32_t dst, uint8_t protocol, uint32_t src, const std::vector<uint8_t>& body) {
    std::vector<uint8_t> p(kIpHeader, 0);
    p[0] = 0x45;
    put16(p, 2, uint16_t(kIpHeader + body.size()));
    put16(p, 4, ipId_++);
    p[8] = 64;
    p[9] = protocol;
    put32(p, 12, src);
    put32(p, 16, dst);
    put16(p, 10, fold(sumBytes(p.data(), kIpHeader)));
    p.insert(p.end(), body.begin(), body.end());
    const auto mac = macs_.find(dst);
    sendFrame(mac != macs_.end() ? mac->second.data() : kBroadcastMac, kTypeIp, p);
}

void HostRouter::Engine::sendUdp(uint32_t src, uint16_t srcPort, uint32_t dst, uint16_t dstPort,
                                 const std::vector<uint8_t>& data, const uint8_t* dstMac) {
    std::vector<uint8_t> u(kUdpHeader, 0);
    put16(u, 0, srcPort);
    put16(u, 2, dstPort);
    put16(u, 4, uint16_t(kUdpHeader + data.size()));
    u.insert(u.end(), data.begin(), data.end());
    uint16_t sum = fold(sumBytes(u.data(), u.size(), pseudo(src, dst, kProtoUdp, u.size())));
    put16(u, 6, sum ? sum : 0xFFFF);
    if (!dstMac) {
        sendIp(dst, kProtoUdp, src, u);
        return;
    }
    // to a station that has no address yet: straight to its station address
    std::vector<uint8_t> p(kIpHeader, 0);
    p[0] = 0x45;
    put16(p, 2, uint16_t(kIpHeader + u.size()));
    put16(p, 4, ipId_++);
    p[8] = 64;
    p[9] = kProtoUdp;
    put32(p, 12, src);
    put32(p, 16, dst);
    put16(p, 10, fold(sumBytes(p.data(), kIpHeader)));
    p.insert(p.end(), u.begin(), u.end());
    sendFrame(dstMac, kTypeIp, p);
}

void HostRouter::Engine::arp(const uint8_t* p, size_t n) {
    // ethernet and ip only (RFC 826)
    if (n < 28 || get16(p) != 1 || get16(p + 2) != kTypeIp || p[4] != 6 || p[5] != 4) return;
    const uint16_t op = get16(p + 6);
    const uint32_t senderIp = get32(p + 14), targetIp = get32(p + 24);
    if (senderIp != 0 && ours(senderIp)) std::copy(p + 8, p + 14, macs_[senderIp].begin());
    // the router answers for itself and its name server only
    if (op != 1 || (targetIp != router_ && targetIp != nameServer_)) return;
    std::vector<uint8_t> r(28, 0);
    put16(r, 0, 1);
    put16(r, 2, kTypeIp);
    r[4] = 6;
    r[5] = 4;
    put16(r, 6, 2);
    std::copy(kRouterMac, kRouterMac + 6, r.begin() + 8);
    put32(r, 14, targetIp);
    std::copy(p + 8, p + 14, r.begin() + 18);
    put32(r, 24, senderIp);
    sendFrame(p + 8, kTypeArp, r);
}

void HostRouter::Engine::ip(const uint8_t* srcMac, const uint8_t* p, size_t n) {
    if (n < kIpHeader || (p[0] >> 4) != 4) return;
    const size_t header = size_t(p[0] & 0x0F) * 4;
    const size_t total = get16(p + 2);
    if (header < kIpHeader || total < header || total > n) return;
    if (fold(sumBytes(p, header)) != 0) return;
    // fragments are not put back together
    if (get16(p + 6) & 0x3FFF) return;
    const uint32_t src = get32(p + 12), dst = get32(p + 16);
    const uint8_t protocol = p[9];
    if (src != 0 && ours(src)) std::copy(srcMac, srcMac + 6, macs_[src].begin());
    const uint8_t* body = p + header;
    const size_t bytes = total - header;
    if (protocol == kProtoUdp && bytes >= kUdpHeader) {
        const uint16_t srcPort = get16(body), dstPort = get16(body + 2);
        const size_t length = get16(body + 4);
        if (length < kUdpHeader || length > bytes) return;
        if (get16(body + 6) != 0 && fold(sumBytes(body, length, pseudo(src, dst, kProtoUdp, length))) != 0) return;
        if (dstPort == kBootServer && srcPort == kBootClient) {
            boot(body + kUdpHeader, length - kUdpHeader);
            return;
        }
        if (dst == nameServer_ && dstPort == kDnsPort) {
            dnsQuery(src, srcPort, body + kUdpHeader, length - kUdpHeader);
            return;
        }
        if (!ours(src) || dst == 0xFFFFFFFFu || (ours(dst) && dst != router_) || (dst >> 28) == 0xE) return;
        udpOut(src, srcPort, dst, dstPort, body + kUdpHeader, length - kUdpHeader);
    } else if (protocol == kProtoTcp && bytes >= kTcpHeader) {
        if (!ours(src) || (ours(dst) && dst != router_)) return;
        if (fold(sumBytes(body, bytes, pseudo(src, dst, kProtoTcp, bytes))) != 0) return;
        tcpFromMac(src, dst, body, bytes);
    }
}

// --- bootp and dhcp ---

uint32_t HostRouter::Engine::leaseFor(const uint8_t* mac, uint32_t wanted) {
    std::array<uint8_t, 6> key;
    std::copy(mac, mac + 6, key.begin());
    if (auto it = leases_.find(key); it != leases_.end()) return it->second;
    auto taken = [&](uint32_t a) {
        for (const auto& [m, ip] : leases_)
            if (ip == a) return true;
        return false;
    };
    const uint32_t first = network_ | kFirstLeaseHost;
    uint32_t give = 0;
    if (ours(wanted) && wanted >= first && (wanted & 0xFF) < 255 && !taken(wanted)) give = wanted;
    for (uint32_t a = first; !give && (a & 0xFF) < 255; ++a)
        if (!taken(a)) give = a;
    if (give) leases_[key] = give;
    return give;
}

void HostRouter::Engine::boot(const uint8_t* p, size_t n) {
    // the fixed part (RFC 951), then the options (RFC 2132)
    constexpr size_t kFixed = 236;
    if (n < kFixed || p[0] != 1 || p[1] != 1 || p[2] != 6) return;
    const uint8_t* chaddr = p + 28;
    uint8_t type = 0;
    uint32_t wanted = get32(p + 12);  // ciaddr
    if (n >= kFixed + 4 && get32(p + kFixed) == kDhcpCookie) {
        for (size_t i = kFixed + 4; i < n;) {
            const uint8_t code = p[i];
            if (code == 255) break;
            if (code == 0) { ++i; continue; }
            if (i + 1 >= n || i + 2 + p[i + 1] > n) break;
            const uint8_t len = p[i + 1];
            if (code == 53 && len >= 1) type = p[i + 2];
            if (code == 50 && len >= 4) wanted = get32(p + i + 2);
            i += 2 + len;
        }
    }
    if (type == kRelease || type == kDecline) return;
    const uint32_t lease = type == kInform ? get32(p + 12) : leaseFor(chaddr, wanted);
    if (!lease) return;
    std::vector<uint8_t> r(kFixed, 0);
    r[0] = 2;  // a reply
    r[1] = 1;
    r[2] = 6;
    std::copy(p + 4, p + 8, r.begin() + 4);    // xid
    std::copy(p + 10, p + 12, r.begin() + 10); // flags
    std::copy(p + 12, p + 16, r.begin() + 12); // ciaddr
    if (type != kInform) put32(r, 16, lease);  // yiaddr
    put32(r, 20, router_);                     // siaddr
    std::copy(p + 24, p + 28, r.begin() + 24); // giaddr
    std::copy(chaddr, chaddr + 16, r.begin() + 28);
    add32(r, kDhcpCookie);
    auto option = [&](uint8_t code, std::initializer_list<uint32_t> longs) {
        r.push_back(code);
        r.push_back(uint8_t(longs.size() * 4));
        for (uint32_t x : longs) add32(r, x);
    };
    if (type) {
        r.push_back(53);
        r.push_back(1);
        r.push_back(type == kDiscover ? kOffer : kAckMessage);
        option(54, {router_});
        if (type != kInform) option(51, {kLeaseSeconds});
    }
    option(1, {0xFFFFFF00u});
    option(3, {router_});
    option(6, {nameServer_});
    r.push_back(255);
    // bootp's vendor area is 64 bytes, so a reply is at least 300
    if (r.size() < kFixed + 64) r.resize(kFixed + 64, 0);
    if (type != kInform) std::copy(chaddr, chaddr + 6, macs_[lease].begin());
    // to the station's own address: it may not take frames for an ip it has not got
    sendUdp(router_, kBootServer, type == kInform ? lease : 0xFFFFFFFFu, kBootClient, r,
            type == kInform ? nullptr : chaddr);
}

// --- dns ---

void HostRouter::Engine::dnsQuery(uint32_t src, uint16_t srcPort, const uint8_t* p, size_t n) {
    // one question; its name and type read here, looked up on a thread of its own
    if (n < 12 || get16(p + 4) != 1) return;
    std::string name;
    size_t i = 12;
    while (i < n && p[i] != 0) {
        const uint8_t len = p[i];
        if (len > 63 || i + 1 + len > n) return;
        if (!name.empty()) name += '.';
        name.append(reinterpret_cast<const char*>(p + i + 1), len);
        i += 1 + len;
    }
    if (i + 5 > n) return;
    const size_t questionEnd = i + 5;
    const uint16_t qtype = get16(p + i + 1), qclass = get16(p + i + 3);
    std::vector<uint8_t> query(p, p + questionEnd);
    // where the answer goes, ahead of the query
    std::vector<uint8_t> key(8);
    put32(key, 0, src);
    put16(key, 4, srcPort);
    auto results = dns_;
    std::thread([results, key, query, name, qtype, qclass] {
        std::vector<uint32_t> addresses;
        if (qtype == 1 && qclass == 1 && !name.empty()) {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            addrinfo* found = nullptr;
            if (getaddrinfo(name.c_str(), nullptr, &hints, &found) == 0) {
                for (addrinfo* a = found; a; a = a->ai_next) {
                    const uint32_t ip = ntohl(reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr.s_addr);
                    if (std::find(addresses.begin(), addresses.end(), ip) == addresses.end()) addresses.push_back(ip);
                }
                freeaddrinfo(found);
            }
        }
        // the answer: the query's header and question, then an A record each
        std::vector<uint8_t> a = query;
        const bool failed = qtype == 1 && qclass == 1 && addresses.empty();
        a[2] = uint8_t(0x80 | (query[2] & 0x01));  // a response; RD copied
        a[3] = uint8_t(0x80 | (failed ? 3 : 0));    // RA; NXDOMAIN when nothing was found
        put16(a, 6, uint16_t(addresses.size()));
        put16(a, 8, 0);
        put16(a, 10, 0);
        for (uint32_t ip : addresses) {
            add16(a, 0xC00C);  // the question's name
            add16(a, 1);
            add16(a, 1);
            add32(a, 60);
            add16(a, 4);
            add32(a, ip);
        }
        std::lock_guard<std::mutex> hold(results->lock);
        results->done.push_back({key, a});
    }).detach();
}

void HostRouter::Engine::dnsAnswers() {
    std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> done;
    {
        std::lock_guard<std::mutex> hold(dns_->lock);
        done.swap(dns_->done);
    }
    for (const auto& [key, answer] : done) sendUdp(nameServer_, kDnsPort, get32(key.data()), get16(key.data() + 4), answer);
}

// --- udp ---

void HostRouter::Engine::udpOut(uint32_t src, uint16_t srcPort, uint32_t dst, uint16_t dstPort, const uint8_t* data,
                                size_t n) {
    auto key = std::make_pair(src, srcPort);
    auto it = udp_.find(key);
    if (it == udp_.end()) {
        UdpFlow f;
        f.socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (f.socket == kNoSocket) return;
        nonBlocking(f.socket);
        sockaddr_in any{};
        any.sin_family = AF_INET;
        bind(f.socket, reinterpret_cast<const sockaddr*>(&any), sizeof any);
        f.mac = src;
        f.macPort = srcPort;
        it = udp_.emplace(key, f).first;
    }
    it->second.lastUse = seconds();
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(dstPort);
    to.sin_addr.s_addr = htonl(outward(dst));
    sendto(it->second.socket, reinterpret_cast<const char*>(data), int(n), 0, reinterpret_cast<const sockaddr*>(&to),
           sizeof to);
}

void HostRouter::Engine::udpIn(UdpFlow& flow) {
    uint8_t buffer[65536];
    for (;;) {
        sockaddr_in from{};
#ifdef _WIN32
        int fromBytes = sizeof from;
#else
        socklen_t fromBytes = sizeof from;
#endif
        const int n = int(recvfrom(flow.socket, reinterpret_cast<char*>(buffer), int(sizeof buffer), 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromBytes));
        if (n < 0) return;
        // one ethernet frame's worth, unfragmented
        if (size_t(n) > 1500 - kIpHeader - kUdpHeader) continue;
        flow.lastUse = seconds();
        sendUdp(inward(ntohl(from.sin_addr.s_addr)), ntohs(from.sin_port), flow.mac, flow.macPort,
                std::vector<uint8_t>(buffer, buffer + n));
    }
}

// --- tcp ---

void HostRouter::Engine::tcpReset(uint32_t mac, uint16_t macPort, uint32_t peer, uint16_t peerPort, uint32_t seq,
                                  uint32_t ack, bool withAck) {
    std::vector<uint8_t> t(kTcpHeader, 0);
    put16(t, 0, peerPort);
    put16(t, 2, macPort);
    put32(t, 4, seq);
    put32(t, 8, withAck ? ack : 0);
    t[12] = 5 << 4;
    t[13] = uint8_t(kRst | (withAck ? kAck : 0));
    const uint32_t src = inward(peer);
    put16(t, 16, fold(sumBytes(t.data(), t.size(), pseudo(src, mac, kProtoTcp, t.size()))));
    logSegment("out", t.data(), t.size(), "reset");
    sendIp(mac, kProtoTcp, src, t);
}

void HostRouter::Engine::tcpSegment(const TcpKey& k, TcpFlow& f, uint8_t flags, uint32_t seq, const uint8_t* data,
                                    size_t n, bool mssOption) {
    std::vector<uint8_t> t(kTcpHeader, 0);
    put16(t, 0, k.peerPort);
    put16(t, 2, k.macPort);
    put32(t, 4, seq);
    put32(t, 8, f.rcvNxt);
    t[13] = uint8_t(flags | kAck);
    const size_t room = kBufferLimit > f.toHost.size() ? kBufferLimit - f.toHost.size() : 0;
    put16(t, 14, uint16_t(std::min<size_t>(room, kRouterWindow)));
    if (mssOption) {
        t.push_back(2);
        t.push_back(4);
        add16(t, kRouterMss);
    }
    t[12] = uint8_t((t.size() / 4) << 4);
    t.insert(t.end(), data, data + n);
    const uint32_t src = inward(k.peer);
    put16(t, 16, fold(sumBytes(t.data(), t.size(), pseudo(src, k.mac, kProtoTcp, t.size()))));
    logSegment("out", t.data(), t.size());
    sendIp(k.mac, kProtoTcp, src, t);
}

void HostRouter::Engine::tcpFromMac(uint32_t src, uint32_t dst, const uint8_t* p, size_t n) {
    const size_t header = size_t(p[12] >> 4) * 4;
    if (header < kTcpHeader || header > n) return;
    logSegment("in ", p, n);
    const TcpKey k{src, dst, get16(p), get16(p + 2)};
    const uint32_t seq = get32(p + 4), ack = get32(p + 8);
    const uint8_t flags = p[13];
    const uint32_t window = get16(p + 14);
    const uint8_t* data = p + header;
    const size_t bytes = n - header;
    auto it = tcp_.find(k);
    if (it == tcp_.end()) {
        if (flags & kRst) return;
        if (!(flags & kSyn) || (flags & kAck)) {
            // nothing here: refuse (RFC 793 p. 36)
            if (flags & kAck) tcpReset(src, k.macPort, dst, k.peerPort, ack, 0, false);
            else tcpReset(src, k.macPort, dst, k.peerPort, 0, seq + uint32_t(bytes) + ((flags & kFin) ? 1 : 0), true);
            return;
        }
        TcpFlow f;
        f.socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (f.socket == kNoSocket) return;
        nonBlocking(f.socket);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(k.peerPort);
        to.sin_addr.s_addr = htonl(outward(dst));
        if (connect(f.socket, reinterpret_cast<const sockaddr*>(&to), sizeof to) != 0 && !wouldBlock()) {
            closeSocket(f.socket);
            tcpReset(src, k.macPort, dst, k.peerPort, 0, seq + 1, true);
            return;
        }
        f.rcvNxt = seq + 1;
        f.window = window;
        // the maximum segment size option
        for (size_t i = kTcpHeader; i < header;) {
            const uint8_t kind = p[i];
            if (kind == 0) break;
            if (kind == 1) { ++i; continue; }
            if (i + 1 >= header || p[i + 1] < 2) break;
            if (kind == 2 && p[i + 1] == 4 && i + 4 <= header) f.mss = get16(p + i + 2);
            i += p[i + 1];
        }
        f.mss = std::clamp<uint16_t>(f.mss, 64, kRouterMss);
        f.iss = uint32_t(random_());
        f.sndUna = f.sndNxt = f.iss;
        tcp_.emplace(k, std::move(f));
        ++owner_.connections_;
        return;
    }
    TcpFlow& f = it->second;
    if (flags & kRst) {
        closeSocket(f.socket);
        tcp_.erase(it);
        return;
    }
    if (flags & kSyn) {
        // its syn again: our syn-ack was lost
        if (f.state == TcpState::SynSent) tcpSegment(k, f, kSyn, f.iss, nullptr, 0, true);
        return;
    }
    if (f.state == TcpState::Connecting) return;
    if (flags & kAck) {
        // acknowledged bytes leave the queue; the syn and fin count one each
        const uint32_t acked = ack - f.sndUna;
        if (acked > 0 && acked <= f.sndMax - f.sndUna) {
            uint32_t drop = acked;
            if (f.state == TcpState::SynSent) {
                f.state = TcpState::Open;
                --drop;
            }
            const bool finAcked = f.finEver && ack == f.finSeq + 1;
            if (finAcked) --drop;
            f.toMac.erase(f.toMac.begin(), f.toMac.begin() + long(std::min<size_t>(drop, f.toMac.size())));
            f.sndUna = ack;
            // taken beyond what a go-back has sent again so far
            if (int32_t(f.sndNxt - ack) < 0) f.sndNxt = ack;
            if (finAcked) f.finSent = true;
            f.rto = kFirstRto;
            f.firstUnacked = f.sndUna == f.sndNxt ? 0 : seconds();
            f.probing = false;
        }
        // a probe refused, and the window open again: send its byte again first (RFC 793 p. 42)
        if (f.probing && ack == f.sndUna && window > 0) {
            f.sndNxt = f.sndUna;
            f.probing = false;
        }
        f.window = window;
    }
    if (f.state != TcpState::Open) return;
    // bytes in order are taken; others answered with what is wanted
    bool answer = false;
    if (bytes > 0 || (flags & kFin)) {
        if (seq == f.rcvNxt && f.toHost.size() + bytes <= kBufferLimit && !f.macFin) {
            f.toHost.insert(f.toHost.end(), data, data + bytes);
            f.rcvNxt += uint32_t(bytes);
            if (flags & kFin) {
                f.macFin = true;
                f.rcvNxt += 1;
            }
        }
        answer = true;
    }
    if (answer) tcpSegment(k, f, 0, f.sndNxt, nullptr, 0);
}

bool HostRouter::Engine::tcpHost(const TcpKey& k, TcpFlow& f, bool readable, bool writable, bool failed) {
    if (f.state == TcpState::Connecting) {
        int error = 0;
#ifdef _WIN32
        int size = sizeof error;
#else
        socklen_t size = sizeof error;
#endif
        getsockopt(f.socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
        if (failed || error) {
            tcpReset(k.mac, k.macPort, k.peer, k.peerPort, 0, f.rcvNxt, true);
            return false;
        }
        if (!writable) return true;
        // connected: answer the mac's syn
        f.state = TcpState::SynSent;
        f.sndNxt = f.sndMax = f.iss + 1;
        f.lastSend = seconds();
        f.firstUnacked = f.lastSend;
        tcpSegment(k, f, kSyn, f.iss, nullptr, 0, true);
        return true;
    }
    if (writable && !f.toHost.empty()) {
        const int n = int(send(f.socket, reinterpret_cast<const char*>(f.toHost.data()), int(f.toHost.size()), 0));
        if (n > 0) {
            const bool wasFull = f.toHost.size() >= kBufferLimit / 2;
            f.toHost.erase(f.toHost.begin(), f.toHost.begin() + n);
            // the window opened: say so
            if (wasFull && f.state == TcpState::Open) tcpSegment(k, f, 0, f.sndNxt, nullptr, 0);
        } else if (n < 0 && !wouldBlock()) {
            tcpReset(k.mac, k.macPort, k.peer, k.peerPort, f.sndNxt, f.rcvNxt, true);
            return false;
        }
    }
    if (f.macFin && f.toHost.empty() && !f.hostShut) {
#ifdef _WIN32
        shutdown(f.socket, SD_SEND);
#else
        shutdown(f.socket, SHUT_WR);
#endif
        f.hostShut = true;
    }
    if (readable && !f.hostEof) {
        uint8_t buffer[16384];
        const size_t room = kBufferLimit - std::min(kBufferLimit, f.toMac.size());
        const int n = int(recv(f.socket, reinterpret_cast<char*>(buffer), int(std::min(room, sizeof buffer)), 0));
        if (n > 0) {
            f.toMac.insert(f.toMac.end(), buffer, buffer + n);
        } else if (n == 0) {
            f.hostEof = true;
        } else if (!wouldBlock()) {
            tcpReset(k.mac, k.macPort, k.peer, k.peerPort, f.sndNxt, f.rcvNxt, true);
            return false;
        }
    }
    return true;
}

void HostRouter::Engine::tcpPump(const TcpKey& k, TcpFlow& f, double now) {
    if (f.state == TcpState::Connecting) return;
    if (f.state == TcpState::SynSent) {
        if (now - f.lastSend > f.rto) {
            tcpSegment(k, f, kSyn, f.iss, nullptr, 0, true);
            f.lastSend = now;
            f.rto = std::min(f.rto * 2, kLongestRto);
        }
        return;
    }
    // go back to the first unacknowledged byte when the mac has been silent too long
    if (f.sndNxt != f.sndUna && now - f.lastSend > f.rto) {
        f.sndNxt = f.sndUna;
        if (f.finSent) f.finSent = false;
        f.rto = std::min(f.rto * 2, kLongestRto);
    }
    // a closed window is probed with one byte once a timeout has passed
    uint32_t window = f.window;
    if (window == 0 && f.sndNxt == f.sndUna && !f.toMac.empty() && now - f.lastSend > f.rto) {
        window = 1;
        f.probing = true;
    }
    for (;;) {
        const uint32_t sent = f.sndNxt - f.sndUna;
        const size_t pending = f.toMac.size() > sent ? f.toMac.size() - sent : 0;
        const uint32_t open = window > sent ? window - sent : 0;
        const size_t n = std::min<size_t>({pending, open, f.mss});
        if (n == 0) break;
        std::vector<uint8_t> data(f.toMac.begin() + long(sent), f.toMac.begin() + long(sent + n));
        tcpSegment(k, f, kPsh, f.sndNxt, data.data(), n);
        if (f.sndNxt == f.sndUna) f.firstUnacked = now;
        f.sndNxt += uint32_t(n);
        if (int32_t(f.sndNxt - f.sndMax) > 0) f.sndMax = f.sndNxt;
        f.lastSend = now;
    }
    // everything sent and the host done: the fin
    if (f.hostEof && !f.finSent && f.sndNxt - f.sndUna == f.toMac.size()) {
        tcpSegment(k, f, kFin, f.sndNxt, nullptr, 0);
        if (f.sndNxt == f.sndUna) f.firstUnacked = now;
        f.finSeq = f.sndNxt;
        f.finEver = true;
        f.sndNxt += 1;
        if (int32_t(f.sndNxt - f.sndMax) > 0) f.sndMax = f.sndNxt;
        f.finSent = true;
        f.lastSend = now;
    }
}

// --- the router ---

std::unique_ptr<HostRouter> HostRouter::start(unsigned cable, uint32_t network, std::string& error, bool* taken) {
    if (taken) *taken = false;
    if ((network & 0xFFu) != 0) {
        error = "the network must end in .0";
        return nullptr;
    }
    auto wire = LoopbackCable::joinAt(cable, LoopbackCable::kRouterStation, error);
    if (!wire) {
        if (taken && error.find("is taken") != std::string::npos) *taken = true;
        return nullptr;
    }
    return std::unique_ptr<HostRouter>(new HostRouter(cable, network, std::move(wire)));
}

HostRouter::HostRouter(unsigned cable, uint32_t network, std::unique_ptr<LoopbackCable> wire)
    : cable_(cable), network_(network), engine_(std::make_unique<Engine>(*this, std::move(wire), network)) {
    thread_ = std::thread([this] { run(); });
}

HostRouter::~HostRouter() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void HostRouter::run() {
    while (!stop_) engine_->step();
}

std::string HostRouter::dotted(uint32_t a) {
    return std::to_string(a >> 24) + "." + std::to_string((a >> 16) & 0xFF) + "." + std::to_string((a >> 8) & 0xFF) +
           "." + std::to_string(a & 0xFF);
}

bool HostRouter::parseDotted(const std::string& text, uint32_t& address) {
    uint32_t a = 0;
    int parts = 0;
    size_t i = 0;
    while (parts < 4) {
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
        uint32_t part = 0;
        int digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 4) {
            part = part * 10 + uint32_t(text[i] - '0');
            ++i;
            ++digits;
        }
        if (part > 255) return false;
        a = a << 8 | part;
        ++parts;
        if (parts < 4) {
            if (i >= text.size() || text[i] != '.') return false;
            ++i;
        }
    }
    if (i != text.size()) return false;
    address = a;
    return true;
}

std::string HostRouter::summary() const {
    return "router to this computer's network on cable " + std::to_string(cable_) + ": " + dotted(network_) +
           "/24, " + std::to_string(framesIn_) + " frames in, " + std::to_string(framesOut_) + " out, " +
           std::to_string(connections_) + " TCP connections";
}

}  // namespace happymac
