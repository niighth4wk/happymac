// pc_card.hpp - a 16-bit pc card, as its socket sees it
// references: TI PCI1130 data sheet SCPS003A, "16-bit PC cards and windows", tables 7, 30; SanDisk CompactFlash
//             Product Manual rev 4 (1998) ch. 4

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace happymac {

// the cards that can be put in a socket
enum class PcCardKind : uint8_t { CompactFlash, Sram };

class PcCard {
public:
    // REG* picks attribute memory; IORD* and IOWR* the i/o space
    enum class Space : uint8_t { Attribute, Common, Io };
    // one card cycle: a byte, or a word at an even address with its first byte in bits 0-7
    struct Cycle {
        Space space = Space::Common;
        bool write = false;
        uint32_t address = 0;  // 26 bits, 16 of them for i/o
        unsigned size = 1;
        uint16_t data = 0xFFFF;  // what a read finds where nothing drives the lines
    };
    // the pins' levels: READY is IREQ* and BVD1 STSCHG* on an i/o card
    struct Lines {
        bool ready = true, writeProtect = false, bvd1 = true, bvd2 = true;
    };

    virtual ~PcCard() = default;
    virtual const std::string& cardName() const = 0;
    virtual void access(Cycle& c) = 0;
    // IOIS16*: whether an i/o port takes a word
    virtual bool wordPort(uint32_t address) const = 0;
    virtual void setPower(bool on) = 0;
    virtual void setReset(bool asserted) = 0;
    virtual Lines lines() const = 0;
    // what the card keeps, as an image holds it, and how often it was written
    virtual const std::vector<uint8_t>& contents() const = 0;
    virtual unsigned long long writes() const = 0;
    virtual std::string describe() const = 0;
    // a pin changed
    void onLines(std::function<void()> f) { linesChanged_ = std::move(f); }

protected:
    void linesMoved() {
        if (linesChanged_) linesChanged_();
    }

private:
    std::function<void()> linesChanged_;
};

}  // namespace happymac
