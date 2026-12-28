// power_macintosh_7200.hpp - the power macintosh 7200 (catalyst)
// references: Power Macintosh 7200 Developer Note ("DN"); Power Macintosh 7200 schematic 820-0583;
//             Platinum ASIC ERS 1.0; TNT Bandit ASIC ERS 1.0; Grand Central ERS 1.02

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "happymac/devices/controllers/platinum.hpp"
#include "happymac/devices/video/dacula.hpp"
#include "happymac/machines/powermac/grand_central_board.hpp"
#include "happymac/machines/powermac/pci_cards.hpp"

namespace happymac {

// a 601 on platinum's bus, bandit's pci with grand central, curio, awacs and
// cuda, and dacula's video (DN ch. 2)
class PowerMacintosh7200 : public GrandCentralBoard<Ppc601> {
public:
    struct Model {
        const char* name;
        Hertz cpuClock;
        uint32_t straps;  // platinum's cpu id: the clock source and speed (Platinum ERS 4.7.1)
    };
    // the clock sources' select lines, bits 25 and 16; the speed code, bits 20-23
    static constexpr uint32_t kClockSource1 = 1u << 6, kClockSource0 = 1u << 15;
    static constexpr unsigned kSpeedShift = 8;
    // 31.3344 MHz * 12 / 5 on a bus of half that; 90 on 45 from 20 MHz
    static constexpr Model k7200at75{"Power Macintosh 7200/75", 75'202'560,
                                     kClockSource1 | kClockSource0 | 0b0001u << kSpeedShift};
    static constexpr Model k7200at90{"Power Macintosh 7200/90", 90'000'000,
                                     kClockSource1 | 0b1011u << kSpeedShift};
    static constexpr unsigned kBusRatio = 2;

    static constexpr unsigned kDimmSockets = 4;

    PowerMacintosh7200(RomImage rom, std::vector<uint8_t> cudaRom, size_t ramBytes, size_t vramBytes,
                       const Model& model = k7200at75)
        : GrandCentralBoard(model.name, std::move(rom), std::move(cudaRom), model.cpuClock,
                            "unassigned space (Platinum watchdog)"),
          model_(model),
          platinum_(model.straps, [this](const std::string& what) { stop(what); }) {
        platinum_.fitDram(banksFor(ramBytes));
        platinum_.fitVram(vramBytes);
        configureClocks(Platinum::kWatchdogClocks);
        configureDecoder();
        configureWiring();
        attachProcessor();
    }

    // dimms for a size, the largest first: 8, 16, 32 and 64 MB, the 16 and 64 of
    // two banks (DN table 4-1)
    static std::vector<Platinum::Geometry> banksFor(size_t ramBytes) {
        constexpr size_t kMb = 1u << 20;
        std::vector<Platinum::Geometry> banks;
        size_t left = ramBytes;
        for (unsigned socket = 0; socket < kDimmSockets && left; ++socket) {
            const size_t dimm = left >= 64 * kMb ? 64 * kMb : left >= 32 * kMb ? 32 * kMb : left >= 16 * kMb ? 16 * kMb : 8 * kMb;
            const Platinum::Geometry g = dimm >= 32 * kMb ? Platinum::k32Mb : Platinum::k8Mb;
            banks.push_back(g);
            banks.push_back(dimm == 64 * kMb || dimm == 16 * kMb ? g : Platinum::Geometry{});
            left -= std::min(left, dimm);
        }
        return banks;
    }

    Platinum& platinum() { return platinum_; }
    // the cache dimm: 256 KB of the 256, 512 and 1024 offered (DN ch. 4)
    static constexpr uint32_t kCacheDimmBytes = 256u << 10;
    void fitCacheSimm(bool fitted) { platinum_.cache().fit(fitted ? kCacheDimmBytes : 0); }
    Dacula& dacula() { return dacula_; }
    Ram& ram() { return platinum_.ram(); }
    uint64_t frameCount() const { return platinum_.frames(); }

    // --- the three pci slots (DN ch. 2) ---
    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) {
        return cards_.fit(fits, machine_, grandCentral_, [this](const std::string& what) { stop(what); }, bandit_.bus());
    }
    PciCards& pciCards() { return cards_; }

    // --- the picture: vram through dacula ---
    // each line's 32 cursor pixels come before the picture's
    bool screen(std::vector<uint32_t>& rgb, unsigned& width, unsigned& height) const {
        width = platinum_.activeClocks() * dacula_.pixelsPerVideoClock();
        height = platinum_.activeLines();
        if (!platinum_.videoRunning() || !width || !height || width > 2048 || height > 2048) return false;
        rgb.assign(size_t(width) * height, 0);
        if (!platinum_.pictureShown()) return true;
        const Monitor& monitor = platinum_.monitor();
        const auto& clut = dacula_.palette();
        const unsigned bytes = dacula_.bitsPerPixel() / 8;
        auto pack = [](uint8_t r, uint8_t g, uint8_t b) { return uint32_t(r) << 16 | uint32_t(g) << 8 | b; };
        for (unsigned y = 0; y < height; ++y) {
            uint32_t* out = &rgb[size_t(y) * width];
            unsigned at = Dacula::kPictureStart;
            for (unsigned x = 0; x < width; ++x, at += bytes) {
                uint8_t r = 0, g = 0, b = 0;
                if (bytes == 1) {
                    r = g = b = platinum_.displayByte(y, at);
                } else if (bytes == 2) {
                    const unsigned v = unsigned(platinum_.displayByte(y, at)) << 8 | platinum_.displayByte(y, at + 1);
                    r = v >> 10 & 0x1F;
                    g = v >> 5 & 0x1F;
                    b = v & 0x1F;
                } else {
                    r = platinum_.displayByte(y, at + 1);
                    g = platinum_.displayByte(y, at + 2);
                    b = platinum_.displayByte(y, at + 3);
                }
                out[x] = pack(clut[r].r, clut[g].g, clut[b].b);
            }
            if (dacula_.cursorOn())
                for (unsigned i = 0; i < Dacula::kCursorWidth; ++i) {
                    const uint8_t pair = platinum_.displayByte(y, Dacula::kCursorStart + i / 2);
                    const unsigned pixel = i & 1 ? pair & 0xF : pair >> 4, x = dacula_.cursorX() + i;
                    if (x >= width || pixel == 0) continue;
                    if (pixel == 1) out[x] ^= 0xFFFFFF;
                    else if (pixel >= 8) {
                        const Dacula::Colour& c = dacula_.cursorColour(pixel);
                        out[x] = pack(c.r, c.g, c.b);
                    }
                }
            for (unsigned x = 0; x < width; ++x) out[x] = monitor.shown(out[x]);
        }
        return true;
    }

private:
    // half speed in platinum's sleep mode: the rom halves the refresh count to keep its period
    static constexpr unsigned kSleepDivider = 2;
    unsigned sleepDivider() const { return platinum_.asleep() ? kSleepDivider : 1; }
    Tick busTicks() override { return machine_.clock().ticksPerCycle(model_.cpuClock) * kBusRatio * sleepDivider(); }
    void followSleep() {
        divideClock(sleepDivider());
        machine_.setBusClockTicks(busTicks());
        watchdog_.limit = Tick(Platinum::kWatchdogClocks) * busTicks();
    }
    uint8_t* dramBytes(uint32_t a, unsigned n) override { return platinum_.memoryBytes(a, n); }
    const uint32_t& dramChanges() override { return platinum_.changes(); }
    void otherMaster(uint32_t a, unsigned bytes, bool write) override {
        if (write) platinum_.cache().write(a, bytes >= 8);
    }
    // the slots' present pins, a link, box id 01 (sheet 16)
    uint16_t boardRegister() const override { return uint16_t(~(kLink | kBoxId1) & cards_.presence(0)); }

    void resetDevices() override {
        platinum_.reset();
        dacula_.clearRegisters();
        cards_.reset();
        resetIo();
    }
    static constexpr unsigned kVideoLine = 10;  // grand central's external interrupt (sheet 16)


    void configureDecoder() {
        // platinum's map (Platinum ERS table 4-1); all else is bandit's or nobody's
        addRule("RAM (Platinum)", 0x80000000, 0, 0x7FFFFFFF, platinum_.dram());
        addRomRule();
        addRule("VRAM", 0xFF000000, Platinum::kVramBase, 0x00FFFFFF, platinum_.vram());
        addRule("Platinum", 0xFFFF0000, Platinum::kRegisterBase, 0xFFFF, platinum_.registers());
        constexpr uint32_t kArea = PlatinumCache::kAreaBytes - 1;
        addRule("Platinum cache tags", ~kArea, PlatinumCache::kTagArea, kArea, platinum_.cache().tagArea());
        addRule("Platinum cache data", ~kArea, PlatinumCache::kDataArea, kArea, platinum_.cache().dataArea());
        addRule("PCI", 0, 0, 0xFFFFFFFF, elsewhere_);
    }

    void configureWiring() {
        Scheduler& s = machine_.scheduler();
        const auto unbuilt = [this](const std::string& what) { stop(what); };
        configureIo();
        grandCentral_.attachWindow(GrandCentral::kDevice2, dacula_, 0x10, 0x30);
        grandCentral_.attachWindow(GrandCentral::kDevice5, noSecondBoardRegister_, 0x1000, 0, 2);
        platinum_.onSleepChange([this] { followSleep(); });
        // --- video ---
        platinum_.attach(s, machine_.clock().masterRate());
        dacula_.onVideoClock([this](double hz) { platinum_.setVideoClock(hz); });
        platinum_.accelerator().attach(
            s, {[this](uint32_t a, unsigned n, uint8_t* data, bool write) { return blit(a, n, data, write); },
                [this](uint32_t a, unsigned words, bool write) { return blitClocks(a, words, write); },
                [this] { return busTicks(); }, unbuilt});
        platinum_.onVideoInterrupt([this](bool on) { grandCentral_.setExternal(kVideoLine, on); });
    }

    // --- the 601's bus tenures (Platinum ERS tables 4-2, 4-6, 4-9) ---
    static constexpr unsigned kLaterBeats = 3, kAddressOnlyClocks = 2, kRegisterClocks = 2;
    // arbitration, address, turnaround, DEVSEL* and data through bandit
    static constexpr unsigned kPciReadClocks = 6, kPciWriteClocks = 4;
    void timeTenure(Transfer t, uint32_t a, bool starting) override {
        if (!starting) return;
        Scheduler& s = machine_.scheduler();
        const Tick bus = busTicks();
        auto spend = [&](Tick ticks) { s.runUntil(s.now() + ticks); };
        if (t == Transfer::AddressOnly) {
            spend(Tick(kAddressOnlyClocks) * bus);
            return;
        }
        const bool write = t == Transfer::SingleWrite || t == Transfer::BurstWrite;
        const unsigned later = t == Transfer::BurstRead || t == Transfer::BurstWrite ? kLaterBeats : 0;
        const bool dram = a < Platinum::kDramSpace, vram = (a & 0xFF000000u) == Platinum::kVramBase;
        PlatinumCache& cache = platinum_.cache();
        // the cache answers a hit; memory takes every write, posted
        if (!write && cache.read(a, later != 0)) {
            spend(Tick(later ? PlatinumCache::kHitFirst + later * PlatinumCache::kHitBeat : PlatinumCache::kHitSingle) * bus);
            return;
        }
        if (write) cache.write(a, later != 0);
        if (dram || vram) {
            if (dram) refreshUntil(s.now(), bus);
            OpenRow& open = dram ? dramRow_ : vramRow_;
            const uint32_t row = dram ? platinum_.dramRow(a) : a / kVramRowBytes;
            const bool hit = (dram ? platinum_.dramPageMode() : platinum_.vramPageMode()) && open.row == row;
            const Platinum::Clocks c = dram ? platinum_.dramClocks(write, hit) : platinum_.vramClocks(write, hit);
            // a miss waits out the last row's precharge
            const Tick ready = open.done + Tick(c.precharge) * bus;
            if (!hit && s.now() < ready) s.runUntil(ready);
            spend(Tick(c.first + later * c.beat) * bus);
            open = {row, s.now()};
            return;
        }
        if (a >= kRomBase) {
            const Platinum::Clocks c = platinum_.romClocks();
            spend(Tick(c.first + later * c.beat) * bus);
        } else if ((a & 0xFFFF0000u) == Platinum::kRegisterBase) {
            spend(Tick(kRegisterClocks) * bus);
        } else {
            spend(pciTicks(write ? kPciWriteClocks : kPciReadClocks));
        }
    }
    // the split-buffer vram's row: 512 columns of 64 bits
    static constexpr uint32_t kVramRowBytes = 4096;
    struct OpenRow {
        uint32_t row = ~0u;
        Tick done = 0;
    };
    OpenRow dramRow_, vramRow_;
    Tick nextRefresh_ = 0;
    void refreshUntil(Tick now, Tick bus) {
        const Tick period = Tick(platinum_.refreshPeriodClocks()) * bus;
        if (nextRefresh_ + period < now) nextRefresh_ += (now - nextRefresh_) / period * period;
        while (nextRefresh_ <= now) {
            // a refresh closes the row
            dramRow_ = {~0u, std::max(nextRefresh_, dramRow_.done) + Tick(platinum_.refreshClocks()) * bus};
            nextRefresh_ += period;
        }
    }

    // --- the quickdraw accelerator as bus master ---
    bool blit(uint32_t a, unsigned n, uint8_t* data, bool write) {
        if (a & QuickDrawAccelerator::kFrameBuffer) {
            platinum_.frameBufferTransfer(a, n, data, write);
            return true;
        }
        uint8_t* m = platinum_.memoryBytes(a, n);
        if (!m) {
            char what[80];
            std::snprintf(what, sizeof what, "the QuickDraw accelerator's %s $%08X, outside RAM,",
                          write ? "write to" : "read of", unsigned(a));
            stop(what);
            return false;
        }
        // an address-only cycle first: flush sector, or kill (ERS 2.10)
        cpu_.snoop(a, n, write);
        platinum_.cache().invalidate(a);
        if (write) std::copy_n(data, n, m);
        else std::copy_n(m, n, data);
        return true;
    }
    // idle, start, wait, retry and pass (figure 2-12)
    static constexpr unsigned kBlitSnoopClocks = 5;
    uint32_t blitRow_[2] = {~0u, ~0u};
    unsigned blitClocks(uint32_t a, unsigned words, bool write) {
        const bool vram = a & QuickDrawAccelerator::kFrameBuffer;
        const uint32_t row = vram ? a / kVramRowBytes : platinum_.dramRow(a);
        const bool hit = (vram ? platinum_.vramPageMode() : platinum_.dramPageMode()) && blitRow_[vram] == row;
        const Platinum::Clocks c = vram ? platinum_.vramClocks(write, hit) : platinum_.dramClocks(write, hit);
        blitRow_[vram] = row;
        return (vram ? 0 : kBlitSnoopClocks) + (hit ? 0 : c.precharge) + c.first + (words - 1) * c.beat;
    }

    const Model& model_;
    Platinum platinum_;
    PciCards cards_;
    Dacula dacula_{[this](const std::string& what) { stop(what); }};
    // GBR2_CS* leaves grand central and reaches no part (sheet 16)
    EmptyByteSelect noSecondBoardRegister_{"no second board register"};
};

}  // namespace happymac
