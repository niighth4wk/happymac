// compact_flash_card.hpp - sandisk's SDCFB compactflash card in its SDCF-03 pc card adapter
// references: SanDisk CompactFlash Memory Card Product Manual rev 4 (Lit. 20-10-00038, February 1998)

#pragma once

#include "happymac/devices/expansion/pc_card.hpp"
#include "happymac/devices/ide/ata_disk.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace happymac {

// a pc card ata card: its identification, four configuration registers and an ata drive behind them
class CompactFlashCard : public PcCard {
public:
    // attribute memory, a byte at each even address (4.4)
    static constexpr uint32_t kOption = 0x200, kStatus = 0x202, kPinReplacement = 0x204, kSocketCopy = 0x206;
    static constexpr uint8_t kSoftReset = 0x80, kLevelInterrupt = 0x40, kIndex = 0x3F;
    static constexpr uint8_t kChanged = 0x80, kSignalChange = 0x40, kIoIs8 = 0x20, kPowerDown = 0x04, kInterrupt = 0x02;
    static constexpr uint8_t kReadyChanged = 0x20, kProtectChanged = 0x10, kReadyNow = 0x02, kProtectNow = 0x01;
    static constexpr uint8_t kDriveNumber = 0x10;
    // reset to ready, typical (2.3)
    static constexpr double kResetSeconds = 50e-3;

    CompactFlashCard(std::string name, std::vector<uint8_t> blocks);
    CompactFlashCard(const CompactFlashCard&) = delete;
    CompactFlashCard& operator=(const CompactFlashCard&) = delete;
    ~CompactFlashCard() override;

    void attachClock(Scheduler& scheduler, Tick masterRate);
    AtaDisk& disk() { return disk_; }
    const AtaDisk& disk() const { return disk_; }
    // a model's own geometry, or one of its kind for another size (2.6)
    static AtaDisk::Identity identityFor(size_t blocks);
    static std::span<const uint8_t> cardInformation();

    // --- the socket's side ---
    const std::string& cardName() const override { return name_; }
    void access(Cycle& c) override;
    bool wordPort(uint32_t address) const override;
    void setPower(bool on) override;
    void setReset(bool asserted) override;
    Lines lines() const override;

    uint8_t option() const { return option_; }
    const std::vector<uint8_t>& contents() const override { return disk_.blocks(); }
    unsigned long long writes() const override { return disk_.writes(); }
    std::string describe() const override;

private:
    // the task file's sixteen places (table 5-3); -1 where the card does not answer
    int registerAt(Space space, uint32_t address) const;
    bool io() const { return option_ & kIndex; }
    bool ready() const { return !starting_ && !(disk_.busy()); }
    uint8_t readAttribute(uint32_t address) const;
    void writeAttribute(uint32_t address, uint8_t v);
    uint8_t readByte(unsigned reg);
    void writeByte(unsigned reg, uint8_t v);
    uint8_t readTaskFile(unsigned reg);
    void writeTaskFile(unsigned reg, uint8_t v);
    void restart();
    void follow();
    void strobe();

    std::string name_;
    AtaDisk disk_;
    Scheduler* scheduler_ = nullptr;
    Tick rate_ = 0;
    Scheduler::Handle startup_ = 0, pulse_ = 0;
    bool powered_ = false, held_ = false, starting_ = false;
    bool asking_ = false, pulsing_ = false, wasReady_ = false;
    uint8_t option_ = 0, status_ = 0, changes_ = 0, copy_ = 0;
    // a word moved a byte at a time: which halves of it are waiting (table 5-3, note 2)
    uint16_t word_ = 0;
    bool evenHalf_ = false, oddHalf_ = false;
};

}  // namespace happymac
