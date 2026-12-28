// machine_host_for.hpp - one machine type adapted to MachineHost
// references: none

#pragma once

#include "happymac/devices/video/external_video_controller.hpp"
#include "happymac/devices/video/portable_display.hpp"
#include "happymac/machines/machine_host.hpp"

namespace happymac {

// the adapter, one template per machine
template <class Mac>
class MachineHostFor : public MachineHost {
public:
    MachineHostFor(RomImage rom, size_t ramBytes, Experimental experimental,
                   std::vector<uint8_t> card = {}, unsigned cardSlot = 0x9,
                   size_t videoRamBytes = 0)
        : mac_(make(std::move(rom), ramBytes, experimental, std::move(card),
                    cardSlot, videoRamBytes)) {}

    const MachineProfile& profile() const override { return mac_.profile(); }
    Machine& machine() override { return mac_.machine(); }
    M68000* m68k() override { return &mac_.cpu(); }
    M68000& cpu() { return mac_.cpu(); }
    bool processorHalted() override { return mac_.cpu().state().halted; }
    uint32_t processorPc() override { return mac_.cpu().state().pc; }

    // instructions without machine time passing before runFrame gives up
    static constexpr unsigned long long kStallSteps = 1'000'000;

    // the window's loop, here so the calls in it are not virtual
    unsigned long long runFrame(ProcessorPace& pace, Tick idleTicks, Tick until,
                                AfterStep afterStep, void* context) override {
        M68000& cpu = mac_.cpu();
        Machine& m = mac_.machine();
        Scheduler& scheduler = m.scheduler();
        const unsigned long long startFrame = MachineHostFor::frameCount();
        unsigned long long steps = 0;
        // a million instructions with no machine time is a defect: return to say so
        Tick checked = scheduler.now();
        // an idle loop's passes are counted, not run, at any speed (on a 68040)
        const bool idleSkip = cpu.mc68040();
        unsigned long long idleLookAt = idleSkip ? idle_.nextLookIn() : ~0ull;
        while (MachineHostFor::frameCount() == startFrame && scheduler.now() < until) {
            if (steps != 0 && steps % kStallSteps == 0) {
                if (scheduler.now() == checked) break;
                checked = scheduler.now();
            }
            unsigned cycles = 0;
            if (pace.multiplier() == 1) {
                // back to back up to the next stall check or idle look: a
                // burst returns after any event or i/o, which alone change
                // the frame, the supply or anything else looked at here
                unsigned long long most = kStallSteps - steps % kStallSteps;
                if (idleLookAt > steps && idleLookAt - steps < most) most = idleLookAt - steps;
                const M68000::Burst b = cpu.runBurst(most, pace.ticksPerCycle(), until);
                cycles = b.lastCycles;
                steps += b.steps;
            } else {
                cycles = cpu.step();
                scheduler.runUntil(scheduler.now() +
                                   pace.charge(cycles, scheduler.now(), m.lastIoAccess()));
                ++steps;
            }
            if (cpu.state().halted) break;
            if (afterStep(context, MachineHostFor::supplyOn())) break;
            if (steps >= idleLookAt) {
                if (idle_.look(cpu, m, pace)) {
                    const uint64_t n = idle_.room(scheduler, pace, until, ~0ull);
                    idle_.repeat(cpu, scheduler, pace, n);
                    steps += n * idle_.passInstructions();
                }
                idleLookAt = steps + idle_.nextLookIn();
            }
            if (cycles == 0 && (cpu.stopped() || cpu.heldInReset()))
                scheduler.runUntil(scheduler.now() + idleTicks);
        }
        if (idleSkip) idle_.lookIn(idleLookAt > steps ? idleLookAt - steps : 0);
        return steps;
    }
    Ram& ram() override { return mac_.ram(); }
    // only a machine that has one answers
    ClassicVideo* video() override {
        if constexpr (requires { mac_.video(); })
            return &mac_.video();
        else
            return nullptr;
    }
    unsigned adbCommands() override {
        if constexpr (requires { mac_.adb(); }) return mac_.adb().commands();
        else if constexpr (requires { mac_.adbWire(); }) return unsigned(mac_.adbWire().commands());
        return 0;
    }

    unsigned adbLastCommand() override {
        if constexpr (requires { mac_.adb(); }) return mac_.adb().lastCommand();
        else if constexpr (requires { mac_.adbWire(); }) return mac_.adbWire().lastCommand();
        return 0x100u;
    }

    std::string adbTrail() override {
        if constexpr (requires { mac_.adb().recentCommands(); mac_.adb().phaseName(); }) {
            auto& a = mac_.adb();
            return a.recentCommands() + "; state " + std::to_string(unsigned(a.state())) +
                   ", " + a.phaseName();
        }
        return {};
    }

    bool mouseTravel(int& x, int& y, unsigned long long& reports) override {
        if constexpr (requires { mac_.adbMouse(); }) {
            x = mac_.adbMouse().pendingX();
            y = mac_.adbMouse().pendingY();
            reports = mac_.adbMouse().reportsSent();
            return true;
        } else {
            return false;
        }
    }

    const unsigned* adbHistogram() override {
        if constexpr (requires { mac_.adb(); })
            return mac_.adb().commandHistogram();
        else if constexpr (requires { mac_.adbWire(); })
            return mac_.adbWire().commandHistogram();
        return nullptr;
    }
    bool cdThroughCodec(CodecCdPath& path) override {
        if constexpr (requires { { mac_.cdThroughCodec() } -> std::same_as<CodecCdPath>; }) {
            path = mac_.cdThroughCodec();
            return true;
        }
        return false;
    }
    const std::vector<Dfac2::Transfer>* iicTransfers() override {
        if constexpr (requires { { mac_.dfac().transfers() } -> std::same_as<const std::vector<Dfac2::Transfer>&>; })
            return &mac_.dfac().transfers();
        return nullptr;
    }

    void powerKey(bool down) override {
        if constexpr (requires { mac_.powerKey(down); }) mac_.powerKey(down);
    }
    bool supplyOn() override {
        if constexpr (requires { mac_.supplyOn(); }) return mac_.supplyOn();
        return true;
    }
    bool hasPowerKey() override { return requires { mac_.powerKey(true); }; }
    std::vector<std::string> frontPanelButtons() override {
        std::vector<std::string> names;
        if constexpr (requires { Mac::kFrontPanelButtons; })
            for (const char* name : Mac::kFrontPanelButtons) names.emplace_back(name);
        if constexpr (requires { mac_.pcCardSockets(); })
            if (mac_.pcCardSockets()) names = {Mac::kButtonNames.begin(), Mac::kButtonNames.end()};
        return names;
    }
    void frontPanelButton(unsigned i, bool down) override {
        if constexpr (requires { mac_.frontPanelButton(i, down); }) mac_.frontPanelButton(i, down);
        if constexpr (requires { mac_.pcCardSockets(); }) mac_.button(i, down);
    }
    bool fitPdsCard(const std::vector<uint8_t>& rom, const std::array<uint8_t, 6>& address) override {
        if constexpr (requires { mac_.fitPdsCard(rom, address); }) return mac_.fitPdsCard(rom, address);
        return false;
    }
    bool fitPanelDeclarationRom(const std::vector<uint8_t>& image) override {
        if constexpr (requires { mac_.fitPanelDeclarationRom(image); }) {
            if (!mac_.profile().panelDeclarationRom) return false;
            mac_.fitPanelDeclarationRom(image);
            return true;
        }
        return false;
    }
    bool fitDock(const std::vector<uint8_t>& rom, bool vramSimm, bool fpu) override {
        if constexpr (requires { mac_.fitDock(rom, vramSimm, fpu); }) {
            if (!mac_.profile().dockOption) return false;
            mac_.fitDock(rom, vramSimm, fpu);
            return true;
        }
        return false;
    }
    void setEthernetAddress(const std::array<uint8_t, 6>& address) override {
        if constexpr (requires { mac_.setStationAddress(address); }) mac_.setStationAddress(address);
    }
    EthernetPort* ethernet() override {
        if constexpr (requires { mac_.ethernetFitted(); }) {
            if (!mac_.ethernetFitted()) return MachineHost::ethernet();
        }
        if constexpr (requires { mac_.sonic(); }) return &mac_.sonic();
        else if constexpr (requires { mac_.mace(); }) return &mac_.mace();
        return MachineHost::ethernet();
    }
    EtherTalkNbCard* slotEthernetCard() override {
        if constexpr (requires { mac_.slotCards(); }) return mac_.slotCards().ethernetCard();
        return nullptr;
    }
    Sonic* pdsSonic() override {
        if constexpr (requires { mac_.pdsCard(); })
            return mac_.pdsCard() ? &mac_.pdsCard()->sonic() : nullptr;
        return nullptr;
    }
    bool asleep() override {
        if constexpr (requires { mac_.asleep(); }) return mac_.asleep();
        return false;
    }
    Via* secondVia() override {
        if constexpr (requires { mac_.via2(); }) return &mac_.via2();
        return nullptr;
    }
    Scc* serialController() override {
        // a docked duo's ports are the dock's (DN ch. 14)
        if constexpr (requires { mac_.docked(); mac_.dock().scc(); })
            if (mac_.docked()) return &mac_.dock().scc();
        if constexpr (requires { { mac_.scc() } -> std::same_as<Scc&>; }) return &mac_.scc();
        return nullptr;
    }

    double codecSampleRate() override {
        if constexpr (requires { mac_.codec().sampleRate(); }) return mac_.codec().sampleRate();
        else return 0;
    }
    void onCodecSample(std::function<void(int16_t, int16_t)> sink) override {
        if constexpr (requires { mac_.codec().onSample(sink); }) mac_.codec().onSample(std::move(sink));
    }
    AppleSoundChip* soundChip() override {
        if constexpr (requires { mac_.sound(); }) {
            if constexpr (std::is_same_v<decltype(mac_.sound()),
                                         AppleSoundChip&>)
                return &mac_.sound();
        }
        return nullptr;
    }

    ClassicSound* sound() override {
        // a sound() of another type is not this sound
        if constexpr (requires { mac_.sound(); }) {
            if constexpr (std::is_same_v<decltype(mac_.sound()),
                                         ClassicSound&>)
                return &mac_.sound();
            else
                return nullptr;
        } else {
            return nullptr;
        }
    }

    // pixels from wherever this machine keeps them
    DisplayFrame display() override {
        if (const long card = displayCardIndex(); card >= 0) return slotCardDisplay(size_t(card));
        if constexpr (requires { mac_.docked(); mac_.externalVideo(); }) {
            // a docked duo shows only the dock's monitor
            if (mac_.docked()) {
                const ExternalVideoController& v = mac_.externalVideo();
                if (v.frameWidth() == 0) return DisplayFrame{};
                return DisplayFrame{reinterpret_cast<const uint8_t*>(v.frame()), v.frameWidth(),
                                    v.frameHeight(), v.frameWidth() * 4u, 32u, nullptr};
            }
        }
        if constexpr (requires { mac_.civic(); }) {
            // the av boards' civic, resolved to 32-bit words
            if (mac_.screenPixels() == nullptr) return DisplayFrame{};
            return DisplayFrame{mac_.screenPixels(), mac_.screenWidth(), mac_.screenHeight(),
                                mac_.rowBytes(), 32u, nullptr};
        } else if constexpr (requires { mac_.dafb(); } || requires { mac_.valkyrie(); }) {
            // the quadra's dafb or the 630's valkyrie
            if (mac_.screenPixels() == nullptr) return DisplayFrame{};
            return DisplayFrame{mac_.screenPixels(), mac_.screenWidth(),
                                mac_.screenHeight(), mac_.rowBytes(),
                                mac_.bitsPerPixel(), mac_.paletteForDepth()};
        } else if constexpr (requires { mac_.panelBitsPerPixel(); mac_.panelPalette(); }) {
            // a backlit panel: its colours follow the lamp
            DisplayFrame frame{mac_.panelPixels(), mac_.panelWidth(),
                               mac_.panelHeight(), mac_.panelBytesPerLine(),
                               mac_.panelBitsPerPixel()};
            frame.palette = mac_.panelPalette();
            return frame;
        } else if constexpr (requires { mac_.lcd(); }) {
            return DisplayFrame{mac_.lcd().frame(), PortableDisplay::kWidth,
                                PortableDisplay::kHeight,
                                PortableDisplay::kBytesPerLine, 1};
        } else if constexpr (requires { mac_.video(); }) {
            return DisplayFrame{mac_.video().frame(),
                                ClassicVideo::kVisiblePixelsPerLine,
                                ClassicVideo::kVisibleLines,
                                ClassicVideo::kBytesPerLine, 1};
        } else if constexpr (requires { mac_.v8(); } || requires { mac_.vasp(); } ||
                           requires { mac_.sonora(); }) {
            // the V8 or sonora from vram; nothing while blanked
            if (mac_.screenPixels() == nullptr) return DisplayFrame{};
            if (mac_.bitsPerPixel() > 8)
                return DisplayFrame{
                    reinterpret_cast<const uint8_t*>(mac_.directFrame()),
                    mac_.screenWidth(), mac_.screenHeight(),
                    mac_.screenWidth() * 4u, 32u, nullptr};
            return DisplayFrame{mac_.screenPixels(), mac_.screenWidth(),
                                mac_.screenHeight(), mac_.rowBytes(),
                                mac_.bitsPerPixel(), mac_.paletteForDepth()};
        } else if constexpr (requires { mac_.rbv(); }) {
            // the iici's rbv from bank A
            if (mac_.screenPixels() == nullptr) return DisplayFrame{};
            return DisplayFrame{mac_.screenPixels(), mac_.screenWidth(),
                                mac_.screenHeight(), mac_.rowBytes(),
                                mac_.bitsPerPixel(), mac_.paletteForDepth()};
        } else if constexpr (requires { mac_.card(); }) {
            auto* card = dynamic_cast<TobyFrameBuffer*>(mac_.card());
            if (card == nullptr) return DisplayFrame{};
            const unsigned depth = card->bitsPerPixel();
            const unsigned stride = card->rowBytes();
            const unsigned base = card->baseByteOffset();
            if (depth == 0 || stride == 0) return DisplayFrame{};
            // the frame must be inside the card's memory (TFB specification)
            const size_t needed = size_t(base) +
                                  size_t(stride) * TobyFrameBuffer::kVisibleLines;
            if (needed > TobyFrameBuffer::kFrameBufferBytes)
                return DisplayFrame{};
            return DisplayFrame{card->frameBuffer() + base,
                                TobyFrameBuffer::kVisiblePixels,
                                TobyFrameBuffer::kVisibleLines, stride, depth,
                                card->paletteForDepth()};
        } else {
            return DisplayFrame{};
        }
    }

    unsigned long long frameCount() override {
        if (const long card = displayCardIndex(); card >= 0) return slotCardFrameCount(size_t(card));
        if constexpr (requires { mac_.docked(); mac_.externalVideo(); }) {
            if (mac_.docked()) return mac_.externalVideo().frameCount();  // as display()
        }
        if constexpr (requires { mac_.civic(); })
            return mac_.civic().frameCount();
        else if constexpr (requires { mac_.dafb(); })
            return mac_.dafb().verticalInterrupts();
        else if constexpr (requires { mac_.valkyrie(); })
            return mac_.valkyrie().verticalInterrupts();
        else if constexpr (requires { mac_.panelFrames(); })
            return mac_.panelFrames();
        else if constexpr (requires { mac_.lcd(); })
            return mac_.lcd().frameCount();
        else if constexpr (requires { mac_.video(); })
            return mac_.video().frameCount();
        else if constexpr (requires { mac_.rbv(); })
            return mac_.frameCount();
        else if constexpr (requires { mac_.v8(); } || requires { mac_.vasp(); } ||
                           requires { mac_.sonora(); })
            return mac_.frameCount();
        else if constexpr (requires { mac_.card(); }) {
            auto* card = dynamic_cast<TobyFrameBuffer*>(mac_.card());
            return card == nullptr ? 0 : card->frameCount();
        } else {
            return 0;
        }
    }

    std::vector<unsigned> fitSlotCards(const std::vector<NuBusFit>& fits) override {
        if constexpr (requires { mac_.fitSlotCards(fits); }) {
            mac_.fitSlotCards(fits);
            return mac_.slotCards().refused();
        } else {
            return MachineHost::fitSlotCards(fits);
        }
    }
    size_t slotCardCount() override {
        if constexpr (requires { mac_.docked(); }) {
            if (mac_.docked()) return 0;  // the dock's monitor is display()
        }
        if constexpr (requires { mac_.slotCards(); })
            return mac_.slotCards().screens();
        else if constexpr (requires { mac_.videoCardFitted(); })
            return mac_.videoCardFitted() && mac_.externalVideo().monitorConnected() ? 1 : 0;
        else if constexpr (requires { mac_.externalVideo(); })
            return mac_.externalVideo().monitorConnected() ? 1 : 0;
        return 0;
    }
    HappyMacDisplayCard* slotDisplayCard(size_t i) override {
        if constexpr (requires { mac_.slotCards(); })
            return i < mac_.slotCards().screens() ? mac_.slotCards().displayCard(i) : nullptr;
        return nullptr;
    }
    bool slotCardIsDisplayCard(size_t i) override {
        if constexpr (requires { mac_.slotCards(); })
            return i < mac_.slotCards().screens() && mac_.slotCards().displayCard(i) != nullptr;
        return false;
    }
    unsigned slotCardSlot(size_t i) override {
        if constexpr (requires { mac_.slotCards(); })
            return i < mac_.slotCards().screens() ? mac_.slotCards().screenSlot(i) : 0;
        else if constexpr (requires { mac_.externalVideo(); })
            return i == 0 ? ExternalVideoController::kSlot : 0;
        return 0;
    }
    DisplayFrame slotCardDisplay(size_t i) override {
        if constexpr (requires { mac_.slotCards(); }) {
            if (i >= mac_.slotCards().screens()) return DisplayFrame{};
            if (HappyMacDisplayCard* d = mac_.slotCards().displayCard(i))
                return DisplayFrame{reinterpret_cast<const uint8_t*>(d->resolvedFrame()),
                                    d->width(), d->height(), d->width() * 4u, 32u, nullptr};
            const NuBusCardFrame f = frameOfCard(&mac_.slotCards().card(i));
            return DisplayFrame{f.pixels, f.width, f.height, f.bytesPerLine,
                                f.bitsPerPixel, f.palette};
        } else if constexpr (requires { mac_.externalVideo(); }) {
            // the powerbook 160's slot $E controller resolves its own frame
            const ExternalVideoController& v = mac_.externalVideo();
            if (i != 0 || v.frameWidth() == 0) return DisplayFrame{};
            return DisplayFrame{reinterpret_cast<const uint8_t*>(v.frame()), v.frameWidth(),
                                v.frameHeight(), v.frameWidth() * 4u, 32u, nullptr};
        }
        return DisplayFrame{};
    }
    unsigned long long slotCardFrameCount(size_t i) override {
        if constexpr (requires { mac_.slotCards(); })
            return i < mac_.slotCards().screens() ? mac_.slotCards().screenFrameCount(i) : 0;
        else if constexpr (requires { mac_.externalVideo(); })
            return i == 0 ? mac_.externalVideo().frameCount() : 0;
        return 0;
    }

    bool hasBatteryController() override {
        return requires { mac_.restoreBattery(0u, nullptr); };
    }
    void connectMonitor(const Monitor& m) override {
        if constexpr (requires { mac_.connectMonitor(m); }) mac_.connectMonitor(m);
    }
    void setBrightnessSlider(uint8_t position) override {
        if constexpr (requires { mac_.setBrightnessSlider(position); })
            mac_.setBrightnessSlider(position);
    }
    void setPowerAdapter(bool connected) override {
        if constexpr (requires { mac_.setChargerConnected(connected); })
            mac_.setChargerConnected(connected);
    }
    std::vector<std::string> expansionBayModules() override {
        if constexpr (requires { mac_.setBayModule(mac_.bayModule()); })
            if (profile().expansionBay) return {"Empty", "Floppy Drive Module", "IDE Module"};
        return {};
    }
    size_t expansionBayModule() override {
        if constexpr (requires { mac_.setBayModule(mac_.bayModule()); })
            return size_t(mac_.bayModule());
        return 0;
    }
    void setExpansionBayModule(size_t i) override {
        if constexpr (requires { mac_.setBayModule(mac_.bayModule()); }) {
            using Module = std::remove_cvref_t<decltype(mac_.bayModule())>;
            if (profile().expansionBay && i < 3) mac_.setBayModule(Module(i));
        }
    }
    bool fitBayIdeDisk(std::vector<uint8_t> blocks) override {
        if constexpr (requires { mac_.bayIdeDisk(); }) {
            if (!profile().expansionBay) return false;
            mac_.fitBayIdeDisk(std::move(blocks));
            return true;
        }
        return false;
    }
    AtaDisk* bayIdeDisk() override {
        if constexpr (requires { mac_.bayIdeDisk(); }) return mac_.bayIdeDisk();
        return nullptr;
    }
    // --- the 190's pc card sockets ---
    unsigned pcCardSockets() override {
        if constexpr (requires { mac_.pcCardSockets(); }) return mac_.pcCardSockets();
        return 0;
    }
    bool insertPcCard(unsigned socket, std::vector<uint8_t> image, PcCardKind kind) override {
        if constexpr (requires { mac_.pcCardSockets(); }) return mac_.insertPcCard(socket, std::move(image), kind);
        return false;
    }
    void removePcCard(unsigned socket) override {
        if constexpr (requires { mac_.pcCardSockets(); }) mac_.removePcCard(socket);
    }
    PcCard* pcCard(unsigned socket) override {
        if constexpr (requires { mac_.pcCardSockets(); }) return mac_.pcCard(socket);
        return nullptr;
    }
    std::string pcCardReport(unsigned socket) override {
        if constexpr (requires { mac_.pcCardSockets(); })
            if (auto* card = mac_.pcCard(socket)) return card->describe() + (mac_.pcCardIn(socket) ? "" : ", ejected");
        return {};
    }
    void onPcCardEjected(std::function<void(unsigned)> f) override {
        if constexpr (requires { mac_.pcCardSockets(); }) mac_.onPcCardEjected(std::move(f));
    }
    void setBatteryPack(bool fitted, double charge) override {
        if constexpr (requires { mac_.setBatteryFitted(fitted); }) {
            mac_.setBatteryFitted(fitted);
            if (charge >= 0) mac_.setBatteryCharge(charge);
        }
    }
    std::string batteryReport() override {
        if constexpr (requires { mac_.battery150().voltageCounts(); }) {
            if (mac_.hasNiCadPack()) {
                // the 150's pack and its power manager's view of it
                auto& b = mac_.battery150();
                auto& p = mac_.powerManager();
                char text[200];
                std::snprintf(text, sizeof text,
                              "battery %s, charge %.1f%%, %u counts, %.1f C, %.3f A in; "
                              "PMGR C7 %02X, CB %02X, state %02X, error %02X, timer %02X",
                              b.fitted() ? "fitted" : "out", b.charge() * 100.0, b.voltageCounts(),
                              b.celsius(), b.chargeAmps(), p.peek(0x00C7), p.peek(0x00CB),
                              p.peek(0x0100), p.peek(0x0106), p.peek(0x0102));
                return text;
            }
        }
        if constexpr (requires { mac_.battery().voltageCounts(); }) {
            auto& b = mac_.battery();
            char text[160];
            std::snprintf(text, sizeof text,
                          "battery %s, charge %.1f%%, %u counts, %.1f C, ID %02X%02X%02X%02X%02X%02X%02X%02X",
                          b.fitted() ? "fitted" : "out", b.charge() * 100.0, b.voltageCounts(),
                          b.celsius(), b.rom()[0], b.rom()[1], b.rom()[2], b.rom()[3], b.rom()[4],
                          b.rom()[5], b.rom()[6], b.rom()[7]);
            std::string out = text;
            if constexpr (requires { mac_.powerManager().peek(0); }) {
                // the power manager image's own view of the pack
                auto& p = mac_.powerManager();
                std::snprintf(text, sizeof text,
                              "; PMGR type %02X, C7 %02X, CB %02X, state %02X, error %02X",
                              p.peek(0x0107), p.peek(0x00C7), p.peek(0x00CB), p.peek(0x0100),
                              p.peek(0x0106));
                out += text;
            }
            return out;
        }
        return {};
    }
    void connectScsiDiskAdapter(bool connected) override {
        if constexpr (requires { mac_.connectScsiDiskAdapter(connected); })
            mac_.connectScsiDiskAdapter(connected);
    }
    void fitPagedMmu(bool fitted) override {
        if constexpr (requires { mac_.fitPagedMmu(true); }) mac_.fitPagedMmu(fitted);
    }
    void plugHeadphones(bool plugged) override {
        if constexpr (requires { mac_.plugHeadphones(true); }) mac_.plugHeadphones(plugged);
    }
    void fitParityOption(bool fitted) override {
        if constexpr (requires { mac_.fitParityOption(true); }) mac_.fitParityOption(fitted);
    }
    Egret* egretChip() override {
        if constexpr (requires { mac_.egret(); }) return &mac_.egret();
        return nullptr;
    }
    void setMicrocontrollerRunAhead(bool on) override {
        if constexpr (requires { mac_.setMicrocontrollerRunAhead(true); }) mac_.setMicrocontrollerRunAhead(on);
    }
    void fitFpuCard(bool fitted) override {
        if constexpr (requires { mac_.fitFpuCard(true); }) mac_.fitFpuCard(fitted);
    }
    void fitMc68Lc040(bool lc040) override {
        if constexpr (requires { mac_.fitMc68Lc040(true); }) mac_.fitMc68Lc040(lc040);
    }
    void fitEthernet(bool fitted) override {
        if constexpr (requires { mac_.fitEthernet(true); }) mac_.fitEthernet(fitted);
    }
    void fitVideoCard(bool fitted) override {
        if constexpr (requires { mac_.fitVideoCard(true); }) mac_.fitVideoCard(fitted);
    }
    uint8_t batteryParameterRam(unsigned i) override {
        if constexpr (requires { mac_.egret(); })
            return mac_.egret().parameterRam(i);
        else if constexpr (requires { mac_.batteryParameterRam(i); })
            return mac_.batteryParameterRam(i);
        return 0;
    }
    void restoreBattery(uint32_t seconds, const uint8_t* pram) override {
        if constexpr (requires { mac_.restoreBattery(seconds, pram); })
            mac_.restoreBattery(seconds, pram);
    }
    uint32_t batterySeconds() override {
        if constexpr (requires { mac_.batterySeconds(); }) return mac_.batterySeconds();
        return 0;
    }
    RealTimeClock* clockChip() override {
        if constexpr (requires { mac_.clockChip(); })
            return &mac_.clockChip();
        else
            return nullptr;
    }
    ScsiBus* scsiBus() override { return mac_.scsiBusOrNull(); }
    ScsiBus* scsiBusExternal() override {
        if constexpr (requires { mac_.scsiBusExternal(); }) {
            if (mac_.profile().hasExternalScsiBus) return &mac_.scsiBusExternal();
        }
        return nullptr;
    }
    void scsiDiskAttached(ScsiDisk& disk) override {
        if constexpr (requires { mac_.scsiDiskAttached(disk); }) mac_.scsiDiskAttached(disk);
    }
    const ScsiDisk* internalDisk() const override {
        if constexpr (requires { mac_.internalDisk(); }) return mac_.internalDisk();
        return nullptr;
    }
    bool fitIdeDisk(std::vector<uint8_t> blocks) override {
        if constexpr (requires { mac_.ideDisk(); }) {
            if (!mac_.profile().internalIdeDrive) return false;
            mac_.fitIdeDisk(std::move(blocks));
            return true;
        }
        return false;
    }
    AtaDisk* ideDisk() override {
        if constexpr (requires { mac_.ideDisk(); }) return mac_.ideDisk();
        return nullptr;
    }
    FloppyDrive& internalDrive() override { return mac_.internalDrive(); }
    FloppyDrive* extraFloppyDrive(unsigned i) override {
        if constexpr (requires { mac_.extraFloppyDrive(0u); }) return mac_.extraFloppyDrive(i);
        else return nullptr;
    }
    FloppyDrive& floppyDrive() override {
        if constexpr (requires { mac_.externalDrive(); }) {
            if (mac_.profile().internalFloppyDrives == 0) return mac_.externalDrive();
        }
        return mac_.internalDrive();
    }
    void powerOn() override { mac_.powerOn(); }
    Hertz cpuClock() const override {
        // a board's own clock, where it has one
        if constexpr (requires { mac_.cpuClock(); }) return mac_.cpuClock();
        else return Mac::kCpuClock;
    }

    // the machines name these operations themselves
    void key(uint8_t transitionCode, bool down) override {
        mac_.key(transitionCode, down);
    }
    void moveMouse(int dx, int dy) override { mac_.moveMouse(dx, dy); }
    void setMouseButton(bool down) override { mac_.setMouseButton(down); }

    // the machine itself
    Mac& get() { return mac_; }

private:
    // switches and cards only for machines that take them
    static Mac make(RomImage rom, size_t ramBytes, Experimental experimental,
                    std::vector<uint8_t> card, unsigned cardSlot,
                    size_t videoRamBytes) {
        // a machine with vram simms is given what is fitted
        if constexpr (requires { Mac::kVramSizes; Mac(std::move(rom), ramBytes, size_t(0), std::move(card)); })
            return Mac(std::move(rom), ramBytes,
                       videoRamBytes ? videoRamBytes : size_t(Mac::kVramBytes), std::move(card));
        else if constexpr (requires { Mac::kVramSizes; })
            return Mac(std::move(rom), ramBytes,
                       videoRamBytes ? videoRamBytes : size_t(Mac::kVramBytes));
        else if constexpr (requires { Mac(std::move(rom), ramBytes,
                                     std::move(card), cardSlot); })
            return Mac(std::move(rom), ramBytes, std::move(card), cardSlot);
        else if constexpr (requires { Mac(std::move(rom), ramBytes,
                                          experimental); })
            return Mac(std::move(rom), ramBytes, experimental);
        else
            return Mac(std::move(rom), ramBytes);
    }

public:

private:
    Mac mac_;
    IdlePasses idle_;
};

}  // namespace happymac
