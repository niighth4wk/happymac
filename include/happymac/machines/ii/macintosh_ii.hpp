// macintosh_ii.hpp - the macintosh ii and the boards built on it
// references: Guide to the Macintosh Family Hardware 2e ch. 1-4, 12, figures 3-6, 3-7; MC68020, MC68030, MC68881 User's Manuals; the machines' ROMs

#pragma once

#include <vector>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/devices/adb/adb.hpp"
#include "happymac/devices/sound/apple_sound_chip.hpp"
#include "happymac/devices/video/classic_video.hpp"
#include "happymac/devices/floppy/floppy_drive.hpp"
#include "happymac/devices/floppy/iwm.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/scsi/ncr5380.hpp"
#include "happymac/devices/expansion/nubus_card.hpp"
#include "happymac/devices/expansion/nubus_slots.hpp"
#include "happymac/devices/power/power_supply.hpp"
#include "happymac/devices/video/toby_frame_buffer.hpp"
#include "happymac/devices/system/dsack_responder.hpp"
#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/devices/serial/scc.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/system/via.hpp"
#include "happymac/machines/machine.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/memory.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/scheduler.hpp"
#include "happymac/devices/serial/scc_recovery.hpp"

namespace happymac {

// the ii, ii fdhd, iix, iicx, se/30 and iifx board
// a ii shows nothing until a video card is fitted
class MacintoshII {
public:
    // --- the 32-bit blocks (GMFH figure 3-7) ---
    static constexpr Address kBlockRam = 0x00000000;
    static constexpr Address kBlockRom = 0x40000000;
    static constexpr Address kBlockIo = 0x50000000;
    // 256 MB per slot, $9-$E
    static constexpr Address kBlockSuperSlot = 0x60000000;
    // the card window: a bus error from the main processor (GMFH)
    static constexpr Address kBlockCardWindow = 0xF0000000;
    // 16 MB per slot, $9-$E
    static constexpr Address kBlockStandardSlot = 0xF1000000;

    // --- i/o device selects (GMFH figure 3-7) ---
    static constexpr Address kVia1Base = 0x50000000;
    static constexpr Address kVia2Base = 0x50002000;
    static constexpr Address kSccBase = 0x50004000;
    static constexpr Address kScsiHandshakeBase = 0x50006000;
    static constexpr Address kScsiBase = 0x50010000;
    static constexpr Address kScsiDmaBase = 0x50012000;
    static constexpr Address kAscBase = 0x50014000;
    static constexpr Address kIwmBase = 0x50016000;

    // $2000 per device; registers 512 bytes apart
    static constexpr Address kRegisterStride = 512;
    static constexpr Address kDeviceWindow = 0x2000;

    // the i/o block repeats; A16-A13 select (figure 3-7)
    // the rom reaches VIA1 at $50F00000 first
    static constexpr Address kIoDeviceSelect = 0xFF01E000;
    // a via access averages 0.5 us: eight clocks (GMFH ch. 4)
    static constexpr unsigned kViaAccessClocks = 8;

    // VIA1 port A (GMFH table 4-5); vOverlay is bit 4
    enum Via1PortA : unsigned {
        kVSync = 3,      ///< "1 = synchronous modem support on SCC channel A"
        kVOverlay = 4,   ///< "1 = ROM overlay address map is used"
        kVHeadSel = 5,   ///< floppy disk state-control line SEL
        kCpuId1 = 6,     ///< "Identifies different models"
        kVSccWReq = 7,   ///< "0 = SCC Wait/Request, channel A or B"
    };

    // VIA1 port B (GMFH table 4-14); VIA2 PB3 is the amu's mode
    // the rom's _SwapMMUMode: low 24-bit, high 32-bit
    enum Via2PortB : unsigned {
        kAmuThirtyTwoBit = 3,
    };

    enum Via1PortB : unsigned {
        kRtcData = 0, kRtcClk = 1, kRtcEnb = 2,
        kVFDBInt = 3,    ///< "0 = ADB interrupt (/ADB.INT)"
        kVFDesk1 = 4,    ///< "ADB state input 0 (ADB.ST0)"
        kVFDesk2 = 5,    ///< "ADB state input 1 (ADB.ST1)"
        kVSndEnb = 7,    ///< "0 = sound enable (for software compatibility)"
    };

    // 15.6672 MHz (GMFH ch. 1)
    static constexpr Hertz kCpuClock = 15'667'200;
    static constexpr Hertz kSccClock = rate::kScc;

    static constexpr size_t kRomSize = 256u * 1024u;

    // card: a declaration rom for a slot the caller chooses
    // an IWM, or the fdhd kit's SWIM (Service Procedures 5.15)
    enum class FloppyController { Iwm, Swim };

    // which board: ii, iix (68030, swim, 68882), iicx (three slots), se/30 (GMFH ch. 1, 2)
    enum class Board { MacintoshII, MacintoshIIx, MacintoshIIcx, MacintoshSE30 };

    explicit MacintoshII(RomImage rom, size_t ramBytes = 8u * 1024u * 1024u,
                         std::vector<uint8_t> card = {}, unsigned cardSlot = 0x9,
                         FloppyController controller = FloppyController::Iwm,
                         const char* name = "Macintosh II",
                         Board board = Board::MacintoshII,
                         std::vector<uint8_t> videoRom = {})
        : rom_(std::move(rom)),
          card_(card.empty()
                    ? nullptr
                    // a video card: the toby frame buffer's whole megabyte
                    : new TobyFrameBuffer("slot card", cardSlot,
                                          std::move(card))),
          // an unclaimed address ends in a bus error
          // the rom reads $58000000 at startup with its vectors set
          machine_(name, AddressDecoder::Unmapped::BusError),
          ram_("RAM", ramBytes),
          romDevice_("ROM", rom_.bytes()),
          // an MC68020: the instructions the part has
          controller_(controller),
          board_(board),
          fpu_(board != Board::MacintoshII ? Mc68881::Variant::Mc68882
                                           : Mc68881::Variant::Mc68881),
          cpu_(machine_, board != Board::MacintoshII
                             ? M68000::Model::Mc68030
                             : M68000::Model::Mc68020) {
        // and an MC68881 (GMFH)
        cpu_.attachFloatingPoint(fpu_);
        // the GLUE holds the cpu through a handshaked scsi byte (GMFH ch. 3)
        scsi_.setPseudoDmaHoldoff(true);
        scsi_.setHandshakeAddressBit(10);
        if (board_ == Board::MacintoshSE30) buildSe30Video(std::move(videoRom));
        configureWaitStates();
        configureClocks();
        configureDecoder(ramBytes);
        configureViaWiring();
    }

    const MachineProfile& profile() const {
        return profileFor(MachineKind::MacintoshII);
    }

    Machine& machine() { return machine_; }
    M68000& cpu() { return cpu_; }
    const Mc68881& fpu() const { return fpu_; }
    Ram& ram() { return ram_; }
    const RomImage& rom() const { return rom_; }
    Via& via() { return via1_; }
    Via& via2() { return via2_; }
    Scc& scc() { return scc_; }
    Iwm& iwm() { return swim_.iwm(); }
    // the swim, or null on a ii as shipped
    Swim* swim() {
        return controller_ == FloppyController::Swim ? &swim_ : nullptr;
    }
    bool hasSwim() const { return controller_ == FloppyController::Swim; }
    RealTimeClock& clockChip() { return rtc_; }
    AdbTransceiver& adb() { return adb_; }
    AdbKeyboard& adbKeyboard() { return adbKeyboard_; }
    AdbMouse& adbMouse() { return adbMouse_; }
    AppleSoundChip& sound() { return asc_; }
    // a plug in the sound out jack; its switch pulls v2SNDEXT low,
    // and the se/30's line is low always (GMFH ch. 13)
    void plugHeadphones(bool plugged) {
        if (soundJackDriver_ >= 0)
            soundJackLine_.driveTristate(soundJackDriver_, false, plugged);
        asc_.setJackPlugged(plugged);
    }
    FloppyDrive& internalDrive() { return internalDrive_; }
    FloppyDrive& externalDrive() { return externalDrive_; }
    // the drive in extra position i of floppyBaysFor, or null
    FloppyDrive* extraFloppyDrive(unsigned i) { return i == 0 ? &externalDrive_ : nullptr; }
    ScsiBus* scsiBusOrNull() { return &scsiBus_; }
    NuBusCard* card() { return card_.get(); }
    // fit cards in the other slots before power-on
    // each /NMRQ into the GLUE's OR and VIA2 port A (GMFH ch. 3)
    void fitSlotCards(const std::vector<NuBusFit>& fits) {
        if (card_) cards_.reserve(card_->slot());
        cards_.fit(machine_, fits, kFirstSlot, nuBusSlots(),
                   [this](unsigned i) -> Signal& { return *slotInterruptLines_[i]; });
    }
    NuBusCardSet& slotCards() { return cards_; }
    // the GLUE's OR of the six /NMRQ lines
    Signal& slotInterrupt() { return slotInterruptOr_; }
    Signal& slotInterrupt(unsigned slot) {
        return *slotInterruptLines_[slot - kFirstSlot];
    }
    // the amu's map; on a 68030 board the mmu maps instead
    bool addressModeIsThirtyTwoBit() const { return amuModeLine_.level(); }
    Board board() const { return board_; }
    // the se/30's built-in video; null elsewhere
    ClassicVideo* builtInVideo() { return se30Video_.get(); }
    // the 68030 boards: no amu, 68882, one ram/rom wait state
    bool hasMc68030() const { return board_ != Board::MacintoshII; }
    // whether the supply is on; always on the se/30
    bool supplyOn() const { return supply_.on(); }
    // slots $9-$E, or $9-$B on the iicx; none on the se/30 (GMFH ch. 3, 4)
    unsigned nuBusSlots() const {
        if (board_ == Board::MacintoshSE30) return 0u;
        return board_ == Board::MacintoshIIcx ? 3u : kNuBusSlots;
    }
    bool hasSlot(unsigned slot) const {
        return slot >= kFirstSlot && slot < kFirstSlot + nuBusSlots();
    }

    // adb reports the event manager's code: halve the transition code
    void key(uint8_t transitionCode, bool down) {
        adbKeyboard_.key(static_cast<uint8_t>(transitionCode >> 1), down);
    }
    void moveMouse(int dx, int dy) { adbMouse_.move(dx, dy); }
    void setMouseButton(bool down) { adbMouse_.setButton(down); }

    // an MC68851 in the amu's socket, the ii board only (GMFH ch. 3); before power-on
    void fitPagedMmu(bool fitted) {
        if (board_ != Board::MacintoshII || fitted == (pmmu_ != nullptr)) return;
        if (!fitted) {
            cpu_.attachPagedMmu(nullptr);
            pmmu_.reset();
            amuModeLine_.driveTristate(pmmuFc3Driver_, false, false);
            return;
        }
        // table searches run on the physical bus
        Mc68851::PhysicalBus bus;
        bus.readLong = [this](Address a, uint32_t& v) {
            Termination how{};
            v = static_cast<uint32_t>(machine_.read(a, 4, &how));
            return how != Termination::Berr && how != Termination::TransferError;
        };
        bus.writeLong = [this](Address a, uint32_t v) {
            const Termination how = machine_.write(a, 4, v);
            return how != Termination::Berr && how != Termination::TransferError;
        };
        pmmu_ = std::make_unique<Mc68851>(std::move(bus));
        cpu_.attachPagedMmu(pmmu_.get());
        // no amu: addresses go to the GLUE as the pmmu gives them
        machine_.setAddressTranslator({});
        // vFC3 is the pmmu's input: high only during its own table search,
        // which the cpu never sees (GMFH ch. 4)
        if (pmmuFc3Driver_ < 0) pmmuFc3Driver_ = amuModeLine_.addDriver();
        amuModeLine_.drive(pmmuFc3Driver_, false);
    }
    Mc68851* pagedMmu() { return pmmu_.get(); }

    void resetDevices() {
        // the pmmu is on the reset line
        if (pmmu_) pmmu_->reset();
        cards_.reset();
        via1_.reset(true);  via1_.reset(false);
        via2_.reset(true);  via2_.reset(false);
        swim_.reset(true);  swim_.reset(false);
        scsi_.reset(true);  scsi_.reset(false);
        scc_.reset(true);   scc_.reset(false);
        asc_.reset();
        adb_.reset();
    }

    void powerOn() {
        resetDevices();
        rtc_.start();
        adb_.start();
        // the card's oscillator starts with power
        if (auto* toby = dynamic_cast<TobyFrameBuffer*>(card_.get()))
            toby->start();
        cards_.start();
        tickVerticalBlank();
        if (se30Video_) se30Video_->start();
        machine_.setResetOutput([this] { resetDevices(); });
        // reset leaves NaNs, FPCR and FPSR zero (MC68881UM 6.4.2.1)
        fpu_.reset();
        cpu_.reset();
    }

private:
    // the GLUE's wait states (GMFH): one for iwm and plain scsi, asc 2/1
    // ram and rom two on the ii; scc and via waits are not fixed costs
    // the OR's output is low while any slot pulls its line low
    void updateSlotOr() {
        bool any = false;
        for (unsigned i = 0; i < kNuBusSlots; ++i)
            if (!slotInterruptLines_[i]->level()) any = true;
        // active low: pulled down while any slot asserts
        slotInterruptOr_.drive(slotInterruptOrDriver_, !any);
    }

    // the iix's memory takes one wait state (GMFH)
    // 68030 asynchronous cycles are three clocks: the third charged here
    // the se/30's video: an 8 KB rom and 64 KB of vram (GMFH ch. 12)
    void buildSe30Video(std::vector<uint8_t> image) {
        videoRam_ = std::make_unique<Ram>("Video RAM", kSe30VideoRamBytes);
        if (image.empty()) image.assign(kSe30VideoRomBytes, 0xFF);
        videoRom_ = std::make_unique<Rom>("Video ROM", std::move(image));
        se30Video_ = std::make_unique<ClassicVideo>(
            machine_, *videoRam_, kSe30MainScreen, kSe30AlternateScreen);
        // its vbl is slot $E's interrupt, enabled by vSyncEnA (GMFH ch. 4)
        videoInterruptDriver_ = slotInterruptLines_[kSlotE - kFirstSlot]->addDriver();
        se30Video_->verticalBlanking().observe([this](bool blanking) {
            if (blanking && !videoInterruptEnableLine_.level())
                videoInterruptLatched_ = true;
            updateVideoInterrupt();
        });
        videoInterruptEnableLine_.observe([this](bool disabled) {
            if (disabled) videoInterruptLatched_ = false;
            updateVideoInterrupt();
        });
        updateVideoInterrupt();
    }
    void updateVideoInterrupt() {
        // /NMRQ is active low
        slotInterruptLines_[kSlotE - kFirstSlot]->drive(
            videoInterruptDriver_, !videoInterruptLatched_);
    }

    void configureWaitStates() {
        const unsigned memory = hasMc68030() ? 1u : 2u;
        const unsigned asynchronous = hasMc68030() ? 1u : 0u;
        // the processor's own cycle: three clocks, or two plus one
        const unsigned busCycleClocks = hasMc68030() ? 2u : 3u;
        machine_.setWaitStates([this, memory, asynchronous, busCycleClocks](
                                   const BusCycle& cycle) -> unsigned {
            const Address a = cycle.address;
            if ((a & 0xF0000000u) == kBlockRam ||
                (a & 0xF0000000u) == kBlockRom)
                return memory + asynchronous;
            if ((a & 0xF0000000u) != kBlockIo) return asynchronous;
            // through the decoder's select lines, so the $50F00000 image counts
            const Address device = a & kIoDeviceSelect;
            // a via access takes 0.5 us on average (GMFH ch. 4)
            if (device == kVia1Base || device == kVia2Base)
                return kViaAccessClocks - busCycleClocks;
            // the GLUE holds back an scc access 2.2 us after the last (GMFH ch. 3)
            if (device == kSccBase)
                return asynchronous + sccRecovery_.holdOff(machine_, kCpuClock,
                                                           busCycleClocks + asynchronous);
            if (device == kIwmBase) return 1 + asynchronous;
            if (device == kScsiBase || device == kScsiDmaBase)
                return 1 + asynchronous;
            if (device == kAscBase)
                return (cycle.kind == AccessKind::Write ? 1u : 2u) +
                       asynchronous;
            return asynchronous;
        });
        // wait states pass where they fall, before the device sees it
        machine_.setWaitStatesWhereTheyFall(true);
    }

    // the 60.15 Hz pulse VIA2 sends to VIA1
    // 704 x 370 off the 15.6672 MHz clock, as the classic video
    static constexpr unsigned kVerticalBlankDivisor = 704u * 370u;

    void tickVerticalBlank() {
        verticalBlankLine_.drive(verticalBlankDriver_, true);
        verticalBlankLine_.drive(verticalBlankDriver_, false);
        machine_.scheduler().scheduleAfter(
            machine_.clock().ticksPerCycle(kCpuClock) * kVerticalBlankDivisor,
            [this] { tickVerticalBlank(); }, "VIA2 60.15 Hz");
    }

    void configureClocks() {
        machine_.clock().addDomain(kCpuClock);
        machine_.clock().addDomain(kSccClock);
        // the cable gets a clock: polled reads need the gap between bytes
        scsiBus_.useScheduler(
            machine_.scheduler(),
            Tick(double(machine_.clock().masterRate()) *
                 double(ScsiBus::kByteTimeNanoseconds) / 1e9));
        scsiBus_.useClock(machine_.clock());
        machine_.setBusClockTicks(machine_.clock().ticksPerCycle(kCpuClock));
        // no watchdog: none is described for the ii
        machine_.setBusWatchdog(Machine::kNoWatchdog);

        // a stall limit lets the caller regain control and ask hung()
        machine_.setStallLimit(machine_.clock().masterRate() / 100);  // 10 ms
    }

    // --- the ram banks ---
    // bank a: four simms; bank b: none, or four of no larger ics (GMFH ch. 5)
    void splitRam(size_t total) {
        bankABytes_ = total;
        bankBBytes_ = 0;
        for (size_t a : kBankBytes)
            for (size_t b : {size_t(0), kBankBytes[0], kBankBytes[1], kBankBytes[2], kBankBytes[3]})
                if (a + b == total && b <= a) {
                    bankABytes_ = a;
                    bankBBytes_ = b;
                    return;
                }
        // not a real configuration (a test's size): one bank
    }

    // the ram-size bits pick the address line that selects bank b (GMFH
    // ch. 4); lines above it are not decoded, so the banks alternate
    // through block 0, and each bank's simms repeat through its window
    // the rom's sizing needs bank b to end at twice the boundary
    void placeBanks() {
        const unsigned bits = (ramSize1Line_.level() ? 2u : 0u) | (ramSize0Line_.level() ? 1u : 0u);
        const Address boundary = static_cast<Address>(kBankBytes[bits]);
        auto& d = machine_.decoder();

        DecodeRule a;
        a.name = "RAM bank A";
        a.significant = 0xC0000000u | boundary;
        a.match = kBlockRam;
        a.select = static_cast<Address>(roundUpToPower(bankABytes_) - 1u);
        a.modes = MapMode::Normal;
        a.device = &ram_;
        d.replaceRule(bankARule_, a);

        DecodeRule b;
        b.significant = 0xC0000000u | boundary;
        b.match = kBlockRam | boundary;
        b.modes = MapMode::Normal;
        if (bankBBytes_ != 0) {
            b.name = "RAM bank B";
            b.select = static_cast<Address>(bankBBytes_ - 1u);
            b.deviceOffset = static_cast<Address>(bankABytes_);
            b.device = &ram_;
        } else {
            // an empty bank: the glue ends the cycle, nothing drives data
            b.name = "RAM bank B (empty)";
            b.device = &emptyBank_;
        }
        d.replaceRule(bankBRule_, b);
    }

    static size_t roundUpToPower(size_t n) {
        size_t p = 1;
        while (p < n) p <<= 1;
        return p;
    }

    void configureDecoder(size_t ramBytes) {
        auto& d = machine_.decoder();

        // the overlay maps $00000000-$3FFFFFFF to rom (GMFH)
        DecodeRule overlayRom;
        overlayRom.name = "ROM (overlay)";
        overlayRom.significant = 0xC0000000;   // A31-A30 = 00
        overlayRom.match = 0x00000000;
        overlayRom.select = static_cast<Address>(kRomSize - 1);
        overlayRom.modes = MapMode::Overlay;
        overlayRom.device = &romDevice_;
        d.addRule(overlayRom);

        // rom repeats through its block: the reset vector is $4080002A
        DecodeRule romRule;
        romRule.name = "ROM";
        romRule.significant = 0xF0000000;      // A31-A28 select the ROM block
        romRule.match = kBlockRom;
        romRule.select = static_cast<Address>(kRomSize - 1);
        romRule.modes = MapMode::Any;
        romRule.device = &romDevice_;
        d.addRule(romRule);

        // two banks; where b starts follows VIA2 PA7-6 (GMFH tables 4-9, 4-10)
        splitRam(ramBytes);
        bankARule_ = d.rules().size();
        d.addRule(DecodeRule{});
        bankBRule_ = d.rules().size();
        d.addRule(DecodeRule{});
        placeBanks();

        // interrupt acknowledge: /AVEC is tied low, all autovectored (GMFH)
        DecodeRule autovectorRule;
        autovectorRule.name = "autovector (/AVEC)";
        autovectorRule.significant = 0xFFFFFFF0;
        autovectorRule.match = 0xFFFFFFF0;
        autovectorRule.select = 0x0000000E;    // A3-A1 carry the level
        autovectorRule.modes = MapMode::Any;
        autovectorRule.device = &autovector_;
        autovectorRule.termination = Termination::Vpa;
        d.addRule(autovectorRule);

        // each device owns $2000, registers from A12-A9; A23-A17 not decoded
        auto io = [&](const char* name, Address base, Device* device,
                      Termination how) {
            DecodeRule r;
            r.name = name;
            r.significant = kIoDeviceSelect;
            r.match = base;
            r.select = 0x00001E00;                  // A12-A9, 512-byte stride
            r.modes = MapMode::Any;
            r.device = device;
            r.termination = how;
            // 8-bit i/o: the cpu splits wider transfers (GMFH)
            r.portBytes = 1;
            d.addRule(r);
        };

        // the vias are 6800-style: /VPA
        io("VIA1", kVia1Base, &via1_, Termination::Vpa);
        io("VIA2", kVia2Base, &via2_, Termination::Vpa);
        // the scc: A2-A1 the port, A0 the parity, not the 512-byte stride
        DecodeRule sccRule;
        sccRule.name = "SCC";
        sccRule.significant = kIoDeviceSelect;
        sccRule.match = kSccBase;
        sccRule.select = 0x00000007;
        sccRule.modes = MapMode::Any;
        sccRule.device = &scc_;
        sccRule.portBytes = 1;
        d.addRule(sccRule);

        // one 5380 in three windows: handshake, plain, pseudo-dma (figure 3-7)
        // the handshake and pseudo-dma windows assert /DACK
        for (const Address base : {kScsiHandshakeBase, kScsiBase,
                                   kScsiDmaBase}) {
            DecodeRule scsiRule;
            scsiRule.name = base == kScsiBase ? "SCSI"
                          : base == kScsiDmaBase ? "SCSI pseudo-DMA"
                                                 : "SCSI handshake";
            scsiRule.significant = kIoDeviceSelect;
            scsiRule.match = base;
            scsiRule.select = 0x00000270;
            scsiRule.modes = MapMode::Any;
            scsiRule.device = &scsi_;
            // a long transfer is four byte cycles (GMFH)
            scsiRule.portBytes = 1;
            if (base != kScsiBase) scsiRule.deviceOffset = 0x00000200;
            // the handshake window adds line 10; only it waits for DRQ
            if (base == kScsiHandshakeBase) scsiRule.deviceOffset = 0x00000600;
            d.addRule(scsiRule);
        }

        // the swim fits the iwm's socket (SWIM reference)
        if (controller_ == FloppyController::Swim)
            io("SWIM", kIwmBase, &swim_, Termination::Dtack);
        else
            io("IWM", kIwmBase, &swim_.iwm(), Termination::Dtack);

        // nubus: 16 MB standard and 256 MB super space per slot (GMFH ch. 3)
        // an empty slot, or one without a connector, bus errors
        if (card_ && hasSlot(card_->slot())) {
            // the card's video timing needs the machine's clock
            if (auto* toby = dynamic_cast<TobyFrameBuffer*>(card_.get()))
                toby->attachClock(machine_);

            DecodeRule slotRule;
            slotRule.name = "NuBus slot";
            slotRule.significant = 0xFF000000;
            slotRule.match = card_->slotBase();
            slotRule.select = 0x00FFFFFF;
            slotRule.modes = MapMode::Any;
            slotRule.device = card_.get();
            d.addRule(slotRule);
        }

        // the se/30's video in slot $E: ram from $FE000000, rom at the top
        if (se30Video_) {
            DecodeRule vrom;
            vrom.name = "Video ROM";
            vrom.significant = 0xFFFF0000;
            vrom.match = kSe30VideoRomBlock;
            vrom.select = static_cast<Address>(videoRom_->size() - 1);
            vrom.modes = MapMode::Any;
            vrom.device = videoRom_.get();
            d.addRule(vrom);
            DecodeRule vram;
            vram.name = "Video RAM";
            vram.significant = 0xFF000000;
            vram.match = kSe30VideoBlock;
            vram.select = static_cast<Address>(kSe30VideoRamBytes - 1);
            vram.modes = MapMode::Any;
            vram.device = videoRam_.get();
            d.addRule(vram);
        }

        // the asc: its 2 KB buffer and registers need A12-A0
        {
            DecodeRule r;
            r.name = "Sound (ASC)";
            r.significant = kIoDeviceSelect;
            r.match = kAscBase;
            r.select = 0x00001FFF;      // A12-A0: the whole $2000 window
            r.modes = MapMode::Any;
            r.device = &asc_;
            r.termination = Termination::Dtack;
            r.portBytes = 1;
            d.addRule(r);
        }
        // the asc has its own sample clock (GMFH ch. 13)
        asc_.attachClock(machine_.scheduler(), machine_.clock().masterRate());
    }

    // the amu's 24-bit map (GMFH figure 3-5): 1 MB of each range
    static Address translateTwentyFourBit(Address a) {
        const uint32_t low = a & 0x00FFFFFFu;   // the high 8 bits are ignored
        if (low < 0x800000u) return low;                       // RAM
        if (low < 0x900000u) return 0x40000000u | (low & 0x0FFFFFu);  // ROM
        if (low < 0xF00000u)                                   // slots $9-$E
            return 0xF0000000u | ((low & 0xF00000u) << 4) |
                   (low & 0x0FFFFFu);
        return 0x50000000u | (low & 0x0FFFFFu);                // I/O
    }

    void configureViaWiring() {
        via1_.attachPortA(kVSync, syncModemLine_);
        via1_.attachPortA(kVOverlay, overlayLine_);
        via1_.attachPortA(kVHeadSel, headSelLine_);
        // PA6 is vPage2 on the se/30, not CPU.ID1 (GMFH table 4-5)
        if (se30Video_)
            via1_.attachPortA(kCpuId1, se30Video_->screenPage());
        else
            via1_.attachPortA(kCpuId1, cpuId1Line_);
        via1_.attachPortA(kVSccWReq, sccWReqLine_);

        via1_.attachPortB(kRtcData, rtcDataLine_);
        via1_.attachPortB(kRtcClk, rtcClockLine_);
        via1_.attachPortB(kRtcEnb, rtcEnableLine_);
        via1_.attachPortB(kVFDBInt, adbInterruptLine_);
        via1_.attachPortB(kVFDesk1, adbState0Line_);
        via1_.attachPortB(kVFDesk2, adbState1Line_);
        via1_.attachPortB(kVSndEnb, soundEnableLine_);
        // v2SNDEXT: the jack's switch on the ii family, tied low on the se/30 (GMFH table 4-15)
        via2_.attachPortB(kV2SndExt, soundJackLine_);
        if (se30Video_) {
            // vSyncEnA on VIA1 PB6
            via1_.attachPortB(kVSyncEnA, videoInterruptEnableLine_);
            soundJackLine_.drive(soundJackLine_.addDriver(), false);
        } else {
            // the jack's switch: released with nothing plugged in
            soundJackDriver_ = soundJackLine_.addDriver();
            soundJackLine_.driveTristate(soundJackDriver_, true, false);
        }

        // the amu's mode line idles high: reset is 32-bit
        // 68030 boards have no amu; the rom reads PB3: iix low, iicx high
        // v2PowerOff, VIA2 PB2: low shuts off power (GMFH table 4-11, ch. 9)
        if (board_ != Board::MacintoshSE30) {
            via2_.attachPortB(kV2PowerOff, powerOffLine_);
            supply_.attachPowerOff(powerOffLine_);
        }

        if (board_ == Board::MacintoshII)
            via2_.attachPortB(kAmuThirtyTwoBit, amuModeLine_);
        else
            via2_.attachPortB(kAmuThirtyTwoBit, unusedFc3Line_);

        // v2CDis, VIA2 PB0, on the 68030's CDIS (GMFH table 4-11)
        // the rom never makes it an output: the line idles high
        if (hasMc68030()) {
            via2_.attachPortB(kV2CDis, cacheDisableLine_);
            // active low: caches disabled while low
            cacheDisableLine_.observe(
                [this](bool level) { cpu_.setCacheDisable(!level); });
            cpu_.setCacheDisable(!cacheDisableLine_.level());
        }

        // the 5380's IRQ on VIA2 CB2 (GMFH table 4-20)
        scsi_.attachInterrupt(scsiInterruptLine_);
        via2_.attachCb2(scsiInterruptLine_);

        // the asc's on VIA2 CB1 (table 4-20)
        asc_.attachInterrupt(ascInterruptLine_);
        // the se/30 mixes both channels; others take the left (GMFH ch. 13)
        if (board_ == Board::MacintoshSE30) {
            AppleSoundChip::Variant mixing;
            mixing.speakerMixesChannels = true;
            asc_.setVariant(mixing);
        }
        via2_.attachCb1(ascInterruptLine_);

        // v2RAM1/v2RAM0, VIA2 PA7-6: ram ic size, set by firmware (tables 4-9, 4-10)
        via2_.attachPortA(kV2Ram0, ramSize0Line_);
        via2_.attachPortA(kV2Ram1, ramSize1Line_);
        ramSize0Line_.observe([this](bool) { placeBanks(); });
        ramSize1Line_.observe([this](bool) { placeBanks(); });

        // six /NMRQ lines: ORed to VIA2 CA1, each also on port A (GMFH ch. 3)
        // active low, idle high
        for (unsigned i = 0; i < kNuBusSlots; ++i) {
            via2_.attachPortA(i, *slotInterruptLines_[i]);
            slotInterruptLines_[i]->observe([this](bool) { updateSlotOr(); });
        }
        via2_.attachCa1(slotInterruptOr_);
        slotInterruptOrDriver_ = slotInterruptOr_.addDriver();
        updateSlotOr();

        // a card's /NMRQ goes to its own slot's line
        if (kConnectSlotInterrupts && card_ != nullptr) {
            const unsigned slot = card_->slot();
            if (hasSlot(slot)) {
                if (auto* toby = dynamic_cast<TobyFrameBuffer*>(card_.get()))
                    toby->attachInterrupt(*slotInterruptLines_[slot - kFirstSlot]);
            }
        }
        if (board_ == Board::MacintoshII)
            amuModeLine_.observe([this](bool thirtyTwoBit) {
                if (pmmu_) return;
                if (thirtyTwoBit)
                    machine_.setAddressTranslator({});
                else
                    machine_.setAddressTranslator(&translateTwentyFourBit);
            });

        // adb on the via's shift register, as the se (table 4-14)
        via1_.attachCb1(adbClockLine_);
        via1_.attachCb2(adbDataLine_);
        // the 60.15 Hz interrupt VIA2 makes for VIA1 CA1 (GMFH ch. 4)
        // not vertical blanking: a free oscillator at the classic rate
        via1_.attachCa1(verticalBlankLine_);
        via1_.attachCa2(oneSecondLine_);
        adb_.attachClock(adbClockLine_);
        adb_.attachData(adbDataLine_);
        adb_.attachState0(adbState0Line_);
        adb_.attachState1(adbState1Line_);
        adb_.attachInterrupt(adbInterruptLine_);
        adb_.addDevice(adbKeyboard_);
        adb_.addDevice(adbMouse_);

        rtc_.attachEnable(rtcEnableLine_);
        rtc_.attachClock(rtcClockLine_);
        rtc_.attachData(rtcDataLine_);
        rtc_.attachOneSecond(oneSecondLine_);
        swim_.attachSelect(headSelLine_);

        // the drives regulate their own speed: no disk-speed pwm (GMFH ch. 3)
        for (FloppyDrive* drive : {&internalDrive_, &externalDrive_})
            drive->setSelfRegulating(true);
        scc_.attachInterrupt(sccInterrupt_);
        // /W/REQA and /W/REQB wire-ORed onto the VIA (GMFH ch. 4)
        scc_.attachWaitRequest(Scc::kChannelA, sccWReqLine_);
        scc_.attachWaitRequest(Scc::kChannelB, sccWReqLine_);
        // PCLK and both /RTxC at 3.672 MHz (IM III; GMFH ch. 3)
        scc_.attachClock(machine_.scheduler(), machine_.clock());

        // the overlay, the one port bit that changes the map
        overlayLine_.observe([this](bool overlay) {
            machine_.decoder().setMode(overlay ? MapMode::Overlay
                                               : MapMode::Normal);
        });
        machine_.decoder().setMode(overlayLine_.level() ? MapMode::Overlay
                                                        : MapMode::Normal);

        // the GLUE's levels: VIA1 1, VIA2 2, SCC 4, switch 7 (GMFH table 3-4)
        via1_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        via2_.interruptRequest().observe([this](bool) { updateInterruptLines(); });
        sccInterrupt_.observe([this](bool) { updateInterruptLines(); });
        programmersSwitch_.observe([this](bool) { updateInterruptLines(); });
    }

    void updateInterruptLines() {
        unsigned level = 0;
        if (via1_.interruptRequest().level()) level = 1;
        if (via2_.interruptRequest().level()) level = 2;
        if (sccInterrupt_.level()) level = 4;
        if (programmersSwitch_.level()) level = 7;
        cpu_.setInterruptLevel(level);
    }

    RomImage rom_;
    std::unique_ptr<NuBusCard> card_;
    Machine machine_;
    // the cards in the slots card_ does not hold
    NuBusCardSet cards_;
    Ram ram_;
    Rom romDevice_;
    VpaResponder autovector_{"autovector"};

    // the vias' E clock: 783.36 kHz, cpu clock / 20 (GMFH ch. 4)
    static constexpr Hertz kViaClock = kCpuClock / 20;
    Via via1_{"VIA1", machine_, kViaClock, 9};
    Via via2_{"VIA2", machine_, kViaClock, 9};

    FloppyController controller_ = FloppyController::Iwm;
    Board board_ = Board::MacintoshII;
    // two internal bays, no external port (Service Procedures Vol. Two)
    // the fdhd kit: superdrive first, the 800K second
    FloppyDrive internalDrive_{"internal drive", true, true,
                               controller_ == FloppyController::Swim};
    // the iix: second bay empty (GMFH ch. 1); the iicx: the port (ch. 2)
    FloppyDrive externalDrive_{board_ == Board::MacintoshIIcx ||
                                       board_ == Board::MacintoshSE30
                                   ? "external drive"
                                   : "second internal drive",
                               board_ == Board::MacintoshII &&
                                   controller_ == FloppyController::Swim,
                               true};
    // a Swim holds an Iwm; controller_ decides which is on the bus
    Swim swim_{"SWIM", machine_, 9, internalDrive_, externalDrive_};
    RealTimeClock rtc_{"RTC", machine_};
    ScsiBus scsiBus_;
    // the scc's 2.2 us hold-off (GMFH ch. 3)
    SccRecovery sccRecovery_;
    Ncr5380 scsi_{"SCSI", scsiBus_, 4, 9};
    Scc scc_{"SCC", 1};
    AdbTransceiver adb_{"ADB", machine_};
    AppleSoundChip asc_{"ASC"};
    AdbKeyboard adbKeyboard_;
    AdbMouse adbMouse_;

    Signal& overlayLine_ = machine_.addSignal("vOverlay", Combine::Exclusive, true);
    Signal& headSelLine_ = machine_.addSignal("vHeadSel", Combine::Exclusive);
    Signal& syncModemLine_ = machine_.addSignal("vSync", Combine::Exclusive);
    Signal& soundEnableLine_ = machine_.addSignal("vSndEnb", Combine::Exclusive, true);
    // CPU.ID1: low on the ii and iix, high on the iicx (GMFH; the rom)
    Signal& cpuId1Line_ = machine_.addSignal(
        "CPU.ID1", Combine::Exclusive, board_ == Board::MacintoshIIcx);
    Signal& sccWReqLine_ = machine_.addSignal("vSCCWReq", Combine::WiredAnd, true);
    Signal& rtcEnableLine_ = machine_.addSignal("rTCEnb", Combine::Exclusive);
    Signal& rtcClockLine_ = machine_.addSignal("rTCClk", Combine::Exclusive);
    Signal& rtcDataLine_ = machine_.addSignal("rTCData", Combine::Exclusive);
    Signal& oneSecondLine_ = machine_.addSignal("one-second", Combine::Exclusive);
    Signal& verticalBlankLine_ =
        machine_.addSignal("VIA2 60.15 Hz", Combine::Exclusive);
    int verticalBlankDriver_ = verticalBlankLine_.addDriver();
    Signal& adbClockLine_ = machine_.addSignal("ADB clock", Combine::WiredAnd, true);
    Signal& adbDataLine_ = machine_.addSignal("ADB data", Combine::WiredAnd, true);
    // ST0 and ST1 idle high: state 3, idle
    Signal& adbState0Line_ =
        machine_.addSignal("ADB.ST0", Combine::Exclusive, true);
    Signal& adbState1Line_ =
        machine_.addSignal("ADB.ST1", Combine::Exclusive, true);
    Signal& adbInterruptLine_ = machine_.addSignal("/ADB.INT", Combine::WiredAnd, true);
    Signal& amuModeLine_ =
        machine_.addSignal("AMU 32-bit mode", Combine::Exclusive, true);
    // --- the se/30's video (GMFH figure 3-6; its declaration rom) ---
    static constexpr Address kSe30VideoBlock = 0xFE000000;
    static constexpr Address kSe30VideoRomBlock = 0xFEFF0000;
    static constexpr size_t kSe30VideoRamBytes = 64u * 1024u;   // "64 KB"
    static constexpr size_t kSe30VideoRomBytes = 8192u;         // "8192-byte"
    // the declaration rom's vpBaseOffset
    static constexpr Address kSe30MainScreen = 0x8040;
    static constexpr Address kSe30AlternateScreen = kSe30MainScreen - 0x8000;
    static constexpr unsigned kSlotE = 0xE;
    static constexpr unsigned kVSyncEnA = 6;   ///< VIA1 port B, SE/30 only
    static constexpr unsigned kV2SndExt = 6;   ///< VIA2 port B
    static constexpr unsigned kV2PowerOff = 2; ///< VIA2 port B, GMFH table 4-11
    Signal& powerOffLine_ =
        machine_.addSignal("/POWEROFF", Combine::Exclusive, true);
    PowerSupply supply_{machine_};
    std::unique_ptr<Ram> videoRam_;
    std::unique_ptr<Rom> videoRom_;
    std::unique_ptr<ClassicVideo> se30Video_;
    int videoInterruptDriver_ = 0;
    bool videoInterruptLatched_ = false;
    // vSyncEnA idles high: interrupt disabled
    Signal& videoInterruptEnableLine_ =
        machine_.addSignal("vSyncEnA", Combine::Exclusive, true);
    // v2SNDEXT: high with nothing in the sound jack
    Signal& soundJackLine_ =
        machine_.addSignal("v2SNDEXT", Combine::Exclusive, true);
    int soundJackDriver_ = -1;

    // vFC3 "not used": low on the iix, high on the iicx
    Signal& unusedFc3Line_ = machine_.addSignal(
        "vFC3 (not used)", Combine::Exclusive, board_ == Board::MacintoshIIcx);
    // v2CDis (GMFH table 4-11), idle high
    static constexpr unsigned kV2CDis = 0;
    Signal& cacheDisableLine_ =
        machine_.addSignal("v2CDis", Combine::Exclusive, true);
    // the 5380's IRQ, VIA2 CB2 (table 4-20)
    Signal& scsiInterruptLine_ =
        machine_.addSignal("SCSI IRQ", Combine::WiredOr);
    // /ASCIRQ on VIA2 CB1: active low, a falling edge asserts
    Signal& ascInterruptLine_ =
        machine_.addSignal("ASC IRQ", Combine::WiredAnd, true);

    // v2RAM1/0, VIA2 PA7-6 (table 4-9)
    static constexpr unsigned kV2Ram0 = 6;
    static constexpr unsigned kV2Ram1 = 7;
    // four simms of 256 Kbit, 1, 4 or 16 Mbit ics, by the bits (table 4-10)
    static constexpr size_t kBankBytes[4] = {1u << 20, 4u << 20, 16u << 20, 64u << 20};
    size_t bankABytes_ = 0;
    size_t bankBBytes_ = 0;
    size_t bankARule_ = 0;
    size_t bankBRule_ = 0;
    DsackResponder emptyBank_{"RAM bank B (no SIMMs)"};
    Signal& ramSize0Line_ =
        machine_.addSignal("v2RAM0", Combine::Exclusive);
    Signal& ramSize1Line_ =
        machine_.addSignal("v2RAM1", Combine::Exclusive);

    // slots $9-$E; each card's interrupt line is connected
    static constexpr bool kConnectSlotInterrupts = true;
    static constexpr unsigned kNuBusSlots = 6;
    static constexpr unsigned kFirstSlot = 0x9;
    // one /NMRQ per slot, idle high
    Signal* slotInterruptLines_[kNuBusSlots] = {
        &machine_.addSignal("/NMRQ.9", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.A", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.B", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.C", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.D", Combine::WiredAnd, true),
        &machine_.addSignal("/NMRQ.E", Combine::WiredAnd, true),
    };
    // the GLUE's OR of all six, to VIA2 CA1
    Signal& slotInterruptOr_ =
        machine_.addSignal("slot interrupt", Combine::WiredAnd, true);
    int slotInterruptOrDriver_ = 0;
    Signal& sccInterrupt_ = machine_.addSignal("SCC interrupt", Combine::WiredOr);
    Signal& programmersSwitch_ =
        machine_.addSignal("interrupt switch", Combine::WiredOr);
    Mc68881 fpu_;
    std::unique_ptr<Mc68851> pmmu_;
    int pmmuFc3Driver_ = -1;
    M68000 cpu_;
};

}  // namespace happymac
