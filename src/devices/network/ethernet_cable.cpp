// ethernet_cable.cpp - the loopback udp ethernet cable
// references: IEEE 802.3

#include "happymac/devices/network/ethernet_cable.hpp"

#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace happymac {

namespace {

// magic prefix, so stray datagrams are ignored
constexpr uint8_t kMagic[4] = {'H', 'M', 'E', 'N'};
// largest datagram; 802.3 frames are 1518
constexpr size_t kLargestDatagram = 4096;
// a large receive buffer for bursts
constexpr int kReceiveBufferBytes = 1 << 20;

#ifdef _WIN32
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
bool startSockets(std::string& error) {
    static bool started = false;
    if (started) return true;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        error = "the network sockets could not be started";
        return false;
    }
    started = true;
    return true;
}
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
using Socket = int;
const Socket kNoSocket = -1;
void closeSocket(Socket s) { close(s); }
bool startSockets(std::string&) { return true; }
#endif

sockaddr_in loopback(uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

}  // namespace

std::unique_ptr<LoopbackCable> LoopbackCable::join(unsigned number, std::string& error) {
    for (unsigned station = 0; station < kRouterStation; ++station) {
        bool taken = false;
        auto cable = joinPlace(number, station, error, taken);
        if (cable || !taken) return cable;
    }
    error = "every place on Ethernet cable " + std::to_string(number) + " is taken (" +
            std::to_string(kRouterStation) + " machines)";
    return nullptr;
}

std::unique_ptr<LoopbackCable> LoopbackCable::joinAt(unsigned number, unsigned station, std::string& error) {
    bool taken = false;
    auto cable = joinPlace(number, station, error, taken);
    if (!cable && taken) error = "place " + std::to_string(station + 1) + " on Ethernet cable " +
                                 std::to_string(number) + " is taken";
    return cable;
}

std::unique_ptr<LoopbackCable> LoopbackCable::joinPlace(unsigned number, unsigned station, std::string& error,
                                                         bool& taken) {
    taken = false;
    if (number < 1 || number > kLoopbackCables || station >= kLoopbackStations) {
        error = "there is no Ethernet cable " + std::to_string(number);
        return nullptr;
    }
    if (!startSockets(error)) return nullptr;
    {
        const Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == kNoSocket) {
            error = "a network socket could not be made";
            return nullptr;
        }
        const uint16_t port = uint16_t(kFirstPort + (number - 1) * kLoopbackStations + station);
#ifdef _WIN32
        // no other program may share the port
        BOOL exclusive = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
                   sizeof exclusive);
#endif
        sockaddr_in a = loopback(port);
        if (bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
            closeSocket(s);
            taken = true;  // another machine is this station
            return nullptr;
        }
        int size = kReceiveBufferBytes;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&size), sizeof size);
#ifdef _WIN32
        u_long nonBlocking = 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
        // ignore icmp port unreachable from empty stations
        BOOL report = FALSE;
        DWORD returned = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &report, sizeof report, nullptr, 0, &returned, nullptr, nullptr);
#else
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
        return std::unique_ptr<LoopbackCable>(new LoopbackCable(number, station, uintptr_t(s)));
    }
}

LoopbackCable::~LoopbackCable() { closeSocket(Socket(socket_)); }

void LoopbackCable::send(const std::vector<uint8_t>& frame) {
    std::vector<uint8_t> datagram(sizeof kMagic + frame.size());
    std::memcpy(datagram.data(), kMagic, sizeof kMagic);
    if (!frame.empty()) std::memcpy(datagram.data() + sizeof kMagic, frame.data(), frame.size());
    for (unsigned station = 0; station < kLoopbackStations; ++station) {
        if (station == station_) continue;
        sockaddr_in a = loopback(port(station));
        sendto(Socket(socket_), reinterpret_cast<const char*>(datagram.data()), int(datagram.size()), 0,
               reinterpret_cast<const sockaddr*>(&a), sizeof a);
    }
    ++sent_;
}

bool LoopbackCable::receive(std::vector<uint8_t>& frame) {
    uint8_t buffer[kLargestDatagram];
    for (;;) {
        sockaddr_in from{};
#ifdef _WIN32
        int fromBytes = sizeof from;
#else
        socklen_t fromBytes = sizeof from;
#endif
        const int n = int(recvfrom(Socket(socket_), reinterpret_cast<char*>(buffer), int(sizeof buffer), 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromBytes));
        if (n < 0) {
#ifdef _WIN32
            const int e = WSAGetLastError();
            if (e == WSAECONNRESET || e == WSAEMSGSIZE) continue;
#endif
            return false;   // nothing waiting
        }
        // only this cable's stations on this computer
        const uint16_t fromPort = ntohs(from.sin_port);
        const uint16_t first = port(0);
        if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK) || fromPort < first ||
            fromPort >= first + kLoopbackStations || fromPort == port(station_))
            continue;
        if (size_t(n) < sizeof kMagic || std::memcmp(buffer, kMagic, sizeof kMagic) != 0) continue;
        frame.assign(buffer + sizeof kMagic, buffer + n);
        ++received_;
        return true;
    }
}

}  // namespace happymac
