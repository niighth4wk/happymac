// iop.hpp - the iifx i/o processor
// references: IOP Manager ERS (Apple, Rev 1.0 A1, Jan 1989); IOP Kernel ERS; Macintosh IIfx ROM

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "happymac/cpu/m6502/w65c02.hpp"
#include "happymac/core/device.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/core/signal.hpp"

namespace happymac {

// a 65c02 iop with 32 KB shared ram
// host: +1/+2 address, +4 control, +8 data, +$20 bypass device
// iop page $F000: $F033 enables, $F034 flags, $F035 host irqs
// $F032 adb, $F010 timer, $F020 dma, $F040 the device
// ram at $0000 and again at $8000 for the vectors
class Iop : public Device {
public:
    bool isIo() const override { return true; }  // Device::isIo
    static constexpr Hertz kClock = 1'958'400;   // "1.9584 MHZ" (= 15.6672/8)
    static constexpr size_t kRamBytes = 32u * 1024u;

    Iop(std::string name, Machine& machine)
        : name_(std::move(name)), machine_(machine), bus_(*this), cpu_(bus_) {
        ram_.fill(0);
        machine_.clock().addDomain(kClock);
    }

    const std::string& name() const override { return name_; }

    // the device at $F040-$F04F: swim or scc
    void attachDevice(Device* device) { device_ = device; }
    // the device's handshake, pacing both dma channels
    void attachDmaRequest(std::function<bool()> request) {
        for (unsigned ch = 0; ch < 2; ++ch)
            attachDmaChannel(ch, request, kDeviceRead, kDeviceWrite);
    }
    // one dma channel's request and register (scc iop)
    void attachDmaChannel(unsigned channel, std::function<bool()> request,
                          unsigned readRegister, unsigned writeRegister) {
        dma_[channel] = {std::move(request), readRegister, writeRegister};
    }
    // the adb wire ($F032)
    void attachAdb(Signal& line) {
        adb_ = &line;
        adbDriver_ = line.addDriver();
        line.drive(adbDriver_, true);         // released until driven
    }
    // the device's interrupt: the iop's $F034 bit 3; in bypass, the host's
    void attachDeviceInterrupt(Signal& line) {
        deviceIrq_ = &line;
        line.observe([this](bool) { updateHostIrq(); });
    }
    // bypass: $F030 bit 0
    bool bypass() const { return (regs_[0x30] & kBypass) != 0; }
    // $F030's other bits choose the device's clocks on the board
    // (apple's SCCIOPSysEqu.aii); called on each write and at reset
    void onControl(std::function<void(uint8_t)> h) { controlHook_ = std::move(h); }

    // INT0 or INT1 to the host, via the oss
    Signal& hostInterrupt() { return hostIrq_; }

    using Hook = std::function<void(bool iopSide, uint16_t reg, AccessKind, uint8_t)>;
    void onUnknownAccess(Hook h) { hook_ = std::move(h); }
    // instrument: every device window access
    using DeviceHook = std::function<void(unsigned reg, AccessKind, uint8_t)>;
    void onDeviceAccess(DeviceHook h) { deviceHook_ = std::move(h); }

    W65C02& cpu() { return cpu_; }
    uint8_t ram(uint16_t a) const { return ram_[a & (kRamBytes - 1)]; }
    bool running() const { return (control_ & kRun) != 0; }
    uint8_t iopFlags() const { return pendingFlags(); }
    uint8_t iopEnables() const { return iopEnable_; }
    uint16_t timer() const { return timer_; }

    // --- the host side ---
    void access(BusCycle& c, Address a) override {
        const bool write = c.kind == AccessKind::Write;
        const uint8_t v = static_cast<uint8_t>(c.data);
        // +$20: the device in bypass mode
        if (a & 0x20u) {
            if (bypass() && device_) {
                device_->access(c, ((a >> 1) & 0x0Fu) << deviceShift_);
                if (write) c.completeWrite();
                return;
            }
            // out of bypass the device is the iop's
            if (hook_) hook_(false, uint16_t(a & 0x3Fu), c.kind, v);
            if (write) c.completeWrite(); else c.termination = Termination::Dtack;
            return;
        }
        const Address reg = a & 0x0Fu;
        if (reg >= 8) {                                     // data
            const uint16_t at = address_;
            if (write) ram_[at & (kRamBytes - 1)] = v;
            const uint8_t r = ram_[at & (kRamBytes - 1)];
            if (control_ & kIncrement) address_ = uint16_t(address_ + 1);
            if (write) c.completeWrite(); else c.completeRead(r);
            return;
        }
        if (reg == 1 || reg == 2) {                         // address
            const unsigned shift = reg == 1 ? 8u : 0u;
            if (write) {
                address_ = uint16_t((address_ & ~(0xFFu << shift)) | (v << shift));
                c.completeWrite();
            } else {
                c.completeRead(uint8_t(address_ >> shift));
            }
            return;
        }
        if (reg == 4) {                                     // control/status
            if (write) writeControl(v);
            else c.completeRead((control_ & ~kInterruptIop) | flags());
            if (write) c.completeWrite();
            if (hook_ && write) hook_(false, uint16_t(reg), c.kind, v);
            return;
        }
        if (hook_) hook_(false, uint16_t(reg), c.kind, v);
        if (write) c.completeWrite(); else c.termination = Termination::Dtack;
    }

    void reset(bool asserted) override {
        if (!asserted) return;
        control_ = 0;
        int0_ = int1_ = false;
        regs_[0x30] = 0;                 // out of bypass
        if (controlHook_) controlHook_(0);
        updateHostIrq();
        holdCore();
    }

private:
    static constexpr uint8_t kIncrement = 1u << 1;
    static constexpr uint8_t kRun = 1u << 2;
    static constexpr uint8_t kInt0 = 1u << 4;
    static constexpr uint8_t kInt1 = 1u << 5;
    static constexpr uint8_t kHostFlag = 1u << 4;   // IOP's $F034 bit 4
    static constexpr uint8_t kTimerFlag = 1u << 5;  // IOP's $F034 bit 5
    static constexpr uint8_t kTimerContinuous = 1u << 0;  // $F032 "CONT"

    static constexpr uint8_t kInterruptIop = 1u << 3;
    static constexpr uint8_t kBypass = 1u << 0;     // $F030 bit 0
    static constexpr uint8_t kDeviceFlag = 1u << 3; // $F034 bit 3, "SCC interrupt"

    // the device's /INT is a level, not a latch: apple's scc dispatcher
    // reads the scc's vector and never clears $F034
    uint8_t pendingFlags() const {
        const bool device = !bypass() && deviceIrq_ && deviceIrq_->level();
        return uint8_t(iopFlags_ | (device ? kDeviceFlag : 0));
    }

    uint8_t flags() const {
        return uint8_t((int0_ ? kInt0 : 0) | (int1_ ? kInt1 : 0) |
                       ((iopFlags_ & kHostFlag) ? kInterruptIop : 0));
    }
    void updateHostIrq() {
        const bool device = bypass() && deviceIrq_ && deviceIrq_->level();
        hostIrq_.drive(hostIrqDriver_, int0_ || int1_ || device);
    }

    void writeControl(uint8_t v) {
        if (v & kInt0) int0_ = false;                       // write 1 to clear
        if (v & kInt1) int1_ = false;
        updateHostIrq();
        // bit 3 interrupts the iop; reads pending until taken
        if (v & kInterruptIop) iopFlags_ = uint8_t(iopFlags_ | kHostFlag);
        const bool wasRunning = running();
        control_ = uint8_t(v & ~(kInt0 | kInt1 | kInterruptIop));
        if (running() && !wasRunning) {
            cpu_.reset();
            scheduleRun();
        } else if (!running()) {
            holdCore();
        }
    }

    void holdCore() { ++generation_; }

    // one instruction at a time on the machine's clock
    static constexpr unsigned kSliceCycles = 1;

    void scheduleRun() {
        const uint64_t gen = ++generation_;
        machine_.scheduler().scheduleAfter(0, [this, gen] { run(gen); }, "IOP");
    }
    void run(uint64_t gen) {
        if (gen != generation_ || !running()) return;
        unsigned cycles = 0;
        while (cycles < kSliceCycles) {
            cpu_.setIrq((pendingFlags() & iopEnable_) != 0);
            unsigned c = cpu_.step();
            if (c == 0) c = 1;
            advanceTimer(c);
            serviceDma();
            cycles += c;
        }
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kClock) * cycles,
            [this, gen] { run(gen); }, "IOP");
    }

    // the iop timer: a 6522 t1-style down-counter
    // count rate taken as the iop clock; it reloads from the latch on
    // running out, and flags once after a load unless $F032 CONT is set
    void advanceTimer(unsigned cycles) {
        if (cycles > timer_) {
            if (timerArmed_ || (regs_[0x32] & kTimerContinuous))
                iopFlags_ = uint8_t(iopFlags_ | kTimerFlag);
            timerArmed_ = false;
            const unsigned past = cycles - timer_ - 1u;
            const unsigned period = unsigned(timerLatch_) + 1u;
            timer_ = uint16_t(timerLatch_ - (past % period));
        } else {
            timer_ = uint16_t(timer_ - cycles);
        }
    }

    // two dma channels: control, address, count
    // count to zero flags its channel complete ($F034 bits 1 and 2)
    void serviceDma() {
        if (!device_) return;
        for (unsigned ch = 0; ch < 2; ++ch) {
            const DmaWiring& w = dma_[ch];
            if (!w.request) continue;
            uint8_t* r = &regs_[0x20u + 8u * ch];
            if (!(r[0] & kDmaRun)) continue;
            uint16_t count = uint16_t(r[3] | (r[4] << 8));
            if (count == 0) continue;
            if (!w.request()) continue;
            uint16_t at = uint16_t(r[1] | (r[2] << 8));
            BusCycle c;
            c.size = 1;
            if (r[0] & kDmaToMemory) {
                c.address = w.readRegister;
                device_->access(c, w.readRegister << deviceShift_);
                ram_[at & (kRamBytes - 1)] = uint8_t(c.data);
            } else {
                c.address = w.writeRegister;
                c.kind = AccessKind::Write;
                c.data = ram_[at & (kRamBytes - 1)];
                device_->access(c, w.writeRegister << deviceShift_);
            }
            ++at;
            --count;
            r[1] = uint8_t(at); r[2] = uint8_t(at >> 8);
            r[3] = uint8_t(count); r[4] = uint8_t(count >> 8);
            if (count == 0) iopFlags_ = uint8_t(iopFlags_ | (ch == 0 ? kDma1Flag : kDma2Flag));
        }
    }
    static constexpr uint8_t kDmaRun = 1u << 0;
    static constexpr uint8_t kDmaToMemory = 1u << 2;
    static constexpr uint8_t kDma1Flag = 1u << 1;    // $F034 bit 1, "DMA channel 1 interrupt"
    static constexpr uint8_t kDma2Flag = 1u << 2;    // $F034 bit 2, "DMA channel 2 interrupt"
    static constexpr unsigned kDeviceRead = 0x8;     // $F048, the ISM's data register
    static constexpr unsigned kDeviceWrite = 0x0;    // $F040

    // --- the iop's own bus ---
    struct Bus : W65C02::Bus {
        Iop& iop;
        explicit Bus(Iop& i) : iop(i) {}
        uint8_t read(uint16_t a) override { return iop.iopRead(a); }
        void write(uint16_t a, uint8_t v) override { iop.iopWrite(a, v); }
    };

    uint8_t iopRead(uint16_t a) {
        if ((a & 0xFF00u) != 0xF000u) return ram_[a & (kRamBytes - 1)];
        const uint8_t r = uint8_t(a & 0xFFu);
        if (r >= 0x40 && r < 0x50 && device_) {
            BusCycle c;
            c.address = r - 0x40u;
            c.size = 1;
            device_->access(c, (r - 0x40u) << deviceShift_);
            if (deviceHook_) deviceHook_(r - 0x40u, AccessKind::Read, uint8_t(c.data));
            return static_cast<uint8_t>(c.data);
        }
        switch (r) {
        case 0x32: {
            uint8_t v = regs_[r] & ~0x04u;
            if (!adb_ || adb_->level()) v |= 0x04u;            // bit 2: sense
            return v;
        }
        case 0x10: return uint8_t(timer_);
        case 0x11: return uint8_t(timer_ >> 8);
        case 0x12: return uint8_t(timerLatch_);
        case 0x13: return uint8_t(timerLatch_ >> 8);
        case 0x33: return iopEnable_;
        // $F034 read through the enables
        case 0x34: return uint8_t(pendingFlags() & iopEnable_);
        default:
            if (hook_) hook_(true, uint16_t(a), AccessKind::Read, regs_[r]);
            return regs_[r];
        }
    }

    void iopWrite(uint16_t a, uint8_t v) {
        if ((a & 0xFF00u) != 0xF000u) { ram_[a & (kRamBytes - 1)] = v; return; }
        const uint8_t r = uint8_t(a & 0xFFu);
        if (r >= 0x40 && r < 0x50 && device_) {
            BusCycle c;
            c.address = r - 0x40u;
            c.size = 1;
            c.kind = AccessKind::Write;
            c.data = v;
            device_->access(c, (r - 0x40u) << deviceShift_);
            if (deviceHook_) deviceHook_(r - 0x40u, AccessKind::Write, v);
            return;
        }
        switch (r) {
        case 0x32:
            regs_[r] = v;
            // bit 1 drives adb low (level not derived)
            if (adb_) adb_->drive(adbDriver_, (v & 0x02u) == 0);
            return;
        // "latch on write" and "load on write" (apple's IOPDefs.aii)
        case 0x10: timerLatch_ = uint16_t((timerLatch_ & 0xFF00u) | v); return;
        case 0x11:
            timer_ = uint16_t((v << 8) | (timerLatch_ & 0x00FFu));
            timerArmed_ = true;
            return;
        case 0x12: timerLatch_ = uint16_t((timerLatch_ & 0xFF00u) | v); return;
        case 0x13:
            timerLatch_ = uint16_t((timerLatch_ & 0x00FFu) | (v << 8));
            iopFlags_ = uint8_t(iopFlags_ & ~kTimerFlag);
            return;
        case 0x30:
            // bit 0 bypass; the rest the board's clocks
            regs_[r] = v;
            if (controlHook_) controlHook_(v);
            updateHostIrq();
            return;
        case 0x33: iopEnable_ = v; return;
        case 0x34: iopFlags_ = uint8_t(iopFlags_ & ~v); return;
        case 0x35:
            regs_[r] = v;
            if (v & 0x04u) int0_ = true;
            if (v & 0x08u) int1_ = true;
            updateHostIrq();
            return;
        default:
            regs_[r] = v;
            if (hook_) hook_(true, uint16_t(a), AccessKind::Write, v);
            return;
        }
    }

    std::string name_;
    Machine& machine_;
    Bus bus_;
    W65C02 cpu_;
    std::array<uint8_t, kRamBytes> ram_;
    std::array<uint8_t, 256> regs_{};
    uint16_t address_ = 0;
    uint8_t control_ = 0;
    bool int0_ = false, int1_ = false;
    uint8_t iopFlags_ = 0, iopEnable_ = 0;
    uint16_t timer_ = 0, timerLatch_ = 0;
    bool timerArmed_ = false;
    uint64_t generation_ = 0;
    Device* device_ = nullptr;
    unsigned deviceShift_ = 0;
    Signal* adb_ = nullptr;
    Signal* deviceIrq_ = nullptr;
    int adbDriver_ = 0;
    Signal hostIrq_{"IOP interrupt", Combine::Exclusive};
    int hostIrqDriver_ = hostIrq_.addDriver();
    Hook hook_;
    DeviceHook deviceHook_;
    std::function<void(uint8_t)> controlHook_;
    struct DmaWiring {
        std::function<bool()> request;
        unsigned readRegister = 0;
        unsigned writeRegister = 0;
    };
    DmaWiring dma_[2];
};

}  // namespace happymac
