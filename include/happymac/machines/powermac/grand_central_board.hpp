// grand_central_board.hpp - what the first pci power macintoshes share: bandit, grand central and the chips behind it
// references: Power Macintosh 7200 schematic 820-0583; Power Macintosh 9500 Developer Note;
//             TNT Bandit ASIC ERS 1.0; Grand Central ERS 1.02 ("ERS")

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "happymac/devices/network/mace.hpp"
#include "happymac/devices/scsi/ncr53c96.hpp"
#include "happymac/machines/powermac/pci_io_board.hpp"

namespace happymac {

// curio's scsi and mace, the ethernet prom, the board register and the latched nvram
template <class Cpu>
class GrandCentralBoard : public PciIoBoard<Cpu, GrandCentral> {
    using Board = PciIoBoard<Cpu, GrandCentral>;

public:
    using Board::Board;
    using Board::kNvramBytes;
    using Board::soundInputPlugged;
    using Board::stopped;
    // its low five address lines on the bus, the rest latched (sheet 16)
    static constexpr unsigned kNvramPageBytes = 32;

    Mace& mace() { return mace_; }
    Ncr53c96& scsi() { return scsi_; }
    std::array<uint8_t, kNvramBytes>& nvram() { return nvram_.bytes; }

protected:
    using Board::machine_; using Board::grandCentral_; using Board::bandit_; using Board::ethernetProm_;
    using Board::scsiBus_; using Board::schedulePump; using Board::kDeviceStatus; using Board::kEthernetClock;

    // generic board register 1, but for the microphone's sense
    virtual uint16_t boardRegister() const = 0;
    static constexpr uint16_t kMicrophoneSense = 1u << 9, kLink = 1u << 10, kBoxId1 = 1u << 12;
    static constexpr unsigned kBanditLine = 2;

    // bus: the processor bus where it is no whole division of the processor clock
    void configureClocks(unsigned timeout, Hertz bus = kEthernetClock) { Board::configureClocks(timeout, {kEthernetClock, bus}); }
    void resetIo() {
        Board::resetIo();
        for (Device* d : {static_cast<Device*>(&mace_), static_cast<Device*>(&scsi_)}) {
            d->reset(true);
            d->reset(false);
        }
        received_.clear();
    }

    void configureIo() {
        Board::configureIo();
        Scheduler& s = machine_.scheduler();
        using G = GrandCentral;
        bandit_.onInterrupt([this](bool on) { grandCentral_.setExternal(kBanditLine, on); });
        grandCentral_.attachWindow(G::kScsi0Window, scsi_, 0x10, 0xF0);
        grandCentral_.attachWindow(G::kMaceWindow, mace_, 0x10, 0x1F0);
        grandCentral_.attachWindow(G::kEthernetPromWindow, ethernetProm_, 0x10, 0x1F0);
        grandCentral_.attachWindow(G::kDevice1, boardRegister_, 0x1000, 0, 2);
        grandCentral_.attachWindow(G::kDevice4, nvramLatch_, 0x1000, 0, 2);
        grandCentral_.attachWindow(G::kDevice6, nvram_, 0x10, 0x1F0);

        // --- scsi: curio's 53C94, its DReq the channel's s5 (ERS 12.1.1) ---
        scsi_.attachClock(s, machine_.clock());
        scsi_.attachInterrupt(scsiInterrupt_);
        scsi_.setWordDma(true);
        scsi_.attachDmaRequest(scsiDmaRequest_);
        scsiInterrupt_.observe([this](bool on) { grandCentral_.setSource(G::kScsi0Interrupt, on); });
        scsiDmaRequest_.observe([this](bool on) {
            grandCentral_.channel(G::kScsi0).setStatusBits(kDeviceStatus, on);
            if (on) schedulePump();
        });
        grandCentral_.onTransfer(G::kScsi0, [this] { schedulePump(); });

        // --- ethernet (ERS ch. 11) ---
        mace_.attachClock(s, machine_.clock());
        mace_.onInterruptChange([this] {
            const bool on = mace_.interruptRequest();
            DbdmaChannel& c = grandCentral_.channel(G::kEthernetTransmit);
            grandCentral_.setSource(G::kMaceInterrupt, on);
            c.setStatusBits(kDeviceStatus, on);
            // an interrupt before the frame is all out is an error (11.4.1)
            if (on && c.sends()) c.die();
        });
        mace_.attachTransmit([this](uint8_t& v, bool& endOfFrame) {
            DbdmaChannel& c = grandCentral_.channel(G::kEthernetTransmit);
            if (!c.sends()) return false;
            endOfFrame = c.left() == 1 && c.lastOfRecord();
            return c.take(&v, 1);
        });
        grandCentral_.onTransfer(G::kEthernetTransmit, [this] { mace_.pullTransmit(); });
        mace_.attachReceive([this](const std::vector<uint8_t>& frame, const std::array<uint8_t, 4>& status) {
            if (!received_.empty() || !grandCentral_.channel(G::kEthernetReceive).active()) return false;
            received_ = frame;
            // the fifo is 16 bits wide: an odd frame gets a byte more (11.4.2)
            if (received_.size() & 1) received_.push_back(0);
            received_.insert(received_.end(), status.begin(), status.end());
            receivedTaken_ = 0;
            pumpEthernetReceive();
            return true;
        });
        grandCentral_.onTransfer(G::kEthernetReceive, [this] { pumpEthernetReceive(); });
    }

    static constexpr uint8_t kEndOfPacket = 1u << 6;
    void pumpParts() override {
        DbdmaChannel& c = grandCentral_.channel(GrandCentral::kScsi0);
        while (scsi_.dmaRequest() && !stopped()) {
            uint8_t b[2] = {};
            if (c.sends()) {
                const unsigned n = c.left() == 1 || scsi_.transferCount() == 1 ? 1 : 2;
                if (!c.take(b, n)) return;
                if (n == 2) scsi_.dmaWriteWord(uint16_t(b[0] << 8 | b[1]));
                else scsi_.dmaWrite(b[0]);
            } else if (c.receives()) {
                const unsigned n = c.left() == 1 || scsi_.fifoCount() < 2 ? 1 : 2;
                if (n == 2) {
                    const uint16_t w = scsi_.dmaReadWord();
                    b[0] = uint8_t(w >> 8);
                    b[1] = uint8_t(w);
                } else {
                    b[0] = scsi_.dmaRead();
                }
                if (!c.put(b, n)) return;
            } else {
                return;
            }
        }
    }
    // a frame and its status over as many buffers as they take
    std::vector<uint8_t> received_;
    size_t receivedTaken_ = 0;
    void pumpEthernetReceive() {
        DbdmaChannel& c = grandCentral_.channel(GrandCentral::kEthernetReceive);
        if (received_.empty() || !c.receives()) return;
        const size_t left = received_.size() - receivedTaken_;
        const unsigned n = unsigned(std::min<size_t>(left, c.left()));
        const bool last = n == left;
        const uint8_t* from = received_.data() + receivedTaken_;
        receivedTaken_ += n;
        c.setStatusBits(kEndOfPacket, last);
        c.put(from, n);
        if (last) {
            received_.clear();
            c.endTransfer();
        }
    }

    // generic board register 1 (sheet 16)
    struct BoardRegister : Device {
        GrandCentralBoard& mac;
        std::string name_ = "board register";
        explicit BoardRegister(GrandCentralBoard& m) : mac(m) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::Write) {
                c.completeWrite();
                return;
            }
            uint16_t v = mac.boardRegister();
            if (mac.soundInputPlugged()) v = uint16_t(v & ~kMicrophoneSense);
            c.completeRead(c.size == 1 ? BusData(v & 0xFF) : BusData(v));
        }
    };
    struct NvramLatch : Device {
        uint16_t page = 0;
        std::string name_ = "NVRAM address latch";
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address) override {
            if (c.kind == AccessKind::Write) {
                page = uint16_t(c.data);
                c.completeWrite();
            } else {
                c.completeRead(0);
            }
        }
    };
    struct Nvram : Device {
        NvramLatch& latch;
        std::array<uint8_t, kNvramBytes> bytes{};
        std::string name_ = "NVRAM";
        explicit Nvram(NvramLatch& l) : latch(l) {}
        const std::string& name() const override { return name_; }
        bool isIo() const override { return true; }
        void access(BusCycle& c, Address a) override {
            uint8_t& b = bytes[(latch.page * kNvramPageBytes + (uint32_t(a) >> 4)) % kNvramBytes];
            if (c.kind == AccessKind::Write) {
                b = uint8_t(c.data);
                c.completeWrite();
            } else {
                c.completeRead(b);
            }
        }
    };

    Mace mace_{"MACE (Curio)"};
    Ncr53c96 scsi_{"SCSI (Curio)", scsiBus_, kEthernetClock, 4};
    BoardRegister boardRegister_{*this};
    NvramLatch nvramLatch_;
    Nvram nvram_{nvramLatch_};
    Signal& scsiInterrupt_ = machine_.addSignal("SCSI interrupt", Combine::WiredOr);
    Signal& scsiDmaRequest_ = machine_.addSignal("SCSI DREQ", Combine::Exclusive, false);
};

}  // namespace happymac
