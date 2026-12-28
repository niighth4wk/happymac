// dec21041.hpp - the decchip 21041, a pci ethernet controller, and its serial rom
// references: Digital Semiconductor 21041 PCI Ethernet LAN Controller Hardware Reference Manual
//             EC-QAWXB-TE ("HRM"); National NM93C46 instruction set

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "happymac/core/scheduler.hpp"
#include "happymac/devices/expansion/pci.hpp"
#include "happymac/devices/network/ethernet_cable.hpp"

namespace happymac {

// a 1 kbit microwire eeprom: 64 words behind four wires (HRM 8.4)
class MicrowireRom {
public:
    static constexpr unsigned kWords = 64, kAddressBits = 6, kDataBits = 16;
    using Image = std::array<uint8_t, 2 * kWords>;

    // bytes 0 and 1 are word 0's low and high
    void program(const Image& image) {
        for (unsigned i = 0; i < kWords; ++i) words_[i] = uint16_t(image[2 * i] | image[2 * i + 1] << 8);
    }
    uint16_t word(unsigned n) const { return words_[n % kWords]; }
    // the levels of CS, SK and DI
    void drive(bool select, bool clock, bool dataIn);
    // DO: high while nothing drives it, and once a write is done
    bool dataOut() const { return dataOut_; }

private:
    enum class Phase : uint8_t { Start, Command, Read, Write, Done };
    void clocked(bool dataIn);
    void commanded();

    std::array<uint16_t, kWords> words_{};
    Phase phase_ = Phase::Start;
    unsigned shift_ = 0, bits_ = 0;
    uint8_t command_ = 0;
    bool selected_ = false, clock_ = false, dataOut_ = true, writable_ = false;
};

// pci bus master with descriptor lists; 10BASE-T and aui
class Dec21041 : public PciTarget, public EthernetPort {
public:
    // --- configuration registers (HRM 3.2) ---
    static constexpr uint32_t kIdentity = 0x00141011, kClassRevision = 0x02000021;
    static constexpr unsigned kCommandStatus = 0x04, kLatency = 0x0C, kIoBase = 0x10, kMemoryBase = 0x14,
                              kSubsystem = 0x2C, kRomBase = 0x30, kInterruptPin = 0x3C, kDriverArea = 0x40;
    static constexpr uint32_t kIoEnable = 1u << 0, kMemoryEnable = 1u << 1, kMasterEnable = 1u << 2;
    static constexpr uint32_t kSleep = 1u << 31;
    static constexpr uint32_t kRegisterBytes = 128, kRomBytes = 256u << 10;

    // --- registers, every eight bytes (HRM 3.3) ---
    static constexpr unsigned kCsrs = 16, kCsrStride = 8;
    enum BusMode : uint32_t {  // CSR0
        kSoftwareReset = 1u << 0, kBigEndianData = 1u << 7, kBigEndianDescriptors = 1u << 20,
    };
    enum Status : uint32_t {  // CSR5, and its masks in CSR7
        kTransmitted = 1u << 0, kTransmitStopped = 1u << 1, kNoTransmitBuffer = 1u << 2, kJabber = 1u << 3,
        kLinkPass = 1u << 4, kUnderflow = 1u << 5, kReceived = 1u << 6, kNoReceiveBuffer = 1u << 7,
        kReceiveStopped = 1u << 8, kReceiveWatchdog = 1u << 9, kTimerExpired = 1u << 11, kLinkFail = 1u << 12,
        kSystemError = 1u << 13, kEarlyReceive = 1u << 14, kAbnormal = 1u << 15, kNormal = 1u << 16,
    };
    static constexpr uint32_t kNormalBits = kTransmitted | kNoTransmitBuffer | kReceived | kTimerExpired | kEarlyReceive;
    static constexpr uint32_t kAbnormalBits = kTransmitStopped | kJabber | kLinkPass | kUnderflow | kNoReceiveBuffer |
                                              kReceiveStopped | kReceiveWatchdog | kLinkFail | kSystemError;
    enum Mode : uint32_t {  // CSR6
        kHashFilter = 1u << 0, kStartReceive = 1u << 1, kHashOnly = 1u << 2, kPassBad = 1u << 3,
        kInverseFilter = 1u << 4, kPromiscuous = 1u << 6, kAllMulticast = 1u << 7, kFullDuplex = 1u << 9,
        kInternalLoopback = 1u << 10, kExternalLoopback = 1u << 11, kForceCollision = 1u << 12,
        kStartTransmit = 1u << 13,
    };
    enum SiaStatus : uint32_t {  // CSR12
        kConnectionError = 1u << 1, kLinkFailed = 1u << 2, kPositivePolarity = 1u << 3, kSelfTestDone = 1u << 4,
        kSelfTestPass = 1u << 5, kPllZero = 1u << 6, kPllOne = 1u << 7, kActivity = 1u << 8, kOtherActivity = 1u << 9,
        kRemoteFault = 1u << 11,
    };
    static constexpr unsigned kArbitrationShift = 12;
    enum Arbitration : uint8_t { kNoNegotiation = 0, kTransmitDisable = 1, kAbilityDetect = 2, kNegotiated = 5, kLinkCheck = 6 };
    enum SiaConnectivity : uint32_t { kSiaRun = 1u << 0, kSiaAutomatic = 1u << 2, kSiaAui = 1u << 3 };  // CSR13
    enum SiaControl : uint32_t {  // CSR14
        kEncoder = 1u << 0, kSiaLoopback = 1u << 1, kDriver = 1u << 2, kNegotiate = 1u << 7, kReceivers = 1u << 8,
        kHeartbeat = 1u << 11, kLinkTest = 1u << 12, kAutosense = 1u << 15,
    };
    enum SiaGeneral : uint32_t {  // CSR15
        kJabberOff = 1u << 0, kJabberShort = 1u << 2, kWatchdogOff = 1u << 4, kForceLinkFail = 1u << 10,
        kSelfTest = 1u << 12,
    };

    // --- descriptors: four longs (HRM ch. 4) ---
    static constexpr uint32_t kOwned = 1u << 31;
    enum ReceiveStatus : uint32_t {
        kRxCrc = 1u << 1, kRxWatchdog = 1u << 4, kRxType = 1u << 5, kRxTooLong = 1u << 7, kRxLast = 1u << 8,
        kRxFirst = 1u << 9, kRxMulticast = 1u << 10, kRxRunt = 1u << 11, kRxInternal = 1u << 12,
        kRxExternal = 1u << 13, kRxTruncated = 1u << 14, kRxError = 1u << 15,
    };
    static constexpr uint32_t kRxErrors = kRxCrc | kRxTooLong | kRxRunt | kRxTruncated;
    enum TransmitStatus : uint32_t {
        kTxUnderflow = 1u << 1, kTxLinkFail = 1u << 2, kTxHeartbeat = 1u << 7, kTxCollisions = 1u << 8,
        kTxLate = 1u << 9, kTxNoCarrier = 1u << 10, kTxLostCarrier = 1u << 11, kTxJabber = 1u << 14,
        kTxError = 1u << 15,
    };
    static constexpr uint32_t kTxErrors = kTxUnderflow | kTxLinkFail | kTxCollisions | kTxLate | kTxNoCarrier |
                                          kTxLostCarrier | kTxJabber;
    enum DescriptorControl : uint32_t {
        kChained = 1u << 24, kRingEnd = 1u << 25,  // both lists
        kFilterLow = 1u << 22, kNoPadding = 1u << 23, kNoCrc = 1u << 26, kSetup = 1u << 27, kFilterHigh = 1u << 28,
        kFirst = 1u << 29, kLast = 1u << 30, kInterruptOnCompletion = 1u << 31,
    };
    static constexpr unsigned kSetupBytes = 192;

    explicit Dec21041(std::string name) : name_(std::move(name)) { reset(); }

    const std::string& pciName() const override { return name_; }
    MicrowireRom& serialRom() { return rom_; }

    // --- wiring ---
    // memory as a bus master reaches it; false: nothing answered
    using Dma = std::function<bool(uint32_t address, unsigned bytes, uint8_t* data, bool write)>;
    void attach(Scheduler& scheduler, Tick masterRate, double pciHz, Dma dma) {
        scheduler_ = &scheduler;
        rate_ = double(masterRate);
        pciClock_ = rate_ / pciHz;
        dma_ = std::move(dma);
    }
    // INTA*, true while asserted
    void onInterrupt(std::function<void(bool)> f) { interrupt_ = std::move(f); }
    void onNotBuilt(std::function<void(const std::string&)> f) { notBuilt_ = std::move(f); }
    // what the board's external register reads; unfitted, the pins float high
    void setExternalRegister(uint8_t value) { externalRegister_ = value; }
    // the twisted pair to a hub (null: unplugged)
    void attachCable(EthernetCable* cable) override;

    // RST*
    void reset();
    bool pciAccess(PciCycle& c) override;
    uint32_t readRegister(unsigned n);
    void writeRegister(unsigned n, uint32_t v);

    // --- instruments ---
    unsigned long long framesSent() const override { return framesSent_; }
    unsigned long long framesReceived() const override { return framesReceived_; }
    std::string summary() const override;
    // a frame with its fcs arriving on the pair now
    void hear(const std::vector<uint8_t>& frame);
    bool linkUp() const { return link_; }

private:
    enum TransmitState : uint8_t { kTxStopped = 0, kTxFetching = 1, kTxSending = 2, kTxSuspended = 6 };
    enum ReceiveState : uint8_t { kRxStopped = 0, kRxFetching = 1, kRxWaiting = 3, kRxSuspended = 4 };
    using Descriptor = std::array<uint32_t, 4>;
    struct List {
        uint32_t base = 0, current = 0;
        bool moved = true;  // the base was written since the last start
        uint64_t generation = 0;
    };

    void softwareReset();
    template <class F>
    void after(double seconds, uint64_t& generation, F action, const char* what);
    double burstSeconds(unsigned longs) const;
    bool asleep() const { return configuration_.get(kDriverArea) & kSleep; }

    // --- memory ---
    bool transfer(uint32_t a, unsigned n, uint8_t* p, bool write);
    bool transferLong(uint32_t a, uint32_t& v, bool write);
    bool transferData(uint32_t a, unsigned n, uint8_t* p, bool write);
    bool fetch(const List& list, Descriptor& d);
    void close(uint32_t address, uint32_t status) { transferLong(address, status, true); }
    void advance(List& list, const Descriptor& d) const;

    // --- transmitter ---
    void modeWritten(uint32_t old);
    void pollTransmit();
    void nextTransmit();
    void setupFrame(const Descriptor& d);
    void sendFrame(uint32_t control);
    void sendingEnded();
    void stopTransmit();

    // --- receiver ---
    void pollReceive();
    bool acquireReceive();
    void receptionEnded();
    void store(const std::vector<uint8_t>& frame, uint32_t type);
    void stopReceive();
    bool accepts(const std::vector<uint8_t>& frame) const;

    // --- the serial interface ---
    bool twistedPair() const { return !(csr13_ & kSiaAui); }
    bool pairListening() const {
        return (csr13_ & kSiaRun) && (csr14_ & kReceivers) && (twistedPair() || (csr14_ & kAutosense)) && !asleep();
    }
    bool internalLoop() const {
        return (csr6_ & kInternalLoopback) || ((csr6_ & kExternalLoopback) && twistedPair() && (csr14_ & kSiaLoopback));
    }
    // no partner on the cable negotiates, so a negotiated link is half duplex (HRM table 7-2)
    bool fullDuplex() const { return (csr6_ & kFullDuplex) && !(csr14_ & kNegotiate); }
    void startLink();
    void linkTested();
    void setLink(bool up);
    void listen(uint64_t generation);
    void scheduleListen(double seconds);

    // --- timer and interrupt ---
    void startTimer(uint32_t value);
    void raise(uint32_t bits);
    void updateInterrupt();

    std::string name_;
    PciConfiguration configuration_;
    MicrowireRom rom_;
    uint32_t csr0_ = 0, csr5_ = 0, csr6_ = 0, csr7_ = 0, csr9_ = 0, csr10_ = 0, csr11_ = 0;
    uint32_t csr12_ = 0, csr13_ = 0, csr14_ = 0, csr15_ = 0;
    uint32_t missed_ = 0, busError_ = 0;
    uint8_t externalRegister_ = 0xFF;

    List tx_, rx_;
    TransmitState txState_ = kTxStopped;
    ReceiveState rxState_ = kRxStopped;
    std::vector<uint8_t> sending_;
    std::vector<uint32_t> sendingDescriptors_;
    uint32_t sendingControl_ = 0;
    Descriptor rxDescriptor_{};
    bool rxHadOne_ = false;  // the last descriptor looked at was the chip's
    std::vector<uint8_t> arriving_, heard_;
    bool receiving_ = false;
    uint64_t arrivalGeneration_ = 0;
    Tick mediumFree_ = 0;

    // --- the setup frame's filter ---
    std::array<std::array<uint8_t, 6>, 16> perfect_{};
    std::array<uint16_t, 32> hash_{};
    std::array<uint8_t, 6> physical_{};

    bool link_ = false;
    uint64_t linkGeneration_ = 0, listenGeneration_ = 0, timerGeneration_ = 0, noLinkGeneration_ = 0;
    Tick timerStart_ = 0;

    Scheduler* scheduler_ = nullptr;
    double rate_ = 0, pciClock_ = 0;
    Dma dma_;
    std::function<void(bool)> interrupt_;
    std::function<void(const std::string&)> notBuilt_;
    EthernetCable* cable_ = nullptr;
    unsigned long long framesSent_ = 0, framesReceived_ = 0;
};

}  // namespace happymac
