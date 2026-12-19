// host_router.hpp - a router from an ethernet cable to this computer's network
// references: RFC 826 (ARP), 791 (IP), 768 (UDP), 793 (TCP), 951 (BOOTP),
// 2131 and 2132 (DHCP), 1035 (DNS)
//
// emulator plumbing, not hardware: a station on a loopback cable that gives
// the macs a private ip network and carries their tcp and udp through this
// computer's own sockets, as a home router does with address translation.
// appletalk stays on the cable.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

namespace happymac {

class LoopbackCable;

class HostRouter {
public:
    // the default network, 10.0.2.0/24
    static constexpr uint32_t kDefaultNetwork = 0x0A000200u;
    // the router, its name server and the first address given out, inside the /24
    static constexpr uint32_t kRouterHost = 2, kNameServerHost = 3, kFirstLeaseHost = 15;

    // run a router on cable n for network (a /24, host part zero); null with a
    // reason, and taken set when another program already routes that cable
    static std::unique_ptr<HostRouter> start(unsigned cable, uint32_t network, std::string& error,
                                             bool* taken = nullptr);
    ~HostRouter();
    HostRouter(const HostRouter&) = delete;
    HostRouter& operator=(const HostRouter&) = delete;

    unsigned cable() const { return cable_; }
    uint32_t network() const { return network_; }
    // "a.b.c.d"; and parse one (false if malformed)
    static std::string dotted(uint32_t address);
    static bool parseDotted(const std::string& text, uint32_t& address);

    // counts, for a report line
    unsigned long long framesIn() const { return framesIn_; }
    unsigned long long framesOut() const { return framesOut_; }
    unsigned long long connections() const { return connections_; }
    std::string summary() const;

    class Engine;

private:
    HostRouter(unsigned cable, uint32_t network, std::unique_ptr<LoopbackCable> wire);
    void run();
    unsigned cable_;
    uint32_t network_;
    std::unique_ptr<Engine> engine_;
    std::atomic<bool> stop_{false};
    std::atomic<unsigned long long> framesIn_{0}, framesOut_{0}, connections_{0};
    std::thread thread_;
};

}  // namespace happymac
