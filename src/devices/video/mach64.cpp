// mach64.cpp - ati's 88800gx, 264VT and 3D RAGE II: the pci side, crtc and picture
// references: ATI mach64 Register Reference Guide RRG-S00700-05 ("RRG"); mach64 Programmer's Guide PRG888GX0-01
//             ("PRG"); RAGE PRO and Derivatives Programmer's Guide ch. 2; RAGE II Reference Guide ch. 7;
//             mach64 Register Reference Guide, ATI-264VT and 3D RAGE, RRG-G02700 ("RRG-G")

#include "happymac/devices/video/mach64.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace happymac {

namespace {
// the class is display and the subclass vga (Apple's FCode: $030000)
constexpr uint32_t kGxRevision = 0x02;                // gx-2, or gx-e (RRG 3-8)
constexpr uint32_t kGxChipId = kGxRevision << 24 | 0x00D7;
// the straps: a pci bus, enhanced vram, and the dac type Apple's FCode tests for
constexpr uint32_t kPciBus = 0, kEnhancedVram = 5u << 3, kRgb514Strap = 1u << 9;
// the RAGE II: the second version of the GT; sdram, and no straps of the board's (RRG-G 4-17, 4-18)
constexpr uint32_t kRageRevision = 0x9A, kRageChipId = kRageRevision << 24 | 0x4754, kSgram = 5;
// the RAGE PRO as a PQFP on pci (RAGE PRO PG table 3-1; the 4.5 rom's driver looks for it)
constexpr uint32_t kProRevision = 0x5C, kProChipId = kProRevision << 24 | 0x4750;
// the 264VT-A4 as sgs made it (RRG-G 4-17); its memory type is a strap (4-18)
constexpr uint32_t kVtRevision = 0x40, kVtChipId = kVtRevision << 24 | 0x5654, kEdoDram = 2, kSdram = 4;
constexpr uint32_t kIoWindow = 256;
constexpr uint32_t kPllWrite = 1u << 9;  // in CLOCK_CNTL, below the address and data
constexpr double kCrystalHz = 14'318'180.0;           // from the firmware's six clocks
constexpr double kMemoryClockHz = 50'000'000.0;       // no source gives the card's
constexpr uint32_t kRomWindow = 128u << 10;           // config $30 keeps bits 31-17
constexpr uint32_t kSparseBase = 0x2EC;
// the sparse i/o registers, by address bits 15-10 (RRG 1-2)
constexpr uint16_t kSparse[32] = {
    Mach64::kHTotalDisp, Mach64::kHSync, Mach64::kVTotalDisp, Mach64::kVSync,
    Mach64::kVLine, Mach64::kCrtcOffPitch, Mach64::kIntCntl, Mach64::kGenCntl,
    Mach64::kOverscanColour, Mach64::kOverscanLr, Mach64::kOverscanTb, Mach64::kCursorColour0,
    Mach64::kCursorColour1, Mach64::kCursorOffset, Mach64::kCursorPosition, Mach64::kCursorSize,
    Mach64::kScratch0, Mach64::kScratch1, Mach64::kClockCntl, Mach64::kBusCntl,
    Mach64::kMemCntl, Mach64::kVgaWritePage, Mach64::kVgaReadPage, Mach64::kDacRegs,
    Mach64::kDacCntl, Mach64::kGenTestCntl, Mach64::kConfigCntl, Mach64::kChipId,
    Mach64::kStat0, Mach64::kStat1, 0xFFFF, 0xFFFF,
};
// the RAGE's sense lines 0 to 2 on GP_IO, and the 264VT's line 0 (schematic TANZANIA sheet 12)
constexpr unsigned kSensePins[3] = {8, 12, 13}, kVtSense0 = 9, kVtSync = 12;
constexpr uint32_t kComparators = 1u << 7;  // DAC_CMP_OUTPUT
}  // namespace

Mach64::Mach64(std::string name, Fitting fitting) : name_(std::move(name)), rom_(std::move(fitting.rom)), chip_(fitting.chip), dram_(fitting.dram) {
    vram_.assign(fitting.vramBytes, 0);
    struct { uint32_t identity, revision; } const ids[] = {
        {kIdentity, kGxRevision}, {kVtIdentity, kVtRevision}, {kRageIdentity, kRageRevision}, {kProIdentity, kProRevision}};
    configuration_.set(0x00, ids[size_t(chip_)].identity);
    configuration_.set(0x08, kDisplayClass | ids[size_t(chip_)].revision);
    dac_.setReference(kCrystalHz);
    reset();
}

void Mach64::onNotBuilt(NotBuilt f) {
    notBuilt_ = std::move(f);
    dac_.onNotBuilt([this](const std::string& what) { unbuilt(what); });
}

void Mach64::attachClock(Machine& machine) {
    scheduler_ = &machine.scheduler();
    rate_ = machine.clock().masterRate();
    engineClock_ = double(rate_) / kMemoryClockHz;
}

void Mach64::reset() {
    configuration_.set(kCommandStatus, kMediumDevsel, kIoEnable | kMemoryEnable | (gt() ? 1u << 2 : 0) | 1u << 5);
    configuration_.set(kMemoryBase, 0, ~(kApertureBytes - 1));
    if (rage()) configuration_.set(kIoBase, 1, ~(kIoWindow - 1));
    configuration_.set(kRomBase, 0, rom_.empty() ? 0 : ~(kRomWindow - 1) | kRomEnable);
    configuration_.set(kInterruptPin, 0x0100, 0xFF);  // INTA*
    register_.fill(0);
    static constexpr uint32_t kChipIds[] = {kGxChipId, kVtChipId, kRageChipId, kProChipId};
    at(kChipId) = kChipIds[size_t(chip_)];
    at(kStat0) = chip_ == Chip::Vt ? (dram_ ? kEdoDram : kSdram) : rage() ? kSgram : kPciBus | kEnhancedVram | kRgb514Strap;
    rageDac_.reset();
    dac_.reset();
    op_ = Drawing{};
    hostLeft_ = 0;
    scissorFlags_ = 0;
    overrun_ = false;
    busyUntil_ = 0;
    fifo_.clear();
    ++generation_;
    ++lineGeneration_;
    framePeriod_ = 0;
    trigger_ = {};
    writeBuffer_ = scalerBuffer_ = false;
    ++captureGeneration_;
    ++masterGeneration_;
    updateInterrupt();
}

// --- the bus ---

uint32_t Mach64::registersAt() const {
    if (rage()) return (8u << 20) - kRegisterBytes;
    switch (reg(kConfigCntl) & 3) {
        case 1: return (4u << 20) - kRegisterBytes;
        case 2: return (8u << 20) - kRegisterBytes;
        default: return 0;
    }
}

// what the memory controller decodes of what is fitted
size_t Mach64::usableVram() const {
    if (rage() && chip_ != Chip::Vt) {
        // four bits: half megabytes to 4 MB, then whole ones
        const unsigned v = reg(kMemCntl) & 15;
        return std::min(vram_.size(), v < 8 ? size_t(v + 1) << 19 : size_t(v - 3) << 20);
    }
    static constexpr size_t kSizes[8] = {512u << 10, 1u << 20, 2u << 20, 4u << 20, 6u << 20, 8u << 20, 0, 0};
    return std::min(vram_.size(), kSizes[reg(kMemCntl) & 7]);
}

bool Mach64::holdsMemory(uint32_t address) const {
    const uint32_t base = configuration_.get(kMemoryBase) & ~(kApertureBytes - 1);
    if (!(configuration_.get(kCommandStatus) & kMemoryEnable) || address - base >= kApertureBytes) return false;
    return ((address - base) & (kBigEndian - 1)) < usableVram() && registersAt();
}

uint32_t Mach64::romLong(uint32_t offset) const {
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= uint32_t(rom_[(offset + i) % rom_.size()]) << (8 * i);
    return v;
}

bool Mach64::pciAccess(PciCycle& c) {
    if (c.space == PciCycle::Space::Configuration) {
        configuration_.access(c);
        return true;
    }
    const uint32_t command = configuration_.get(kCommandStatus);
    if (c.space == PciCycle::Space::Io) {
        // ten bits pick the chip, six the register; the vga core's ports go unanswered
        const uint32_t a = c.address;
        if (rage()) {
            // block i/o: the first block's registers up to the engine's
            if (!(command & kIoEnable) || (a ^ configuration_.get(kIoBase)) & ~(kIoWindow - 1)) return false;
            registerCycle(c, a & (kIoWindow - 1));
            return true;
        }
        if (!(command & kIoEnable) || (a & 0x3FC) != kSparseBase || a >= 0x8000) return false;
        const unsigned r = kSparse[a >> 10 & 31];
        if (r == 0xFFFF) return false;
        registerCycle(c, r | (a & 3));
        return true;
    }
    if (!(command & kMemoryEnable)) return false;
    const uint32_t rom = configuration_.get(kRomBase);
    if ((rom & kRomEnable) && !((c.address ^ rom) & ~(kRomWindow - 1))) {
        if (!c.write) {
            c.data = romLong(c.address & (kRomWindow - 4)) >> (8 * (c.address & 3));
            c.steady = true;
        }
        return true;
    }
    const uint32_t base = configuration_.get(kMemoryBase);
    if ((c.address ^ base) & ~(kApertureBytes - 1)) return false;
    const uint32_t registers = registersAt();
    if (!registers) return false;  // the linear aperture is off
    const uint32_t offset = c.address & (kApertureBytes - 1);
    // the registers are at the top of both 8 MB apertures, and not swapped in the big-endian one
    // (3D RAGE II RRG ch. 2; ATI's video driver uses the upper ones)
    const uint32_t within = rage() ? offset & (kBigEndian - 1) : offset;
    if (within - registers < kRegisterBytes) {
        registerCycle(c, within - registers);
        return true;
    }
    if (rage() && (reg(kBusCntl) & kBlock1Enable) && within - (registers - kRegisterBytes) < kRegisterBytes) {
        registerCycle(c, kBlock1 + within - (registers - kRegisterBytes));
        return true;
    }
    memoryCycle(c, offset);
    return true;
}

// the upper 8 MB swap the bytes of each pixel, by MEM_CNTL's pixel width; on the RAGE II bits 26
// and 27 say how many, 1 for two and 2 for four, as the native driver sets them
void Mach64::memoryCycle(PciCycle& c, uint32_t offset) {
    unsigned swap = 0;
    if (offset & kBigEndian) {
        const unsigned width = reg(kMemCntl) >> 24 & 7;
        swap = width == 6 ? 3 : width == 3 || width == 4 ? 1 : 0;
        if (rage() && chip_ != Chip::Vt) {
            static constexpr uint8_t kSwaps[4] = {0, 1, 3, 0};
            swap = kSwaps[reg(kMemCntl) >> 26 & 3];
        }
    }
    const uint32_t a = offset & (kBigEndian - 1);
    const size_t limit = usableVram();
    if (c.write) {
        for (unsigned i = 0; i < c.size; ++i) {
            const uint32_t b = (a + i) ^ swap;
            if (b < limit) vram_[b] = uint8_t(c.data >> (8 * i));
        }
        return;
    }
    c.data = 0;
    for (unsigned i = 0; i < c.size; ++i) {
        const uint32_t b = (a + i) ^ swap;
        c.data |= uint32_t(b < limit ? vram_[b] : 0xFF) << (8 * i);
    }
    c.steady = true;
}

void Mach64::registerCycle(PciCycle& c, unsigned r) {
    const unsigned first = r & 3, shift = 8 * first;
    const uint32_t lanes = (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << shift;
    r &= ~3u;
    if (c.write) {
        writeRegister(r, c.data << shift, lanes);
        return;
    }
    c.data = readRegister(r, first, c.size) >> shift;
    if (c.size < 4) c.data &= (1u << (8 * c.size)) - 1;
    const bool idle = !scheduler_ || (scheduler_->now() >= busyUntil_ && fifo_.empty());
    c.steady = r != kVLine && r != kIntCntl && r != kDacRegs && ((r != kGuiStat && r != kFifoStat) || idle);
}

uint32_t Mach64::readRegister(unsigned r, unsigned firstByte, unsigned bytes) {
    switch (r) {
        case kVLine: return (reg(r) & 0x7FF) | currentLine() << 16;
        case kIntCntl: return (reg(r) & ~kVBlank) | (blanking() ? kVBlank : 0);
        case kDacRegs: {
            uint32_t v = 0;
            if (rage()) {
                for (unsigned i = firstByte; i < firstByte + bytes && i < 4; ++i)
                    v |= uint32_t(rageDac_.read(i, (reg(kDacCntl) >> 8 & 1) != 0)) << (8 * i);
                return v;
            }
            for (unsigned i = firstByte; i < firstByte + bytes && i < 4; ++i)
                v |= uint32_t(dac_.read((reg(kDacCntl) & 3) << 2 | i)) << (8 * i);
            return v;
        }
        case kClockCntl:
            if (rage()) return (reg(r) & 0xFF00FFFF) | uint32_t(rageDac_.pll(reg(r) >> 10 & 63)) << 16;
            return reg(r);
        case kGpIo: return rage() ? sensePins() : reg(r);
        case kDacCntl: {
            if (chip_ == Chip::Vt) return (sensedDac() & ~kComparators) | (loadSeen() ? kComparators : 0);
            if (rage()) return reg(r);
            // the sense pins: one the chip drives, by the direction bits, the rest the monitor's
            const uint32_t v = reg(r), drives = v >> 27 & 7, level = v >> 24 & 7;
            const uint8_t low = uint8_t(drives & ~level);
            const uint32_t pins = monitor_->levels(uint8_t(~low & 7)) | (drives & level);
            return (v & ~(7u << 24)) | pins << 24;
        }
        case kFifoStat: {
            while (!fifo_.empty() && fifo_.front() <= scheduler_->now()) fifo_.pop_front();
            // the 3d rage shows the entries over the first sixteen (RRG-G 4-101)
            const unsigned below = fifoDepth() - kFifoEntries, filled = fifoFilled();
            return ((1u << (filled > below ? filled - below : 0)) - 1) | (overrun_ ? kFifoError : 0);
        }
        case kGuiStat: {
            if (scheduler_)
                while (!fifo_.empty() && fifo_.front() <= scheduler_->now()) fifo_.pop_front();
            const uint32_t free = gt() ? (fifoDepth() - fifoFilled()) << kFifoCountShift : 0;
            return (scheduler_ && (scheduler_->now() < busyUntil_ || op_.active) ? 1u : 0u) |
                   (rage() ? scissorFlags_ << 4 : scissorFlags_) | free;
        }
        case kCaptureConfig: case kTrigger: return rage() ? captureRead(r) : reg(r);
        default: return reg(r);
    }
}

void Mach64::writeRegister(unsigned r, uint32_t data, uint32_t lanes) {
    if (r >= kEngine && r < kBlock1) {
        const uint32_t v = (reg(r) & ~lanes) | (data & lanes);
        if (scheduler_) {
            const Tick now = scheduler_->now();
            while (!fifo_.empty() && fifo_.front() <= now) fifo_.pop_front();
            // an entry leaves once the engine is free. a full queue holds the bus off
            // (BUS_FIFO_WS), which costs the writer nothing here
            if (busyUntil_ > now && fifo_.size() < fifoDepth()) fifo_.push_back(busyUntil_);
        }
        if (r >= kHostData0 && r < kHostDataEnd) hostWrite(v);
        else engineWrite(r, v);
        return;
    }
    const uint32_t before = reg(r);
    uint32_t v = (before & ~lanes) | (data & lanes);
    switch (r) {
        case kChipId: case kStat0: case kStat1: return;
        case kDacRegs: {
            if (rage()) {
                for (unsigned i = 0; i < 4; ++i)
                    if (lanes >> (8 * i) & 0xFF) rageDac_.write(i, uint8_t(data >> (8 * i)), (reg(kDacCntl) >> 8 & 1) != 0);
                return;
            }
            bool moved = false;
            for (unsigned i = 0; i < 4; ++i)
                if (lanes >> (8 * i) & 0xFF)
                    moved |= dac_.write((reg(kDacCntl) & 3) << 2 | i, uint8_t(data >> (8 * i)));
            if (moved) startFrames();
            return;
        }
        case kIntCntl: {
            const uint32_t fields = rage() ? ~0u : 0;
            const uint32_t kept = kVBlankEnable | kVLineEnable | (fields & (kEvenFieldEnable | kOddFieldEnable));
            const uint32_t requests = kVBlankInt | kVLineInt | (fields & (kEvenFieldInt | kOddFieldInt));
            v = (v & kept) | (before & requests & ~(data & lanes));
            at(r) = v;
            updateInterrupt();
            return;
        }
        case kGenTestCntl:
            at(r) = v;
            // the engine's reset, by its enable bit falling (PRG ch. 2)
            if (!(v & kEngineOn)) {
                op_ = Drawing{};
                hostLeft_ = 0;
                overrun_ = false;
                busyUntil_ = 0;
                fifo_.clear();
            }
            return;
        case kClockCntl:
            if (rage()) return writeClock(data, lanes);
            at(r) = v & ~(1u << 6);  // the strobe is write only
            if ((before ^ v) & 0x3F) startFrames();
            return;
        case kVLine:
            at(r) = v & 0x7FF;
            startLine();
            return;
        case kGenCntl:
            if ((v & kInterlace) && (v & kCrtcOn)) unbuilt("the mach64's interlaced modes");
            at(r) = v;
            if ((before ^ v) & (kCrtcOn | kExtendedDisplay | kDoubleScan)) startFrames();
            return;
        case kHTotalDisp: case kVTotalDisp:
            at(r) = v;
            if (before != v) startFrames();
            return;
        case kVideoConfig: case kCaptureConfig: case kTrigger:
            at(r) = v;
            if (rage()) captureWritten(r, data, lanes);
            return;
        case kMasterTable:
            at(r) = v;
            if (lanes == ~0u) startMaster(v);
            return;
        default: at(r) = v; return;
    }
}

// the plls' registers: the address, then the data while its write bit is set (RRG-G 4-38)
void Mach64::writeClock(uint32_t data, uint32_t lanes) {
    const uint32_t before = reg(kClockCntl), v = (before & ~lanes) | (data & lanes);
    at(kClockCntl) = v;
    bool moved = (before ^ v) & 3;
    if ((lanes >> 16 & 0xFF) && (v & kPllWrite)) {
        const unsigned r = v >> 10 & 63;
        moved |= rageDac_.pll(r) != uint8_t(v >> 16);
        rageDac_.setPll(r, uint8_t(v >> 16));
    }
    if (moved) startFrames();
}

// the monitor's three lines, as the chip drives them and the monitor pulls them
uint8_t Mach64::senseLevels() const {
    uint8_t released = 7;
    const uint32_t v = reg(kGpIo), dac = reg(kDacCntl);
    if (chip_ == Chip::Vt) {
        if ((v >> (16 + kVtSense0) & 1) && !(v >> kVtSense0 & 1)) released &= 6;
        for (unsigned i = 1; i < 3; ++i)
            if ((dac >> (27 + i) & 1) && !(dac >> (24 + i) & 1)) released = uint8_t(released & ~(1u << i));
    } else {
        for (unsigned i = 0; i < 3; ++i)
            if ((v >> (16 + kSensePins[i]) & 1) && !(v >> kSensePins[i] & 1)) released = uint8_t(released & ~(1u << i));
    }
    return monitor_->levels(released);
}

// GP_IO's pins D, C and 8, or the 264VT's pin 9 alone; the upper half says which the chip drives
uint32_t Mach64::sensePins() const {
    const uint32_t v = reg(kGpIo);
    const uint8_t levels = senseLevels();
    uint32_t out = v;
    const auto show = [&](unsigned pin, unsigned line) {
        if (!(v >> (16 + pin) & 1)) out = (out & ~(1u << pin)) | uint32_t(levels >> line & 1) << pin;
    };
    if (chip_ == Chip::Vt) {
        show(kVtSense0, 0);
        // SAB is on the macintosh connector's vertical sync (Tanzania schematic, sheet 14, R402)
        if (!(v >> (16 + kVtSync) & 1)) out = (out & ~(1u << kVtSync)) | uint32_t(verticalSync()) << kVtSync;
    } else
        for (unsigned i = 0; i < 3; ++i) show(kSensePins[i], i);
    return out;
}

// the 264VT's lines 1 and 2: DAC_CNTL's bits 25 and 26, their directions 28 and 29 (RRG-G 4-40)
uint32_t Mach64::sensedDac() const {
    uint32_t v = reg(kDacCntl);
    const uint8_t levels = senseLevels();
    for (unsigned i = 1; i < 3; ++i)
        if (!(v >> (27 + i) & 1)) v = (v & ~(1u << (24 + i))) | uint32_t(levels >> i & 1) << (24 + i);
    return v;
}

// all three outputs under 0.28 V, with the border on them and a monitor's 75 ohms across each (RRG-G 4-40)
bool Mach64::loadSeen() const {
    constexpr double kFullScale = 0.7, kThreshold = 0.28;
    const uint32_t border = reg(kOverscanColour);
    for (unsigned shift : {8u, 16u, 24u})
        if (kFullScale * (border >> shift & 0xFF) / 255 >= kThreshold) return false;
    return true;
}

unsigned Mach64::bitsPerPixel() const {
    static constexpr uint8_t kBits[8] = {0, 4, 8, 16, 16, 24, 32, 0};
    return rage() ? kBits[reg(kGenCntl) >> 8 & 7] : dac_.bitsPerPixel();
}
double Mach64::pixelClockHz() const {
    const uint32_t clock = reg(kClockCntl);
    if (rage()) return rageDac_.pixelClockHz(clock & 3);
    return dac_.pixelClockHz(clock & 0xF) / double(1u << (clock >> 4 & 3));
}

// --- crtc ---

void Mach64::startFrames() {
    ++generation_;
    ++lineGeneration_;
    framePeriod_ = 0;
    const uint32_t control = reg(kGenCntl);
    if (!scheduler_ || (control & (kCrtcOn | kExtendedDisplay)) != (kCrtcOn | kExtendedDisplay)) return;
    const double hz = pixelClockHz();
    const unsigned characters = (reg(kHTotalDisp) & 0x1FF) + 1, lines = (reg(kVTotalDisp) & 0x7FF) + 1;
    if (hz < 1e6) return;  // no clock yet
    linePeriod_ = characters * 8 / hz * double(rate_);
    framePeriod_ = std::max<Tick>(1, Tick(linePeriod_ * lines));
    frameStart_ = scheduler_->now();
    const unsigned shown = std::min((reg(kVTotalDisp) >> 16 & 0x7FF) + 1, lines);
    scheduleBlanking(frameStart_ + Tick(linePeriod_ * shown));
    startLine();
}

void Mach64::scheduleBlanking(Tick when) {
    const uint64_t mine = generation_;
    scheduler_->schedule(when, [this, mine, when] {
        if (mine != generation_) return;
        ++frames_;
        if (!rage()) dac_.verticalBlanking();
        at(kIntCntl) |= kVBlankInt;
        updateInterrupt();
        scheduleBlanking(when + framePeriod_);
    }, "mach64 vertical blanking");
}

void Mach64::startLine() {
    const uint64_t mine = ++lineGeneration_;
    const unsigned line = reg(kVLine) & 0x7FF;
    if (!framePeriod_ || line > (reg(kVTotalDisp) & 0x7FF)) return;
    Tick when = frameStart_ + Tick(linePeriod_ * line);
    const Tick now = scheduler_->now();
    if (when <= now) when += (now - when) / framePeriod_ * framePeriod_ + framePeriod_;
    scheduler_->schedule(when, [this, mine] {
        if (mine != lineGeneration_) return;
        at(kIntCntl) |= kVLineInt;
        updateInterrupt();
        startLine();
    }, "mach64 line");
}

unsigned Mach64::currentLine() const {
    if (!framePeriod_) return 0;
    return unsigned(double((scheduler_->now() - frameStart_) % framePeriod_) / linePeriod_);
}

// the vertical sync pin's level: low between pulses unless the polarity is active low (RRG-G 4-23)
bool Mach64::verticalSync() const {
    const uint32_t v = reg(kVSync);
    const unsigned start = v & 0x7FF, width = v >> 16 & 0x1F, line = currentLine();
    const bool pulse = framePeriod_ && !(reg(kGenCntl) & kVSyncOff) && line >= start && line < start + width;
    return pulse != bool(v & kVSyncLow);
}

bool Mach64::blanking() const { return framePeriod_ && currentLine() > (reg(kVTotalDisp) >> 16 & 0x7FF); }

void Mach64::updateInterrupt() {
    const uint32_t v = reg(kIntCntl);
    // each request is the bit above its enable
    const uint32_t enables = v & (kVBlankEnable | kVLineEnable | kEvenFieldEnable | kOddFieldEnable);
    const bool on = v & (enables << 1);
    if (on == interruptOn_) return;
    interruptOn_ = on;
    if (interrupt_) interrupt_(on);
}

bool Mach64::screen(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h) const {
    w = width();
    h = height();
    if (!framePeriod_ || w > 2048 || h > 2048) return false;
    rgb.assign(size_t(w) * h, 0);
    const unsigned bits = bitsPerPixel();
    if (!bits || (!rage() && dac_.dark()) || (reg(kGenCntl) & kDisplayOff)) return true;
    // no sync at all: the monitor's power management darkens it (RRG CRTC_GEN_CNTL)
    if ((reg(kGenCntl) & kSyncsOff) == kSyncsOff) return true;
    static constexpr unsigned kCrtcBits[8] = {1, 4, 8, 16, 16, 24, 32, 0};
    const uint32_t off = reg(kCrtcOffPitch);
    const size_t start = size_t(off & 0xFFFFF) * 8, size = vram_.size(), bytes = (size_t(w) * bits + 7) / 8;
    const size_t row = size_t(off >> 22) * 8 * kCrtcBits[reg(kGenCntl) >> 8 & 7] / 8;
    std::vector<uint8_t> wrapped(bytes);
    for (unsigned y = 0; y < h; ++y) {
        const size_t from = (start + row * y) % size;
        const uint8_t* p = vram_.data() + from;
        if (from + bytes > size) {
            for (size_t i = 0; i < bytes; ++i) wrapped[i] = vram_[(from + i) % size];
            p = wrapped.data();
        }
        uint32_t* out = &rgb[size_t(y) * w];
        if (rage()) rageLine(p, w, out);
        else dac_.line(p, y, w, out);
        if (monitor_->monochrome)
            for (unsigned x = 0; x < w; ++x) out[x] = monitor_->shown(out[x]);
    }
    if (rage()) overlay(rgb, w, h);
    // --- the chip's own cursor: 64 pixels of two bits a line (PRG 2-49) ---
    if (reg(kGenTestCntl) & kCursorOn) {
        const uint32_t position = reg(kCursorPosition), size2 = reg(kCursorSize);
        const unsigned skipX = size2 & 63, skipY = size2 >> 16 & 63;
        const size_t image = size_t(reg(kCursorOffset) & 0xFFFFF) * 8;
        const bool indexed = !rage() && (reg(kGenCntl) >> 8 & 7) <= 2;
        auto colour = [&](uint32_t c) {
            if (!indexed) return c >> 8;
            uint32_t out = 0;
            const uint8_t one[4] = {uint8_t(c), 0, 0, 0};
            dac_.line(one, ~0u, 1, &out);
            return out;
        };
        const uint32_t colours[2] = {colour(reg(kCursorColour0)), colour(reg(kCursorColour1))};
        for (unsigned y = 0; y + skipY < 64 && (position >> 16 & 0x7FF) + y < h; ++y)
            for (unsigned x = 0; x + skipX < 64 && (position & 0x7FF) + x < w; ++x) {
                const unsigned v = vram_[(image + y * 16 + ((x + skipX) >> 2)) % size] >> (2 * ((x + skipX) & 3)) & 3;
                uint32_t& p = rgb[size_t((position >> 16 & 0x7FF) + y) * w + (position & 0x7FF) + x];
                if (v < 2) p = colours[v];
                else if (v == 3) p = ~p & 0xFFFFFF;
            }
    }
    return true;
}

// pixels lie low byte first
void Mach64::rageLine(const uint8_t* p, unsigned w, uint32_t* out) const {
    const unsigned format = reg(kGenCntl) >> 8 & 7;
    const bool lowFirst = reg(kGenCntl) >> 11 & 1;
    for (unsigned x = 0; x < w; ++x) {
        switch (format) {
            case 1: out[x] = rageDac_.indexed(p[x / 2] >> (((x & 1) != 0) == lowFirst ? 4 : 0) & 15); break;
            case 2: out[x] = rageDac_.indexed(p[x]); break;
            case 3: case 4: {
                const unsigned v = p[2 * x] | unsigned(p[2 * x + 1]) << 8;
                const unsigned r = format == 3 ? v >> 10 & 31 : v >> 11;
                const unsigned g = format == 3 ? (v >> 5 & 31) << 3 : (v >> 5 & 63) << 2;
                out[x] = rageDac_.direct(uint8_t(r << 3), uint8_t(g), uint8_t((v & 31) << 3));
                break;
            }
            case 5: out[x] = rageDac_.direct(p[3 * x + 2], p[3 * x + 1], p[3 * x]); break;
            default: out[x] = rageDac_.direct(p[4 * x + 2], p[4 * x + 1], p[4 * x]); break;
        }
    }
}

std::string Mach64::describe() const {
    char line[400];
    const uint32_t off = reg(kCrtcOffPitch);
    std::snprintf(line, sizeof line,
                  "%s: %zu KB, %s; %u x %u, %u bits, clock %.3f MHz, %.2f Hz, %llu frames; offset $%X pitch %u, "
                  "gen $%08X int $%02X clk $%02X mem $%08X cfg $%X, engine %s%s",
                  name_.c_str(), vram_.size() >> 10, monitor_->name, width(), height(), bitsPerPixel(),
                  pixelClockHz() / 1e6, frameRate(), frames_, unsigned(off & 0xFFFFF) * 8,
                  unsigned(off >> 22) * 8, unsigned(reg(kGenCntl)), unsigned(reg(kIntCntl)), unsigned(reg(kClockCntl)),
                  unsigned(reg(kMemCntl)), unsigned(reg(kConfigCntl)), reg(kGenTestCntl) & kEngineOn ? "on" : "off",
                  op_.active ? ", waiting for host data" : "");
    std::string text = line;
    if (rage()) {
        text += "; plls";
        for (unsigned i = 1; i < 13; ++i) std::snprintf(line, sizeof line, " %02X", rageDac_.pll(i)), text += line;
        std::snprintf(line, sizeof line, "; bus $%08X, video config $%X capture $%X trigger $%08X, %llu fields stored",
                      unsigned(reg(kBusCntl)), unsigned(reg(kVideoConfig)), unsigned(captureRead(kCaptureConfig)),
                      unsigned(captureRead(kTrigger)), static_cast<unsigned long long>(fieldsStored_));
        text += line;
        std::snprintf(line, sizeof line, "; %llu trapezoids, %llu pixels through the 3d pipe", trapezoids_, pipePixels_);
        if (gt()) text += line;
    }
    return text;
}

}  // namespace happymac
