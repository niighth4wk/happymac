// compact_flash_card.cpp - sandisk's SDCFB compactflash card in its SDCF-03 pc card adapter
// references: SanDisk CompactFlash Memory Card Product Manual rev 4 (Lit. 20-10-00038, February 1998)

#include "happymac/devices/expansion/compact_flash_card.hpp"

#include <algorithm>
#include <cstdio>

namespace happymac {
namespace {
constexpr unsigned kAlternate = 0xE, kEvenData = 0, kEvenDataAgain = 8, kOddDataAgain = 9;
constexpr unsigned kErrorAgain = 0xD, kAddressRegister = 0xF, kSectors = 32;
// no source at hand gives the pulse's width: half a microsecond
constexpr double kPulseSeconds = 0.5e-6;

struct Capacity {
    uint32_t sectors;
    uint16_t heads, perTrack, cylinders;
};
// section 2.6, SDCFB-2 to SDCFB-48
constexpr std::array<Capacity, 11> kCapacities = {{{3936, 2, 16, 123}, {7872, 2, 32, 123}, {11776, 2, 32, 184},
                                                   {15680, 2, 32, 245}, {20480, 2, 32, 320}, {29312, 2, 32, 458},
                                                   {39168, 2, 32, 612}, {46976, 2, 32, 734}, {58752, 6, 32, 306},
                                                   {78336, 4, 32, 612}, {93952, 4, 32, 734}}};
}  // namespace

// "CIS Description", every tuple from $000 to the end of the chain at $168
std::span<const uint8_t> CompactFlashCard::cardInformation() {
    static constexpr uint8_t bytes[] = {
        // the device, its other conditions, no vpp
        0x01, 0x04, 0xDF, 0x72, 0x01, 0xFF, 0x1C, 0x04, 0x03, 0xD9, 0x01, 0xFF, 0x18, 0x02, 0xDF, 0x01,
        // the maker, and "SunDisk", "SDP", "5/3 0.6"
        0x20, 0x04, 0x45, 0x00, 0x01, 0x04, 0x15, 0x17, 0x04, 0x01, 0x53, 0x75, 0x6E, 0x44, 0x69, 0x73, 0x6B, 0x00,
        0x53, 0x44, 0x50, 0x00, 0x35, 0x2F, 0x33, 0x20, 0x30, 0x2E, 0x36, 0x00, 0xFF, 0x80, 0x03, 0x14, 0x08, 0x00,
        // a fixed disk with the pc card ata interface
        0x21, 0x02, 0x04, 0x01, 0x22, 0x02, 0x01, 0x01, 0x22, 0x03, 0x02, 0x0C, 0x0F,
        // the configuration registers at $200, then the four configurations at 5 and at 3.3 V
        0x1A, 0x05, 0x01, 0x07, 0x00, 0x02, 0x0F,
        0x1B, 0x0B, 0xC0, 0xC0, 0xA1, 0x27, 0x55, 0x4D, 0x5D, 0x75, 0x08, 0x00, 0x21,
        0x1B, 0x06, 0x00, 0x01, 0x21, 0xB5, 0x1E, 0x4D,
        0x1B, 0x0D, 0xC1, 0x41, 0x99, 0x27, 0x55, 0x4D, 0x5D, 0x75, 0x64, 0xF0, 0xFF, 0xFF, 0x21,
        0x1B, 0x06, 0x01, 0x01, 0x21, 0xB5, 0x1E, 0x4D,
        0x1B, 0x12, 0xC2, 0x41, 0x99, 0x27, 0x55, 0x4D, 0x5D, 0x75, 0xEA, 0x61, 0xF0, 0x01, 0x07, 0xF6, 0x03, 0x01, 0xEE, 0x21,
        0x1B, 0x06, 0x02, 0x01, 0x21, 0xB5, 0x1E, 0x4D,
        0x1B, 0x12, 0xC3, 0x41, 0x99, 0x27, 0x55, 0x4D, 0x5D, 0x75, 0xEA, 0x61, 0x70, 0x01, 0x07, 0x76, 0x03, 0x01, 0xEE, 0x21,
        0x1B, 0x06, 0x03, 0x01, 0x21, 0xB5, 0x1E, 0x4D,
        0x1B, 0x04, 0x07, 0x00, 0x28, 0xD3, 0x14, 0x00, 0xFF};
    return bytes;
}

AtaDisk::Identity CompactFlashCard::identityFor(size_t blocks) {
    AtaDisk::Identity id;
    id.flashCard = true;
    id.configuration = 0x848A;  // removable, not magnetic (table 6-3)
    id.sectorBytes = 0x0240;
    id.eccBytes = 4;
    id.bufferType = id.bufferSectors = 2;
    id.multipleMax = 1;
    id.lba = true;
    id.pioMode = 1;
    const auto known = std::find_if(kCapacities.begin(), kCapacities.end(), [&](const Capacity& c) { return c.sectors == blocks; });
    if (known != kCapacities.end()) {
        id.heads = known->heads;
        id.sectorsPerTrack = known->perTrack;
        id.cylinders = known->cylinders;
    } else {
        // the table's 32 sectors, and heads enough for 1024 cylinders
        id.sectorsPerTrack = kSectors;
        id.heads = 2;
        while (id.heads < 16 && blocks / (size_t(id.heads) * kSectors) > 1024) id.heads = uint16_t(id.heads * 2);
        id.cylinders = uint16_t(std::min<size_t>(blocks / (size_t(id.heads) * kSectors), 0xFFFF));
    }
    // "SDCFB-" and the capacity in millions of bytes, as the models are numbered
    id.model = "SanDisk SDCFB-" + std::to_string(blocks * AtaDisk::kSectorBytes / 1'000'000);
    return id;
}

CompactFlashCard::CompactFlashCard(std::string name, std::vector<uint8_t> blocks)
    : name_(std::move(name)), disk_(name_, std::move(blocks), {}) {
    disk_.setIdentity(identityFor(disk_.blockCount()));
    disk_.setPowered(false);
    disk_.onInterrupt([this](bool on) {
        asking_ = on;
        if (on && io() && !(option_ & kLevelInterrupt)) strobe();
        follow();
    });
    disk_.onBusy([this] { follow(); });
}

CompactFlashCard::~CompactFlashCard() {
    if (startup_) scheduler_->cancel(startup_);
    if (pulse_) scheduler_->cancel(pulse_);
}

void CompactFlashCard::attachClock(Scheduler& scheduler, Tick masterRate) {
    scheduler_ = &scheduler;
    rate_ = masterRate;
    disk_.attachClock(scheduler, masterRate);
}

// --- power, reset and the pins ---

void CompactFlashCard::setPower(bool on) {
    if (on == powered_) return;
    powered_ = on;
    disk_.setPowered(on);
    restart();
}

void CompactFlashCard::setReset(bool asserted) {
    if (asserted == held_) return;
    held_ = asserted;
    if (powered_) restart();
}

// busy from the reset's start until 50 ms after its end (table 4-2, RDY/-BSY)
void CompactFlashCard::restart() {
    const uint8_t kept = option_ & kSoftReset;
    option_ = kept;
    status_ = changes_ = copy_ = 0;
    evenHalf_ = oddHalf_ = false;
    if (startup_) scheduler_->cancel(startup_);
    if (pulse_) scheduler_->cancel(pulse_);
    startup_ = pulse_ = 0;
    pulsing_ = false;
    const bool reset = held_ || kept || !powered_;
    disk_.setResetLine(reset);
    starting_ = powered_;
    wasReady_ = false;
    if (powered_ && !reset) {
        const auto up = [this] {
            startup_ = 0;
            starting_ = false;
            wasReady_ = ready();
            linesMoved();
        };
        if (scheduler_) startup_ = scheduler_->scheduleAfter(Tick(kResetSeconds * double(rate_)), up, "PC card start");
        else up();
    }
    linesMoved();
}

void CompactFlashCard::strobe() {
    if (!scheduler_ || pulse_) return;
    pulsing_ = true;
    pulse_ = scheduler_->scheduleAfter(Tick(kPulseSeconds * double(rate_)), [this] {
        pulse_ = 0;
        pulsing_ = false;
        linesMoved();
    }, "PC card interrupt pulse");
}

void CompactFlashCard::follow() {
    if (starting_ || !powered_) return;
    if (ready() != wasReady_) {
        wasReady_ = !wasReady_;
        changes_ |= kReadyChanged;
    }
    linesMoved();
}

PcCard::Lines CompactFlashCard::lines() const {
    Lines l;
    if (!powered_) return l;
    if (io()) {
        l.ready = !(option_ & kLevelInterrupt ? asking_ : pulsing_);
        l.writeProtect = true;  // IOIS16*, high between cycles
        l.bvd1 = !((status_ & kSignalChange) && (changes_ & (kReadyChanged | kProtectChanged)));
    } else {
        l.ready = ready();
        l.writeProtect = starting_;  // low once the reset is done (table 4-2, WP)
    }
    return l;
}

// --- attribute memory: 8 bits wide, even addresses only (4.4.1) ---

uint8_t CompactFlashCard::readAttribute(uint32_t address) const {
    switch (address) {
        case kOption: return option_;
        case kStatus:
            return uint8_t((changes_ & (kReadyChanged | kProtectChanged) ? kChanged : 0) |
                           (status_ & (kSignalChange | kIoIs8 | kPowerDown)) | (asking_ ? kInterrupt : 0));
        case kPinReplacement: return uint8_t(changes_ | 0x0C | (ready() ? kReadyNow : 0));
        case kSocketCopy: return copy_ & kDriveNumber;
    }
    const std::span<const uint8_t> cis = cardInformation();
    return address / 2 < cis.size() ? cis[address / 2] : 0xFF;
}

void CompactFlashCard::writeAttribute(uint32_t address, uint8_t v) {
    switch (address) {
        case kOption: {
            const bool reset = (option_ ^ v) & kSoftReset;
            option_ = v;
            if (reset) return restart();
            return linesMoved();
        }
        case kStatus:
            status_ = v & (kSignalChange | kIoIs8 | kPowerDown);
            return linesMoved();
        case kPinReplacement: {
            // the low bits are the mask for the changed bits above them (table 4-14)
            const uint8_t mask = uint8_t((v & (kReadyNow | kProtectNow)) << 4);
            changes_ = uint8_t((changes_ & ~mask) | (v & mask));
            return linesMoved();
        }
        case kSocketCopy: copy_ = v & kDriveNumber; return;
    }
}

// --- the task file ---

int CompactFlashCard::registerAt(Space space, uint32_t address) const {
    if (space == Space::Common) {
        if (io()) return -1;
        // $400-$7FF is the data register over and over (table 5-4)
        return address & 0x400 ? int(kEvenDataAgain | (address & 1)) : int(address & 0xF);
    }
    const uint32_t port = address & 0x3FF;
    switch (option_ & kIndex) {
        case 1: return int(address & 0xF);
        case 2: case 3: {
            const uint32_t base = (option_ & kIndex) == 2 ? 0x1F0 : 0x170;
            if ((port & ~7u) == base) return int(port & 7);
            if ((port & ~1u) == base + 0x206) return int(port & 0xF) | 8;
            return -1;
        }
    }
    return -1;
}

bool CompactFlashCard::wordPort(uint32_t address) const {
    const int reg = registerAt(Space::Io, address);
    if (reg < 0) return false;
    const bool data = reg == int(kEvenData) || (unsigned(reg) & ~1u) == kEvenDataAgain;
    return !(data && disk_.eightBitTransfers());
}

void CompactFlashCard::access(Cycle& c) {
    if (!powered_ || held_) return;
    if (c.space == Space::Attribute) {
        // the odd byte is not valid
        const uint32_t a = c.address & 0x7FF;
        if (a & 1) return;
        if (c.write) writeAttribute(a, uint8_t(c.data));
        else c.data = uint16_t(0xFF00 | readAttribute(a));
        return;
    }
    const int at = starting_ ? -1 : registerAt(c.space, c.address);
    if (at < 0) return;
    const unsigned reg = unsigned(at);
    if (c.size == 1) {
        if (c.write) writeByte(reg, uint8_t(c.data));
        else c.data = uint16_t(0xFF00 | readByte(reg));
        return;
    }
    if (reg == kEvenData || reg == kEvenDataAgain) {
        evenHalf_ = oddHalf_ = false;
        if (c.write) disk_.writeData(c.data);
        else disk_.readData(c.data);
        return;
    }
    if (c.write) {
        writeByte(reg, uint8_t(c.data));
        writeByte(reg | 1, uint8_t(c.data >> 8));
    } else {
        const unsigned even = readByte(reg), odd = readByte(reg | 1);
        c.data = uint16_t(even | odd << 8);
    }
}

// a byte of the data register: the even one, then the odd (table 5-3, note 2)
uint8_t CompactFlashCard::readByte(unsigned reg) {
    if (reg != kEvenData && reg != kEvenDataAgain && reg != kOddDataAgain) return readTaskFile(reg);
    uint16_t w = 0xFFFF;
    if (disk_.eightBitTransfers()) {
        disk_.readData(w);
        return uint8_t(w);
    }
    if (!evenHalf_ && !oddHalf_) {
        if (!disk_.readData(w)) return 0xFF;
        word_ = w;
        evenHalf_ = oddHalf_ = true;
    }
    const bool odd = reg == kOddDataAgain ? oddHalf_ : !evenHalf_;
    (odd ? oddHalf_ : evenHalf_) = false;
    return uint8_t(odd ? word_ >> 8 : word_);
}

void CompactFlashCard::writeByte(unsigned reg, uint8_t v) {
    if (reg != kEvenData && reg != kEvenDataAgain && reg != kOddDataAgain) return writeTaskFile(reg, v);
    if (disk_.eightBitTransfers()) return disk_.writeData(v);
    const bool odd = reg == kOddDataAgain || evenHalf_;
    word_ = odd ? uint16_t((word_ & 0x00FF) | v << 8) : uint16_t((word_ & 0xFF00) | v);
    (odd ? oddHalf_ : evenHalf_) = true;
    if (!evenHalf_ || !oddHalf_) return;
    evenHalf_ = oddHalf_ = false;
    disk_.writeData(word_);
}

uint8_t CompactFlashCard::readTaskFile(unsigned reg) {
    uint8_t v = 0xFF;
    if (reg == kErrorAgain) reg = AtaDisk::kError;
    if (reg == kAlternate || reg == kAddressRegister) disk_.readRegister(true, reg & 7, v);
    else if (reg < 8) disk_.readRegister(false, reg, v);
    // the drive behind the registers is whichever the copy register names
    if (reg == AtaDisk::kDriveHead) v ^= copy_ & kDriveNumber;
    return v;
}

void CompactFlashCard::writeTaskFile(unsigned reg, uint8_t v) {
    if (reg == kErrorAgain) reg = AtaDisk::kError;
    if (reg == AtaDisk::kDriveHead) v ^= copy_ & kDriveNumber;
    if (reg == AtaDisk::kStatus) evenHalf_ = oddHalf_ = false;
    if (reg == kAlternate) disk_.writeRegister(true, AtaDisk::kAlternateStatus, v);
    else if (reg < 8) disk_.writeRegister(false, reg, v);
}

std::string CompactFlashCard::describe() const {
    char line[200];
    std::snprintf(line, sizeof line, "%s, %zu blocks, %s%s, configuration %u, %s interrupts, %llu sectors written", name_.c_str(),
                  disk_.blockCount(), powered_ ? "powered" : "off", starting_ ? " (starting)" : "", unsigned(option_ & kIndex),
                  option_ & kLevelInterrupt ? "level" : "pulsed", disk_.writes());
    return line;
}

}  // namespace happymac
