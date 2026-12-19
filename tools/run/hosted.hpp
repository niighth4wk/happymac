// hosted.hpp - the runner for every machine, through MachineHost
// references: Inside Macintosh Vol III, IV (low memory, the trap list); Inside Macintosh: Files

#pragma once

// runs any machine through MachineHost, as the window does
// media, memory, screenshots, scripts; low memory read through the mmu
// included by main.cpp after Options, Step and readScript

#include "happymac/devices/expansion/lc_ethernet_card.hpp"
#include "happymac/devices/network/host_router.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

#include "arena.hpp"
#include "cdrom_attach.hpp"
#include "happymac/devices/sound/cd_bay_audio.hpp"
#include "happymac/media/disk_image.hpp"
#include "happymac/devices/scsi/scsi_cable.hpp"
#include "happymac/cpu/m68k/idle_passes.hpp"
#include "happymac/machines/machine_host.hpp"
#include "happymac/machines/experimental.hpp"
#include "happymac/machines/processor_pace.hpp"

namespace happymac {

// any depth as a 24-bit bmp, through the palette
inline bool writeFrameBitmap(const std::string& path, const DisplayFrame& f) {
    if (!f.valid()) return false;
    std::FILE* out = std::fopen(path.c_str(), "wb");
    if (!out) return false;
    const unsigned w = f.width, h = f.height;
    const unsigned row = (w * 3u + 3u) & ~3u;
    const uint32_t size = 54u + row * h;
    auto le16 = [&](unsigned v) { std::fputc(int(v & 255), out); std::fputc(int(v >> 8 & 255), out); };
    auto le32 = [&](uint32_t v) { le16(v & 0xFFFFu); le16(v >> 16); };
    std::fputc('B', out); std::fputc('M', out);
    le32(size); le32(0); le32(54);
    le32(40); le32(w); le32(h); le16(1); le16(24); le32(0); le32(row * h);
    le32(2835); le32(2835); le32(0); le32(0);
    std::vector<uint8_t> line(row, 0);
    for (unsigned yy = 0; yy < h; ++yy) {
        const unsigned y = h - 1u - yy;  // bmp rows run bottom up
        const uint8_t* src = f.pixels + size_t(y) * f.bytesPerLine;
        for (unsigned x = 0; x < w; ++x) {
            uint8_t r, g, b;
            if (f.bitsPerPixel == 32) {
                uint32_t v;
                std::memcpy(&v, src + size_t(x) * 4u, 4);
                r = uint8_t(v >> 16); g = uint8_t(v >> 8); b = uint8_t(v);
            } else {
                const unsigned depth = f.bitsPerPixel, perByte = 8u / depth;
                const unsigned shift = (perByte - 1u - x % perByte) * depth;
                const unsigned index = (src[x / perByte] >> shift) & ((1u << depth) - 1u);
                if (f.palette) {
                    r = f.palette[index * 3u]; g = f.palette[index * 3u + 1u]; b = f.palette[index * 3u + 2u];
                } else {
                    r = g = b = index ? 0 : 255;  // a compact macintosh: 1 is black
                }
            }
            line[x * 3u] = b; line[x * 3u + 1u] = g; line[x * 3u + 2u] = r;
        }
        std::fwrite(line.data(), 1, row, out);
    }
    std::fclose(out);
    return true;
}

inline int runHosted(const Options& o, RomImage rom, const MachineProfile& profile) {
    std::printf("MACHINE %s (%s), run through the window's interface\n", profile.name,
                profile.processor);
    if (experimentalMachine(profile.kind))
        std::printf("EXPERIMENTAL %s is not the real machine (experimental.hpp)\n", profile.name);
    std::vector<uint8_t> card;
    if (!o.card.empty()) {
        if (std::FILE* f = std::fopen(o.card.c_str(), "rb")) {
            uint8_t buffer[65536];
            size_t got;
            while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0)
                card.insert(card.end(), buffer, buffer + got);
            std::fclose(f);
        } else {
            std::printf("could not read %s\n", o.card.c_str());
            return 1;
        }
    }
    const size_t ram = o.ram && profile.supportsRamSize(o.ram) ? o.ram : profile.defaultRam;
    const size_t vram = o.vramKb * 1024u;
    std::unique_ptr<MachineHost> mac =
        createMachine(profile.kind, std::move(rom), ram, Experimental{}, std::move(card), 0x9, vram);
    if (!mac) {
        std::printf("no implementation of %s\n", profile.name);
        return 1;
    }
    if (!o.nubusCards.empty() || !o.displayCards.empty()) {
        std::vector<NuBusFit> fits;
        for (const auto& d : o.displayCards) {
            NuBusFit fit;
            fit.slot = d.slot;
            fit.displayWidth = d.width;
            fit.displayHeight = d.height;
            fits.push_back(std::move(fit));
            std::printf("NUBUS HappyMac Display Card (experimental) in slot $%X, %ux%u\n",
                        d.slot, d.width, d.height);
        }
        for (const auto& [slot, path] : o.nubusCards) {
            NuBusFit fit;
            fit.slot = slot;
            std::FILE* f = std::fopen(path.c_str(), "rb");
            if (!f) { std::printf("could not read %s\n", path.c_str()); return 1; }
            uint8_t buffer[65536];
            size_t got;
            while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0)
                fit.declarationRom.insert(fit.declarationRom.end(), buffer, buffer + got);
            std::fclose(f);
            fits.push_back(std::move(fit));
        }
        const std::vector<unsigned> refused = mac->fitSlotCards(fits);
        for (unsigned slot : refused)
            std::printf("NUBUS slot $%X: a %s cannot take a card there\n", slot, profile.name);
        if (!refused.empty()) return 1;
        for (size_t i = 0; i < mac->slotCardCount(); ++i)
            std::printf("NUBUS card in slot $%X\n", mac->slotCardSlot(i));
        if (EtherTalkNbCard* card = mac->slotEthernetCard()) {
            if (o.ethernetAddressGiven && !profile.builtInEthernet)
                card->setStationAddress(o.ethernetAddress);
            const auto e = card->stationAddress();
            std::printf("NUBUS EtherTalk NB card in slot $%X, station address "
                        "%02X:%02X:%02X:%02X:%02X:%02X\n",
                        card->slot(), e[0], e[1], e[2], e[3], e[4], e[5]);
        }
    }
    if (!o.pdsCard.empty()) {
        std::vector<uint8_t> image;
        std::FILE* f = std::fopen(o.pdsCard.c_str(), "rb");
        if (!f) { std::printf("could not read %s\n", o.pdsCard.c_str()); return 1; }
        uint8_t buffer[65536];
        size_t got;
        while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0)
            image.insert(image.end(), buffer, buffer + got);
        std::fclose(f);
        // beside the board's own port the card has an address of its own: the last bit flipped
        std::array<uint8_t, 6> cardAddress = o.ethernetAddress;
        if (profile.builtInEthernet || o.commSlotEthernet) cardAddress[5] ^= 0x01;
        if (!profile.pdsCardOption || !mac->fitPdsCard(image, cardAddress)) {
            std::printf("PDS: a %s has no processor-direct slot the emulator can fit a card in\n",
                        profile.name);
            return 1;
        }
        const auto& e = cardAddress;
        const bool twistedPair = LcEthernetCard::boardId(image) == LcEthernetCard::kTwistedPairBoard;
        std::printf("PDS %s, station address %02X:%02X:%02X:%02X:%02X:%02X\n",
                    twistedPair ? "Apple Ethernet LC Twisted-Pair Card" : "Apple Macintosh LC Ethernet Card",
                    e[0], e[1], e[2], e[3], e[4], e[5]);
    }
    if (o.headphones) {
        if (!hasHeadphoneJack(profile.kind)) {
            std::printf("--headphones: a %s is not modelled with a sound out jack plug\n",
                        profile.name);
            return 1;
        }
        mac->plugHeadphones(true);
        std::printf("Headphones plugged into the sound out jack\n");
    }
    if (o.pmmu) {
        if (!profile.pagedMmuOption) {
            std::printf("--pmmu: a %s has no PMMU socket\n", profile.name);
            return 1;
        }
        mac->fitPagedMmu(true);
        std::printf("PMMU MC68851 fitted in place of the AMU\n");
    }
    if (o.parity) {
        if (!profile.parityOption) {
            std::printf("--parity: a %s has no parity option\n", profile.name);
            return 1;
        }
        mac->fitParityOption(true);
        std::printf("PARITY generator/checker and 9-bit SIMMs fitted\n");
    }
    if (o.fpu) {
        if (!profile.fpuCardOption) {
            std::printf("--fpu: a %s has no FPU socket or card the emulator can fit\n", profile.name);
            return 1;
        }
        mac->fitFpuCard(true);
        std::printf(std::string(profile.processor) == "MC68LC040"
                        ? "FPU MC68040 fitted in place of the MC68LC040\n"
                        : "FPU MC68882 fitted\n");
    }
    if (o.lc040) {
        if (!profile.lc040Option) {
            std::printf("--lc040: a %s does not take an MC68LC040 in place of its processor\n", profile.name);
            return 1;
        }
        mac->fitMc68Lc040(true);
        std::printf("CPU MC68LC040 fitted in place of the MC68040 (no FPU)\n");
    }
    if (o.commSlotEthernet) {
        if (!profile.commSlotEthernet) {
            std::printf("--comm-slot-ethernet: a %s has no communication slot for it\n", profile.name);
            return 1;
        }
        mac->fitEthernet(true);
        std::printf("ETHERNET card in the communication slot\n");
    }
    if (o.noEthernet) {
        if (!profile.optionalEthernet) {
            std::printf("--no-ethernet: a %s is not built without its Ethernet\n", profile.name);
            return 1;
        }
        mac->fitEthernet(false);
        std::printf("ETHERNET not fitted\n");
    }
    if (o.videoCard) {
        if (!profile.videoCardOption) {
            std::printf("--video-card: a %s takes no optional video card\n", profile.name);
            return 1;
        }
        mac->fitVideoCard(true);
        std::printf("VIDEO CARD fitted\n");
    }
    if (!o.panelRom.empty()) {
        std::vector<uint8_t> image;
        std::FILE* f = std::fopen(o.panelRom.c_str(), "rb");
        if (!f) { std::printf("could not read %s\n", o.panelRom.c_str()); return 1; }
        uint8_t buffer[65536];
        size_t got;
        while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0)
            image.insert(image.end(), buffer, buffer + got);
        std::fclose(f);
        if (!mac->fitPanelDeclarationRom(image)) {
            std::printf("PANEL: a %s has no colour panel declaration ROM\n", profile.name);
            return 1;
        }
        std::printf("PANEL declaration ROM, %zu bytes\n", image.size());
    }
    if (!o.dock.empty()) {
        std::vector<uint8_t> image;
        std::FILE* f = std::fopen(o.dock.c_str(), "rb");
        if (!f) { std::printf("could not read %s\n", o.dock.c_str()); return 1; }
        uint8_t buffer[65536];
        size_t got;
        while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0)
            image.insert(image.end(), buffer, buffer + got);
        std::fclose(f);
        if (!mac->fitDock(image, o.dockVramSimm, o.dockFpu)) {
            std::printf("DOCK: a %s cannot be docked\n", profile.name);
            return 1;
        }
        std::printf("DOCK Duo Dock, declaration ROM %zu bytes%s%s\n", image.size(),
                    o.dockVramSimm ? ", VRAM SIMM" : "", o.dockFpu ? ", 68882" : "");
    }
    if ((profile.builtInEthernet || o.commSlotEthernet) && o.ethernetAddressGiven) {
        mac->setEthernetAddress(o.ethernetAddress);
        const auto& e = o.ethernetAddress;
        std::printf("ETHERNET station address %02X:%02X:%02X:%02X:%02X:%02X\n", e[0], e[1], e[2], e[3], e[4], e[5]);
    }
    std::unique_ptr<LoopbackCable> cable;
    std::vector<std::unique_ptr<LoopbackCable>> moreCables;
    std::unique_ptr<HostRouter> router;
    if (o.cable) {
        EthernetPort* sonic = mac->ethernet();
        if (!sonic) {
            std::printf("--cable: this %s has no Ethernet (fit a card with --pds-card or --nubus-card)\n",
                        profile.name);
            return 1;
        }
        std::string error;
        cable = LoopbackCable::join(o.cable, error);
        if (!cable) { std::printf("--cable: %s\n", error.c_str()); return 1; }
        sonic->attachCable(cable.get());
        std::printf("CABLE %u, station %u\n", cable->number(), cable->station() + 1);
        // a second card's port: its own place on the same cable
        const std::vector<EthernetPort*> ports = mac->ethernetPorts();
        for (size_t i = 1; i < ports.size(); ++i) {
            auto more = LoopbackCable::join(o.cable, error);
            if (!more) { std::printf("--cable: a second port: %s\n", error.c_str()); continue; }
            ports[i]->attachCable(more.get());
            std::printf("CABLE %u, station %u (a second Ethernet port)\n", more->number(), more->station() + 1);
            moreCables.push_back(std::move(more));
        }
        if (!o.hostNetwork.empty()) {
            uint32_t network = 0;
            if (!HostRouter::parseDotted(o.hostNetwork, network)) {
                std::printf("--host-network takes a network such as 10.0.2.0\n");
                return 1;
            }
            bool taken = false;
            router = HostRouter::start(o.cable, network, error, &taken);
            if (router) std::printf("ROUTER on cable %u: %s/24, the router %s\n", o.cable,
                                    HostRouter::dotted(network).c_str(),
                                    HostRouter::dotted(network | HostRouter::kRouterHost).c_str());
            else std::printf("ROUTER not started: %s\n", taken ? "another program routes this cable" : error.c_str());
        }
    } else if (!o.hostNetwork.empty()) {
        std::printf("--host-network needs --cable\n");
        return 1;
    }
    if (o.monitor >= 0) {
        if (unsigned(o.monitor) >= profile.monitorCount) {
            std::printf("a %s drives %u monitor(s); --monitor takes 0-%u\n", profile.name,
                        profile.monitorCount, profile.monitorCount ? profile.monitorCount - 1 : 0);
            return 1;
        }
        mac->connectMonitor(*profile.monitors[o.monitor]);
        std::printf("MONITOR %s\n", profile.monitors[o.monitor]->name);
    }
    // --display-card-screen: the card is the only screen
    if (o.displayCardScreen && !o.displayCards.empty()) {
        mac->connectMonitor(kMonitorNone);
        mac->showSlotCardAsDisplay(o.displayCards.front().slot);
        std::printf("MONITOR none on the built-in video; the display card in slot $%X is the screen\n",
                    o.displayCards.front().slot);
    }

    // media, as the window inserts them
    std::unique_ptr<ScsiDisk> disk;
    // an ide internal drive (powerbook 150) takes --disk
    DiskImage::Format ideFormat = DiskImage::Format::Raw;
    const auto saveIde = [&](const std::string& path, std::string* why) {
        const AtaDisk* ide = mac->ideDisk();
        if (!ide) { if (why) *why = "there is no IDE drive"; return false; }
        return DiskImage::fromBlocks(ide->blocks(), ideFormat).save(path, ideFormat, why);
    };
    DiskImage::Format bayFormat = DiskImage::Format::Raw;
    if (!o.bayDisk.empty()) {
        std::string why;
        auto image = DiskImage::load(o.bayDisk, &why);
        if (!image) { std::printf("could not load %s: %s\n", o.bayDisk.c_str(), why.c_str()); return 1; }
        bayFormat = image->format();
        if (!mac->fitBayIdeDisk(image->take())) {
            std::printf("a %s has no expansion bay IDE module\n", profile.name);
            return 1;
        }
        // the bay module is in from power-on; `bay` swaps it
        mac->setExpansionBayModule(2);
        std::printf("BAY DISK %s in the bay's IDE module from power-on (script: bay out, bay ide)\n", o.bayDisk.c_str());
    }
    if (!o.disk.empty() && profile.internalIdeDrive) {
        if (o.diskExternal) { std::printf("--disk-bus external: a %s's internal drive is IDE\n", profile.name); return 1; }
        std::string why;
        auto image = DiskImage::load(o.disk, &why);
        if (!image) { std::printf("could not attach %s: %s\n", o.disk.c_str(), why.c_str()); return 1; }
        ideFormat = image->format();
        mac->fitIdeDisk(image->take());
        std::printf("DISK %s on the internal IDE drive\n", o.disk.c_str());
    } else if (!o.disk.empty()) {
        if (!mac->scsiBus()) { std::printf("a %s has no SCSI bus\n", profile.name); return 1; }
        if (o.diskExternal && !mac->scsiBusExternal()) {
            std::printf("a %s has no external SCSI bus\n", profile.name);
            return 1;
        }
        std::string why;
        auto loaded = ScsiDisk::load("disk", o.diskId, o.disk, &why);
        if (!loaded) { std::printf("could not attach %s: %s\n", o.disk.c_str(), why.c_str()); return 1; }
        disk = std::make_unique<ScsiDisk>(std::move(*loaded));
        disk->setInstantReady(o.instantDisk);
        (o.diskExternal ? mac->scsiBusExternal() : mac->scsiBus())->attach(disk.get());
        if (!o.diskExternal) mac->scsiDiskAttached(*disk);
        std::printf("DISK %s at SCSI ID %u%s\n", o.disk.c_str(), o.diskId,
                    o.diskExternal ? " on the external bus" : "");
    }
    std::vector<std::unique_ptr<ScsiDisk>> extraDisks;
    for (const auto& extra : o.extraDisks) {
        if (!mac->scsiBus()) { std::printf("a %s has no SCSI bus\n", profile.name); return 1; }
        std::string why;
        auto loaded = ScsiDisk::load("disk", extra.first, extra.second, &why);
        if (!loaded) { std::printf("could not attach %s: %s\n", extra.second.c_str(), why.c_str()); return 1; }
        extraDisks.push_back(std::make_unique<ScsiDisk>(std::move(*loaded)));
        extraDisks.back()->setInstantReady(o.instantDisk);
        mac->scsiBus()->attach(extraDisks.back().get());
        mac->scsiDiskAttached(*extraDisks.back());
        std::printf("DISK %s at SCSI ID %u\n", extra.second.c_str(), extra.first);
    }
    std::vector<std::unique_ptr<ScsiCdRom>> cdroms;
    for (const auto& cd : o.cdroms) {
        if (!mac->scsiBus()) { std::printf("a %s has no SCSI bus\n", profile.name); return 1; }
        if (!attachCdRom(*mac->scsiBus(), cdroms, cd.first, cd.second,
                         o.cdromVendor, o.cdromProduct)) return 1;
        cdroms.back()->attachClock(mac->machine().scheduler(),
                                   mac->machine().clock().masterRate());
    }
    if (!fitFloppyBays(o, profile.kind, profile.name,
                       [&](unsigned i) { return mac->extraFloppyDrive(i); }))
        return 1;
    if (!o.floppy.empty()) {
        if (mac->floppyDrive().twiggy()) {
            auto tw = TwiggyDisk::load("floppy", o.floppy);
            if (!tw) { std::printf("could not insert %s (a Twiggy disk is 871424 bytes)\n", o.floppy.c_str()); return 1; }
            mac->floppyDrive().insert(std::move(*tw), o.floppyReadOnly);
        } else if (auto mfm = MfmDisk::load("floppy", o.floppy))
            mac->floppyDrive().insert(std::move(*mfm), o.floppyReadOnly);
        else if (auto gcr = GcrDisk::load("floppy", o.floppy))
            mac->floppyDrive().insert(std::move(*gcr), o.floppyReadOnly);
        else { std::printf("could not insert %s\n", o.floppy.c_str()); return 1; }
        std::printf("FLOPPY %s%s\n", o.floppy.c_str(), o.floppyReadOnly ? ", locked" : "");
    }

    // parameter ram: the file, then single bytes over it
    std::vector<uint8_t> pram(RealTimeClock::kParameterRamSize + RealTimeClock::kExtendedBytes, 0);
    bool havePram = false;
    if (!o.pram.empty()) {
        if (std::FILE* f = std::fopen(o.pram.c_str(), "rb")) {
            havePram = std::fread(pram.data(), 1, pram.size(), f) > 0;
            std::fclose(f);
        }
    }
    for (const auto& [at, value] : o.pramSet) {
        if (at < pram.size()) pram[at] = value;
        havePram = true;
    }
    const uint32_t seconds = o.rtcSeconds ? uint32_t(o.rtcSeconds)
                                          : RealTimeClock::secondsFromDate(2026, 10, 4, 12, 0, 0);
    if (mac->hasBatteryController()) {
        mac->restoreBattery(seconds, havePram ? pram.data() + RealTimeClock::kParameterRamSize : nullptr);
    } else if (RealTimeClock* rtc = mac->clockChip()) {
        if (havePram) rtc->loadBatteryFile(pram.data(), pram.size());
        rtc->setSeconds(seconds);
    }
    // joined after the disks, so it is let go first
    std::unique_ptr<ScsiCable> scsiCable;
    if (o.scsiCable) {
        ScsiBus* bus = mac->scsiBusExternal() ? mac->scsiBusExternal() : mac->scsiBus();
        if (!bus) { std::printf("--scsi-cable: a %s has no SCSI bus\n", profile.name); return 1; }
        std::string error;
        scsiCable = ScsiCable::join(o.scsiCable, *bus, mac->machine().scheduler(),
                                    mac->machine().clock().masterRate(), error);
        if (!scsiCable) { std::printf("--scsi-cable: %s\n", error.c_str()); return 1; }
        std::printf("SCSI CABLE %u, end %u\n", scsiCable->number(), scsiCable->end() + 1);
    }
    mac->setPowerAdapter(o.powerAdapter);
    bool batteryFitted = !o.noBattery;
    if (o.noBattery || o.batteryCharge >= 0) mac->setBatteryPack(batteryFitted, o.batteryCharge);
    if (o.scsiDiskAdapter) {
        if (!profile.scsiDiskMode) {
            std::printf("a %s has no SCSI disk mode\n", profile.name);
            return 1;
        }
        mac->connectScsiDiskAdapter(true);
    }
    if (o.brightness >= 0) mac->setBrightnessSlider(uint8_t(o.brightness));
    mac->powerOn();
    // a supply that waits for its switch: hold the power key
    bool supplyWasOn = mac->supplyOn();
    bool powerKeyHeld = !supplyWasOn;
    if (powerKeyHeld) mac->powerKey(true);
    const Tick powerKeyUntil = mac->machine().scheduler().now() +
        Tick(double(mac->machine().clock().masterRate()) * MachineHost::kPowerKeyHoldSeconds);

    // --audio: the asc's output, the bay's cd mixed in at 16 bits
    std::vector<uint8_t> speaker;
    std::vector<int16_t> mixedSpeaker;
    std::unique_ptr<CdBayAudio> cdBay;
    CodecCdPath codecPath;
    if (profile.hasCdRom && !cdroms.empty() && mac->soundChip() &&
        (!profile.cdAudioThroughCodec || mac->cdThroughCodec(codecPath))) {
        cdBay = std::make_unique<CdBayAudio>(*cdroms.front(), mac->machine().scheduler(),
                                             mac->machine().clock().masterRate());
        // a board whose codec takes the cd mixes it there
        if (profile.cdAudioThroughCodec)
            cdBay->setGate([&mac] {
                CodecCdPath p;
                mac->cdThroughCodec(p);
                return p;
            });
        if (mac->soundChip()->hasSoundInput())
            mac->soundChip()->setInputSource(
                [&cdBay] { return cdBay->input(AppleSoundChip::kInputSilence); });
    }
    // a codec's two channels mixed, as the internal speaker hears
    // a codec not yet started has no rate, so hook it anyway
    double codecRate = mac->codecSampleRate();
    if (!o.audio.empty() && !mac->soundChip())
        mac->onCodecSample([&mixedSpeaker, &codecRate, &mac](int16_t left, int16_t right) {
            if (const double r = mac->codecSampleRate(); r > 0) codecRate = r;
            mixedSpeaker.push_back(int16_t((int(left) + int(right)) / 2));
        });
    // the bay's mixer reads the time of each sample while its disc sounds
    if (mac->soundChip() && cdBay) CdBayAudio::letChipRest(*mac->soundChip(), *cdroms.front());
    if (!o.audio.empty() && mac->soundChip()) {
        if (cdBay)
            mac->soundChip()->onSpeaker([&mixedSpeaker, &cdBay](uint8_t level) {
                mixedSpeaker.push_back(cdBay->speaker(level));
            });
        else if (o.headphones)
            mac->soundChip()->onOutput([&speaker](uint8_t left, uint8_t right) {
                speaker.push_back(left);
                speaker.push_back(right);
            });
        else
            mac->soundChip()->onSpeaker([&speaker](uint8_t level) { speaker.push_back(level); });
    }

    M68000& cpu = mac->cpu();
    Scheduler& scheduler = mac->machine().scheduler();
    const Tick cpuTick = mac->machine().clock().ticksPerCycle(mac->cpuClock());
    const double rateForPace = double(mac->machine().clock().masterRate());
    ProcessorPace pace(cpuTick, o.processorSpeed,
                       Tick(rateForPace * ProcessorPace::kIoWindowSeconds));
    if (o.processorSpeed > 1)
        std::printf("EXPERIMENTAL faster processor: %ux the machine's own\n", o.processorSpeed);
    const double rate = double(mac->machine().clock().masterRate());

    // memory as the processor sees it, by function code
    unsigned peekFunction = 5;
    // memory only, read without a bus cycle: a look moves no time and no
    // device register (a read can clear one)
    auto inspectPhysical = [&](Address p, unsigned size, uint32_t& v) {
        BusData d = 0;
        if (!mac->machine().inspect(p, size, d)) return false;
        v = uint32_t(d);
        return true;
    };
    const std::function<bool(Address, uint32_t&)> tableRead = [&](Address a, uint32_t& v) {
        return inspectPhysical(a, 4, v);
    };
    auto physicalOf = [&](Address logical, Address& physical) {
        physical = logical;
        if (const Mc68040Mmu* mmu = cpu.mmu040())
            // `peeku`: user data, so the 68040 walks the urp
            return mmu->peek(logical, (peekFunction & 4u) != 0u, Mc68040Mmu::Unit::Data,
                             [&](Address a) { uint32_t v = 0; inspectPhysical(a, 4, v); return v; },
                             physical);
        // a look that loads no atc entry and sets no used bit
        if (Mc68030Mmu* mmu = cpu.mmu()) return mmu->peek(logical, peekFunction, tableRead, physical);
        if (Mc68851* pmmu = cpu.pagedMmu()) return pmmu->peek(logical, peekFunction, tableRead, physical);
        return true;
    };
    // a copyback data cache line answers before memory does
    // false: unmapped, or not memory
    auto peekByteOk = [&](Address logical, unsigned& out) -> bool {
        Address p;
        out = 0;
        if (!physicalOf(logical, p)) return false;
        if (cpu.mmu040()) {
            const auto& set = cpu.dataCache040().sets[(p >> 4) & 63u];
            for (const auto& line : set)
                if (line.valid && line.tag == (p >> 10)) {
                    out = (line.data[(p >> 2) & 3u] >> (8u * (3u - (p & 3u)))) & 0xFFu;
                    return true;
                }
        }
        uint32_t v = 0;
        if (!inspectPhysical(p, 1, v)) return false;
        out = v & 0xFFu;
        return true;
    };
    auto peekByte = [&](Address logical) -> unsigned {
        unsigned v = 0;
        peekByteOk(logical, v);
        return v;
    };
    auto peekWord = [&](Address logical) -> uint16_t {
        return uint16_t((peekByte(logical) << 8) | peekByte(logical + 1));
    };

    bool scriptOk = true;
    std::vector<Step> steps;
    if (!o.script.empty()) {
        arena::Outside outside;  // the script is the runner's, not the machine's
        steps = readScript(o.script, scriptOk);
        if (!scriptOk) { std::printf("could not read script %s\n", o.script.c_str()); return 1; }
    }
    size_t stepIndex = 0;
    bool stepStarted = false;
    unsigned nearLooks = 0;  // looks spent within a pixel of the target
    unsigned long long stepDeadline = 0, executed = 0, traceLeft = 0;
    constexpr unsigned long long kStepInstructionLimit = 200'000'000ull;

    // --watch-device: bus cycles to named devices, with their pc
    unsigned long long deviceWatched = 0;
    // `--watch-device cdrom`: each block read, with its instruction count
    if (watchedDevice(o.watchDevice, "cdrom"))
        for (auto& drive : cdroms)
            drive->watchTransfers([&executed](bool write, size_t block,
                                              const std::vector<uint8_t>&) {
                std::printf("  cdrom %s block %zu at instruction %llu\n",
                            write ? "write" : "read", block, executed);
            });
    // --watch-write: who wrote a physical address range
    unsigned writeWatchesLeft = o.watchWriteTimes;
    unsigned reportsLeft = o.reportAtTimes;
    // --watch-exception: every exception the processor takes
    // static, so script changes outlive a restore
    struct ExceptionWatch {
        bool vector[256];
        bool syscall[256];
        unsigned long long after;
        unsigned left;
        // some vector is watched; kept with `vector`, not searched per step
        bool any;
        void count() { any = std::find(std::begin(vector), std::end(vector), true) != std::end(vector); }
    };
    static ExceptionWatch ew;
    std::memset(&ew, 0, sizeof ew);
    for (unsigned v : o.watchException) if (v < 256) ew.vector[v] = true;
    ew.count();
    if (o.watchSyscall.empty()) std::memset(ew.syscall, 1, sizeof ew.syscall);
    for (unsigned n : o.watchSyscall) if (n < 256) ew.syscall[n] = true;
    ew.after = o.watchDeviceAfter;
    ew.left = o.watchExceptionTimes;
    if (!o.watchException.empty() || !o.serve.empty()) cpu.setExceptionObserver([&](uint8_t vector, Address pc, Address fault) {
        if (!ew.vector[vector] || executed < ew.after || ew.left == 0) return;
        if (vector == 32 && !ew.syscall[cpu.state().d[0] & 0xFFu]) return;
        --ew.left;
        const auto& st = cpu.state();
        std::printf("EXCEPTION %u at instruction %llu, PC=$%08X fault=$%08X SR=$%04X A7=$%08X D0=$%08X\n",
                    unsigned(vector), executed, pc, fault, st.sr, st.a[7], st.d[0]);
        if (vector == 32) {
            // the first three arguments, above the return address
            peekFunction = (st.sr & 0x2000u) ? 5u : 1u;
            auto arg = [&](unsigned n) {
                const Address at = Address(st.a[7] + 4u + 4u * n);
                return (uint32_t(peekWord(at)) << 16) | peekWord(Address(at + 2u));
            };
            std::printf("    args %08X %08X %08X\n", arg(0), arg(1), arg(2));
            peekFunction = 5;
        }
        // a/ux write(2): fd, count and the text written
        if (vector == 32 && st.d[0] == 4u) {
            const Address sp = st.a[7];
            // the caller is in user mode: read its stack as user data
            peekFunction = (st.sr & 0x2000u) ? 5u : 1u;
            auto peekLong = [&](Address a) {
                return (uint32_t(peekWord(a)) << 16) | peekWord(Address(a + 2u));
            };
            const uint32_t fd = peekLong(sp + 4u), buf = peekLong(sp + 8u), count = peekLong(sp + 12u);
            std::printf("    write fd=%u count=%u \"", fd, count);
            for (uint32_t i = 0; i < count && i < 120u; ++i) {
                const unsigned c = peekByte(Address(buf + i));
                if (c >= 32u && c < 127u) std::putchar(int(c));
                else if (c == 10u) std::printf("\\n");
                else std::putchar('.');
            }
            std::printf("\"\n");
            peekFunction = 5;
        }
        // calls taking a path: open, exec, stat, access, exece
        if (vector == 32 && (st.d[0] == 5u || st.d[0] == 0xBu || st.d[0] == 0x12u ||
                             st.d[0] == 0x21u || st.d[0] == 0x3Bu)) {
            peekFunction = (st.sr & 0x2000u) ? 5u : 1u;
            const Address sp = st.a[7];
            const Address path = Address((uint32_t(peekWord(Address(sp + 4u))) << 16) |
                                         peekWord(Address(sp + 6u)));
            std::printf("    path \"");
            for (unsigned i = 0; i < 96u; ++i) {
                const unsigned c = peekByte(Address(path + i));
                if (c == 0u) break;
                std::putchar(c >= 32u && c < 127u ? int(c) : '.');
            }
            std::printf("\"\n");
            peekFunction = 5;
        }
        // a mac os trap: the word, and an os trap's parameter block
        // the result is printed once ioResult leaves 1 (IM Files 2-81)
        if (vector == 10) {
            struct Pending { Address block; uint16_t trap; unsigned long long at; };
            static std::vector<Pending> pending;
            for (auto p = pending.begin(); p != pending.end();) {
                const uint16_t result = peekWord(Address(p->block + 16u));
                if (result == 1u) { ++p; continue; }
                std::printf("    (trap $%04X from instruction %llu: ioResult %d)\n", unsigned(p->trap), p->at,
                            int(int16_t(result)));
                p = pending.erase(p);
            }
            // the pc is not yet wound back: the trap word is before it
            const uint16_t trap = peekWord(Address(pc - 2u));
            std::printf("    trap $%04X", unsigned(trap));
            if (!(trap & 0x0800u)) {
                const Address block = st.a[0];
                if (pending.size() < 64u) pending.push_back({block, trap, executed});
                const Address name = Address((uint32_t(peekWord(Address(block + 18u))) << 16) |
                                             peekWord(Address(block + 20u)));
                std::printf(" A0=$%08X vRefNum %d dirID %u name \"", block, int16_t(peekWord(Address(block + 22u))),
                            (uint32_t(peekWord(Address(block + 48u))) << 16) | peekWord(Address(block + 50u)));
                if (name) {
                    const unsigned n = peekByte(name);
                    for (unsigned i = 1; i <= n && i < 64u; ++i) {
                        const unsigned c = peekByte(Address(name + i));
                        std::putchar(c >= 32u && c < 127u ? int(c) : '.');
                    }
                }
                std::printf("\"");
                // control and status: the driver and its call (IM II-186)
                if ((trap & 0xFFu) == 0x04u || (trap & 0xFFu) == 0x05u)
                    std::printf(" ioCRefNum %d csCode %d", int(int16_t(peekWord(Address(block + 24u)))),
                                int(int16_t(peekWord(Address(block + 26u)))));
            }
            std::printf("\n");
        }
    });
    // static, so `watch write` outlives a restore
    static Address writeWatchAt;
    static unsigned writeWatchSpan;
    // the same for `watch device`
    static std::string deviceList;
    static unsigned long long deviceLimit;
    {
        arena::Outside outside;  // this string must survive a restore
        deviceList = o.watchDevice;
    }
    deviceLimit = o.watchDeviceLimit;
    writeWatchAt = o.watchWrite;
    writeWatchSpan = o.watchWriteSpan;
    auto busObserver = [&](const BusCycle& c) {
        if (writeWatchAt && c.kind == AccessKind::Write && writeWatchesLeft &&
            c.address + c.size > writeWatchAt && c.address < writeWatchAt + writeWatchSpan) {
            --writeWatchesLeft;
            const auto& st = cpu.state();
            std::printf("WROTE $%0*llX to $%08X (%ub) at instruction %llu from $%08X, SR=$%04X\n",
                        int(c.size) * 2, static_cast<unsigned long long>(c.data), c.address,
                        c.size, executed, st.pc, st.sr);
        }
        if (deviceList.empty()) return;
        const DecodeRule* rule = mac->machine().ruleFor(c.address);
        if (!rule || !watchedDevice(deviceList, rule->name)) return;
        if (executed < ew.after) return;
        // a read repeating one of the last six is counted, not printed
        struct Seen { Address address; uint64_t data; Address pc; };
        static Seen recent[6];
        static unsigned recentAt = 0;
        static unsigned long long folded = 0;
        const Address pcNow = cpu.state().pc;
        if (c.kind == AccessKind::Read && !c.undriven) {
            for (const Seen& r : recent)
                if (r.address == c.address && r.data == c.data && r.pc == pcNow) { ++folded; return; }
            recent[recentAt++ % 6] = {c.address, c.data, pcNow};
        }
        if (folded) {
            std::printf("  bus  (%llu repeated reads folded)\n", folded);
            folded = 0;
            std::memset(recent, 0, sizeof recent);
        }
        if (deviceWatched++ >= deviceLimit) return;
        char value[32] = "undriven";
        if (!c.undriven || c.kind == AccessKind::Write)
            std::snprintf(value, sizeof value, "$%0*llX", int(c.size) * 2,
                          static_cast<unsigned long long>(c.data));
        std::printf("  bus  %-5s $%08X  %-14s %-9s from $%08X at %llu\n",
                    c.kind == AccessKind::Write ? "write" : "read", c.address,
                    rule->name.c_str(), value, cpu.state().pc, executed);
    };
    if (!o.watchDevice.empty() || o.watchWrite) mac->machine().setAccessObserver(busObserver);

    bool fromHit = false;

    // what a snapshot file must match: the machine object and the memory
    // its setup took, so a load finds every pointer where it left it
    arena::FileTag fileTag;
    fileTag.root = reinterpret_cast<uint64_t>(mac.get());
    fileTag.setupMark = arena::used();
    // these hold the host's sockets or this run's stack, which a file cannot carry
    const char* noFileSnapshot = o.cable ? "--cable" : o.scsiCable ? "--scsi-cable"
                               : !o.audio.empty() ? "--audio" : nullptr;

    // --serve: the snapshots, static so a restore keeps them
    struct Saved {
        char name[48] = "";
        arena::Snapshot memory;
        unsigned long long executed = 0;
    };
    static Saved saved[16];
    bool quitRequested = false;
    unsigned long long servedScripts = 0;
    bool serving = !o.serve.empty();
    if (serving && !arena::enabled()) {
        std::printf("--serve needs the snapshot memory, which could not be reserved\n");
        return 1;
    }
    // say the script is done, wait for the next; false to stop
    auto awaitScript = [&]() {
        arena::Outside outside;  // our own text stays put
        std::fflush(stdout);
        namespace fs = std::filesystem;
        const fs::path dir(o.serve);
        std::error_code ec;
        fs::create_directories(dir, ec);
        {
            std::FILE* ack = std::fopen((dir / ("ack." + std::to_string(servedScripts))).string().c_str(), "w");
            if (ack) std::fclose(ack);
        }
        ++servedScripts;
        const fs::path next = dir / "cmd.txt";
        for (;;) {
            if (fs::exists(next, ec)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        const fs::path taken = dir / ("cmd." + std::to_string(servedScripts) + ".txt");
        fs::rename(next, taken, ec);
        bool ok = false;
        std::vector<Step> more = readScript(taken.string(), ok);
        if (!ok) std::printf("serve: could not read %s\n", taken.string().c_str());
        steps = std::move(more);
        stepIndex = 0;
        stepStarted = false;
    };
    // --trace-back N: the last N instructions, shown at --report-at
    struct Past { Address pc; uint16_t sr; uint32_t a7; };
    std::vector<Past> past(size_t(o.traceBack ? o.traceBack : 1));
    const unsigned long long stepLimit = serving ? ~0ull : o.steps;
    // an idle loop's passes counted, not run, where no instrument looks at each
    // instruction; allocated here so a snapshot keeps it with its buffers
    const bool idleSkip = !o.noIdleSkip && cpu.mc68040() && pace.multiplier() == 1 &&
                          o.trace == 0 && !o.reportAt && !o.traceBack;
    auto idle = std::make_unique<IdlePasses>();
    // the instruction count at which the detector looks next; in the block too,
    // so a restore takes it back with the machine
    auto idleLookAt = std::make_unique<unsigned long long>(idleSkip ? executed + idle->nextLookIn() : ~0ull);
    // the instruments fixed for the run that look at each instruction
    const bool burstsPossible = o.bursts && o.trace == 0 && !o.reportAt && !o.traceBack &&
                                !watchedDevice(o.watchDevice, "cdrom");
    for (; executed < stepLimit; ++executed) {
        if (serving && stepIndex >= steps.size()) awaitScript();
        // --trace from PC, once --watch-after instructions have run
        if (o.haveFrom && o.trace > 0 && !fromHit && executed >= o.watchDeviceAfter &&
            cpu.state().pc == o.from) {
            fromHit = true;
            traceLeft = o.trace;
        }
        if (traceLeft > 0) {
            --traceLeft;
            std::printf("  trace $%08X  SR %04X  D0 %08X  D1 %08X  D2 %08X  A0 %08X  A7 %08X\n",
                        cpu.state().pc, cpu.state().sr, cpu.state().d[0], cpu.state().d[1],
                        cpu.state().d[2], cpu.state().a[0], cpu.state().a[7]);
        }
        while (stepIndex < steps.size()) {
            Step& step = steps[stepIndex];
            if (!stepStarted) {
                stepStarted = true;
                nearLooks = 0;
                stepDeadline = executed + (step.kind == Step::Run ? step.a : kStepInstructionLimit);
            }
            if (step.kind == Step::Run) {
                if (executed < stepDeadline) break;
            } else if (step.kind == Step::Goto) {
                // one move per look, about one adb mouse poll apart
                // at most four counts a move, one within eight; read RawMouse
                constexpr unsigned long long kLook = 300'000;
                if ((executed % kLook) != 0) break;
                const int v = int(int16_t(peekWord(0x82C)));
                const int h = int(int16_t(peekWord(0x82E)));
                // a count is not a pixel: within one for sixteen looks is there
                constexpr unsigned kNearLooks = 16;
                const bool near = std::abs(v - int(step.b)) <= 1 && std::abs(h - int(step.a)) <= 1;
                if (near && ++nearLooks >= kNearLooks) {
                    std::printf("script: steered to %d,%d for %lld,%lld (a count moves more than a pixel)\n",
                                h, v, step.a, step.b);
                } else if (!(v == int(step.b) && h == int(step.a))) {
                    if (executed >= stepDeadline) {
                        std::printf("script: gave up steering to %lld,%lld - the pointer is at %d,%d\n",
                                    step.a, step.b, h, v);
                    } else {
                        auto toward = [](long long d) {
                            const long long most = (d > 8 || d < -8) ? 4 : 1;
                            return int(d > most ? most : d < -most ? -most : d);
                        };
                        mac->moveMouse(toward(step.a - h), toward(step.b - v));
                        break;
                    }
                }
            } else if (step.kind == Step::Move) {
                mac->moveMouse(int(step.a), int(step.b));
            } else if (step.kind == Step::Button) {
                mac->setMouseButton(step.a != 0);
            } else if (step.kind == Step::Shot) {
                DisplayFrame shown = mac->display();
                if (step.b == 1) {
                    shown = DisplayFrame{};
                    for (size_t c = 0; c < mac->slotCardCount(); ++c)
                        if (mac->slotCardSlot(c) == unsigned(step.a))
                            shown = mac->slotCardDisplay(c);
                }
                if (writeFrameBitmap(step.text, shown))
                    std::printf("script: wrote %s at instruction %llu\n", step.text.c_str(), executed);
                else
                    std::printf("script: could not write %s (nothing on the screen?)\n", step.text.c_str());
            } else if (step.kind == Step::Power) {
                mac->powerKey(step.a != 0);
            } else if (step.kind == Step::Adapter) {
                mac->setPowerAdapter(step.a != 0);
                std::printf("script: power adapter %s at instruction %llu\n", step.a ? "in" : "out", executed);
            } else if (step.kind == Step::Battery) {
                if (step.text == "out" || step.text == "in") {
                    batteryFitted = step.text == "in";
                    mac->setBatteryPack(batteryFitted, -1.0);
                } else if (!step.text.empty()) {
                    mac->setBatteryPack(batteryFitted, std::atof(step.text.c_str()) / 100.0);
                }
                const std::string state = mac->batteryReport();
                std::printf("script: %s (at %.3f s)\n", state.empty() ? "no battery pack modelled" : state.c_str(),
                            double(mac->machine().scheduler().now()) / double(mac->machine().clock().masterRate()));
            } else if (step.kind == Step::Bay) {
                const std::vector<std::string> modules = mac->expansionBayModules();
                if (modules.empty()) {
                    std::printf("script: this machine has no expansion bay\n");
                } else {
                    if (step.text == "out") mac->setExpansionBayModule(0);
                    else if (step.text == "floppy") mac->setExpansionBayModule(1);
                    else if (step.text == "ide" && modules.size() > 2) mac->setExpansionBayModule(2);
                    else if (!step.text.empty()) std::printf("script: bay takes out, floppy or ide\n");
                    std::printf("script: expansion bay: %s at instruction %llu\n",
                                modules[mac->expansionBayModule() < modules.size() ? mac->expansionBayModule() : 0].c_str(),
                                executed);
                }
            } else if (step.kind == Step::Panel) {
                const std::vector<std::string> buttons = mac->frontPanelButtons();
                if (step.a < 0 || size_t(step.a) >= buttons.size()) {
                    std::printf("script: no front-panel button %lld on this machine (%zu)\n",
                                step.a, buttons.size());
                } else {
                    mac->frontPanelButton(unsigned(step.a), step.b != 0);
                    std::printf("script: %s %s at instruction %llu\n", buttons[size_t(step.a)].c_str(),
                                step.b ? "down" : "up", executed);
                }
            } else if (step.kind == Step::Insert || step.kind == Step::Eject) {
                FloppyDrive* drive = step.a == 0 ? &mac->floppyDrive()
                                                 : mac->extraFloppyDrive(unsigned(step.a - 1));
                if (!drive || !drive->connected()) {
                    std::printf("script: no floppy drive %lld on this machine\n", step.a);
                } else {
                    // as the window: write back, eject, then insert
                    if (drive->diskInserted()) {
                        drive->flush();
                        drive->eject();
                        std::printf("script: ejected the disk from drive %lld at instruction %llu\n",
                                    step.a, executed);
                    }
                    if (step.kind == Step::Insert) {
                        if (auto mfm = MfmDisk::load("floppy", step.text)) {
                            drive->insert(std::move(*mfm), o.floppyReadOnly);
                        } else if (auto gcr = GcrDisk::load("floppy", step.text)) {
                            drive->insert(std::move(*gcr), o.floppyReadOnly);
                        } else {
                            std::printf("script: could not insert %s\n", step.text.c_str());
                            step.kind = Step::Say;
                        }
                        if (step.kind == Step::Insert)
                            std::printf("script: inserted %s in drive %lld at instruction %llu\n",
                                        step.text.c_str(), step.a, executed);
                    }
                }
            } else if (step.kind == Step::CdInsert) {
                // as the media menu: a locked drive keeps its disc
                ScsiCdRom* drive = nullptr;
                for (const auto& d : cdroms)
                    if (d->deviceId() == unsigned(step.a)) drive = d.get();
                std::string why;
                auto image = ScsiCdRom::readImage(step.text, &why);
                if (!drive) {
                    std::printf("script: no CD-ROM drive at SCSI ID %lld\n", step.a);
                } else if (!image) {
                    std::printf("script: could not insert %s: %s\n", step.text.c_str(), why.c_str());
                } else if (drive->hasMedium() && !drive->ejectByButton()) {
                    std::printf("script: the machine has locked the drive at ID %lld\n", step.a);
                } else {
                    drive->insertMedium(std::move(*image), step.text);
                    std::printf("script: inserted %s in the CD-ROM drive at ID %lld at instruction %llu\n",
                                step.text.c_str(), step.a, executed);
                }
            } else if (step.kind == Step::Attach) {
                // as the media menu: switched on now, it spins up from here
                std::string why;
                auto loaded = ScsiDisk::load("disk", unsigned(step.a), step.text, &why);
                if (!mac->scsiBus()) {
                    std::printf("script: a %s has no SCSI bus\n", profile.name);
                } else if (!loaded) {
                    std::printf("script: could not attach %s: %s\n", step.text.c_str(), why.c_str());
                } else {
                    extraDisks.push_back(std::make_unique<ScsiDisk>(std::move(*loaded)));
                    ScsiDisk& disk = *extraDisks.back();
                    disk.setInstantReady(o.instantDisk);
                    disk.poweredOnAt(mac->scsiBus()->seconds());
                    mac->scsiBus()->attach(&disk);
                    mac->scsiDiskAttached(disk);
                    std::printf("script: attached %s at SCSI ID %lld at instruction %llu\n",
                                step.text.c_str(), step.a, executed);
                }
            } else if (step.kind == Step::Key) {
                const uint8_t code = uint8_t(step.a);
                if (step.b != 0) mac->key(code, true);
                if (step.b != 1) mac->key(code, false);
            } else if (step.kind == Step::Disasm) {
                Address at = Address(step.b);
                for (long long i = 0; i < step.a; ++i) {
                    const Disassembly d = disassemble(at, peekWord);
                    std::printf("  $%08X  %04X  %s\n", at, peekWord(at), d.text.c_str());
                    at += d.length;
                }
            } else if (step.kind == Step::Iic) {
                // each transfer once: address byte, then the data
                static size_t iicShown = 0;
                if (const auto* all = mac->iicTransfers()) {
                    if (step.a >= 0) iicShown = size_t(step.a);
                    for (; iicShown < all->size(); ++iicShown) {
                        std::printf("iic %4zu  $%02X:", iicShown, unsigned((*all)[iicShown].address));
                        for (uint8_t b : (*all)[iicShown].bytes) std::printf(" %02X", unsigned(b));
                        std::printf("\n");
                    }
                } else {
                    std::printf("iic: this machine has no DFAC II\n");
                }
            } else if (step.kind == Step::Report) {
                std::printf("report PC=$%08X SR=$%04X  %.3f s  supply %s  at %llu\n", cpu.state().pc,
                            cpu.state().sr, double(scheduler.now()) / rate,
                            mac->supplyOn() ? "on" : "off", executed);
                const auto& st = cpu.state();
                std::printf("  D0-D7");
                for (unsigned r = 0; r < 8; ++r) std::printf(" %08X", st.d[r]);
                std::printf("\n  A0-A7");
                for (unsigned r = 0; r < 8; ++r) std::printf(" %08X", st.a[r]);
                std::printf("\n");
                // the 68030 mmu registers
                if (const Mc68030Mmu* mmu = cpu.mmu()) {
                    const auto& m = mmu->registers();
                    std::printf("  MMU TC=$%08X CRP=$%016llX SRP=$%016llX TT0=$%08X TT1=$%08X MMUSR=$%04X\n",
                                m.tc, static_cast<unsigned long long>(m.crp),
                                static_cast<unsigned long long>(m.srp), m.tt0, m.tt1, m.mmusr);
                    std::printf("  CACR=$%08X fetches hit %llu, missed %llu\n", st.cacr,
                                cpu.instructionFetchHits(), cpu.instructionFetchMisses());
                }
                if (const Mc68851* pmmu = cpu.pagedMmu()) {
                    const auto& m = pmmu->registers();
                    std::printf("  PMMU TC=$%08X CRP=$%016llX SRP=$%016llX PSR=$%04X PCSR=$%04X ATC %u\n",
                                m.tc, static_cast<unsigned long long>(m.crp),
                                static_cast<unsigned long long>(m.srp), m.psr, m.pcsr,
                                pmmu->validEntries());
                }
                // the machine's clock, as the frontend reads it back
                if (mac->hasBatteryController())
                    std::printf("  clock %u (battery controller)\n", mac->batterySeconds());
                else if (RealTimeClock* rtc = mac->clockChip())
                    std::printf("  clock %u (clock chip)\n", rtc->seconds());
                // a halted processor runs nothing; say so
                if (cpu.heldInReset()) std::printf("  the processor is held in reset\n");
                if (cpu.stopped()) std::printf("  the processor is stopped (STOP)\n");
                if (st.halted)
                    std::printf("  HALTED (double bus fault); the first fault: %s of %u byte(s) at"
                                " $%08X, function code %u\n",
                                st.busErrorRead ? "read" : "write", st.busErrorSize,
                                st.busErrorAddress, st.busErrorFunctionCode);
            } else if (step.kind == Step::Peek && (step.text == "xlate" || step.text == "xlateu")) {
                peekFunction = step.text == "xlateu" ? 1u : 5u;
                Address p = 0;
                if (physicalOf(Address(step.a), p))
                    std::printf("%s $%08llX -> physical $%08X\n", step.text.c_str(),
                                (unsigned long long)step.a, p);
                else
                    std::printf("%s $%08llX -> not mapped\n", step.text.c_str(), (unsigned long long)step.a);
                peekFunction = 5;
            } else if (step.kind == Step::Find) {
                // every even physical address below BYTES holding VALUE
                const unsigned long long span = step.b > 0 ? (unsigned long long)step.b : 64ull << 20;
                const uint32_t want = uint32_t(step.a);
                unsigned hits = 0;
                for (unsigned long long p = 0; p + 4 <= span && hits < 64; p += 2) {
                    uint32_t v = 0;
                    if (!inspectPhysical(Address(p), 1, v) || (v & 0xFFu) != (want >> 24)) continue;
                    if (!inspectPhysical(Address(p), 4, v) || v != want) continue;
                    std::printf("find $%08X at physical $%08llX\n", want, p);
                    ++hits;
                }
                std::printf("find $%08X: %u hit(s)%s\n", want, hits, hits == 64 ? " (stopped at 64)" : "");
            } else if (step.kind == Step::Poke) {
                // physical words, as an instrument writes: no time, no cache told
                Address at = Address(step.a);
                unsigned written = 0;
                const char* p = step.text.c_str();
                char* end = nullptr;
                for (unsigned long w = std::strtoul(p, &end, 16); end != p; w = std::strtoul(p, &end, 16)) {
                    if (!mac->machine().deposit(at, 2, BusData(w & 0xFFFFu))) break;
                    at += 2;
                    ++written;
                    p = end;
                }
                std::printf("poke $%08llX: %u word(s)\n", (unsigned long long)step.a, written);
            } else if (step.kind == Step::Peek) {
                std::printf("peek%s $%08llX:", step.text == "user" ? "u" : "", (unsigned long long)step.a);
                if (step.text == "user") peekFunction = 1;
                // "--": not memory, or not mapped; device registers are not read
                for (long long i = 0; i < step.b; ++i) {
                    unsigned v = 0;
                    uint32_t raw = 0;
                    const bool ok = step.text == "physical"
                                        ? inspectPhysical(Address(step.a + i), 1, raw)
                                        : peekByteOk(Address(step.a + i), v);
                    if (step.text == "physical") v = raw & 0xFFu;
                    if (ok) std::printf(" %02X", v);
                    else std::printf(" --");
                }
                peekFunction = 5;
                // the machine's own time, beside the peek
                std::printf("  (at %.6f s)\n", double(scheduler.now()) / rate);
            } else if (step.kind == Step::Trace) {
                traceLeft = (unsigned long long)step.a;
            } else if (step.kind == Step::Snapshot || step.kind == Step::Restore) {
                Saved* slot = nullptr;
                for (Saved& c : saved)
                    if (c.memory.data && step.text == c.name) slot = &c;
                if (step.kind == Step::Snapshot) {
                    if (!slot)
                        for (Saved& c : saved)
                            if (!c.memory.data) { slot = &c; break; }
                    if (!slot) {
                        std::printf("script: sixteen snapshots are held; restore and reuse one\n");
                    } else if (arena::save(slot->memory)) {
                        std::snprintf(slot->name, sizeof slot->name, "%s", step.text.c_str());
                        slot->executed = executed;
                        std::printf("script: snapshot %s, %zu MB, at instruction %llu\n", slot->name,
                                    slot->memory.size >> 20, executed);
                    } else {
                        std::printf("script: could not take snapshot %s (is --serve on?)\n", step.text.c_str());
                    }
                } else if (!slot) {
                    std::printf("script: no snapshot named %s\n", step.text.c_str());
                } else if (arena::restore(slot->memory)) {
                    // the instruction count goes back with the machine
                    executed = slot->executed;
                    std::printf("script: restored %s at instruction %llu\n", slot->name, executed);
                }
            } else if (step.kind == Step::SaveSnap || step.kind == Step::LoadSnap) {
                arena::Outside outside;  // the reason text is the runner's
                std::string why;
                if (noFileSnapshot) {
                    std::printf("script: a snapshot file cannot be used with %s\n", noFileSnapshot);
                } else if (step.kind == Step::SaveSnap) {
                    fileTag.executed = executed;
                    if (arena::saveFile(step.text.c_str(), fileTag, &why))
                        std::printf("script: saved the machine to %s, %zu MB, at instruction %llu\n",
                                    step.text.c_str(), arena::used() >> 20, executed);
                    else
                        std::printf("script: could not save %s: %s\n", step.text.c_str(), why.c_str());
                } else if (arena::loadFile(step.text.c_str(), fileTag, &why)) {
                    executed = fileTag.executed;
                    std::printf("script: loaded the machine from %s at instruction %llu\n",
                                step.text.c_str(), executed);
                } else {
                    std::printf("script: could not load %s: %s\n", step.text.c_str(), why.c_str());
                }
            } else if (step.kind == Step::SaveDisk && step.text.size() > 2 && step.text[0] >= '0' &&
                       step.text[0] <= '7' && step.text[1] == ' ') {
                // `savedisk ID FILE`: a disk fitted with --disk-extra or attached at that ID
                std::string why;
                const unsigned id = unsigned(step.text[0] - '0');
                const std::string file = step.text.substr(2);
                ScsiDisk* found = nullptr;
                for (const auto& extra : extraDisks)
                    if (extra->deviceId() == id) found = extra.get();
                if (found && found->save(file, &why))
                    std::printf("script: wrote the disk at SCSI ID %u to %s\n", id, file.c_str());
                else
                    std::printf("script: could not write the disk at SCSI ID %u: %s\n", id,
                                found ? why.c_str() : "no disk was attached there");
            } else if (step.kind == Step::SaveDisk) {
                std::string why;
                if (mac->ideDisk() && saveIde(step.text, &why))
                    std::printf("script: wrote the IDE drive to %s\n", step.text.c_str());
                else if (mac->ideDisk())
                    std::printf("script: could not write the IDE drive to %s: %s\n", step.text.c_str(), why.c_str());
                else if (disk && disk->save(step.text, &why))
                    std::printf("script: wrote the hard disk to %s\n", step.text.c_str());
                else
                    std::printf("script: could not write the hard disk to %s: %s\n", step.text.c_str(),
                                disk ? why.c_str() : "there is no --disk");
            } else if (step.kind == Step::Hash) {
                std::printf("script: machine memory hash %016llX over %zu bytes, at instruction %llu\n",
                            static_cast<unsigned long long>(arena::hash()), arena::used(), executed);
                // what the guest can see: comparable across builds
                uint64_t h = 1469598103934665603ull;
                auto mix = [&h](const void* p, size_t n) {
                    const auto* b = static_cast<const uint8_t*>(p);
                    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
                };
                const auto& st = cpu.state();
                mix(st.d.data(), sizeof st.d);
                mix(st.a.data(), sizeof st.a);
                mix(&st.pc, sizeof st.pc);
                mix(&st.sr, sizeof st.sr);
                const Tick now = scheduler.now();
                mix(&now, sizeof now);
                mix(mac->ram().data(), mac->ram().size());
                const DisplayFrame f = mac->display();
                if (f.valid())
                    mix(f.pixels, size_t(f.bytesPerLine) * f.height);
                std::printf("script: machine state hash %016llX (ram, registers, time, screen)\n",
                            static_cast<unsigned long long>(h));
            } else if (step.kind == Step::Debug) {
                Log::debugEnabled() = step.a != 0;
                std::printf("script: debug log %s\n", step.a ? "on" : "off");
            } else if (step.kind == Step::Quit) {
                quitRequested = true;
            } else if (step.kind == Step::Watch) {
                // `watch vector|syscall|after|times`: a list is replaced, not added to
                char what[32] = "", list[320] = "";
                std::sscanf(step.text.c_str(), "%31s %319[^\r\n]", what, list);
                const std::string w(what), l(list);
                auto numbers = [&](bool* into, int base) {
                    std::memset(into, 0, 256);
                    for (size_t at = 0; at < l.size();) {
                        size_t comma = l.find(',', at);
                        if (comma == std::string::npos) comma = l.size();
                        const unsigned long n = std::strtoul(l.substr(at, comma - at).c_str(), nullptr, base);
                        if (n < 256) into[n] = true;
                        at = comma + 1;
                    }
                };
                if (w == "device") {
                    // `watch device NAMES LIMIT`; the limit is the last word
                    const std::string all(list);
                    const size_t sp = all.rfind(' ');
                    unsigned long long limit = 60;
                    std::string names = all;
                    if (sp != std::string::npos) {
                        limit = std::strtoull(all.c_str() + sp + 1, nullptr, 0);
                        names = all.substr(0, sp);
                    }
                    arena::Outside outside;  // this string must survive a restore
                    deviceList = names == "-" ? std::string() : names;
                    deviceLimit = limit;
                    deviceWatched = 0;
                    mac->machine().setAccessObserver(busObserver);
                } else if (w == "write") {
                    // `watch write ADDR SPAN TIMES`; `watch write 0` ends it
                    unsigned long at = 0, span = 4, times = 20;
                    std::sscanf(list, "%lx %lu %lu", &at, &span, &times);
                    writeWatchAt = Address(at);
                    writeWatchSpan = unsigned(span);
                    writeWatchesLeft = unsigned(times);
                    mac->machine().setAccessObserver(busObserver);
                } else if (w == "vector") {
                    numbers(ew.vector, 10);
                    ew.count();
                }
                else if (w == "syscall" && l == "all") std::memset(ew.syscall, 1, sizeof ew.syscall);
                else if (w == "syscall") numbers(ew.syscall, 16);
                else if (w == "after") ew.after = std::strtoull(l.c_str(), nullptr, 0);
                else if (w == "times") ew.left = unsigned(std::strtoul(l.c_str(), nullptr, 0));
                else std::printf("script: watch what? \"%s\"\n", step.text.c_str());
            } else if (step.kind == Step::Say) {
                std::printf("script:%s (instruction %llu, %.3f s)\n", step.text.c_str(), executed,
                            double(scheduler.now()) / rate);
            } else {
                std::printf("script: a step this machine does not run\n");
            }
            ++stepIndex;
            stepStarted = false;
            if (quitRequested) break;
        }
        if (quitRequested) break;

        // --report-at: every register and the stack at PC
        if (o.reportAt && cpu.state().pc == o.reportAt && reportsLeft &&
            (o.reportAtLong < 0 ||
             ((uint32_t(peekWord(Address(cpu.state().a[7] + 8u))) << 16) |
              peekWord(Address(cpu.state().a[7] + 10u))) == uint32_t(o.reportAtLong))) {
            --reportsLeft;
            const auto& st = cpu.state();
            std::printf("AT $%08X at instruction %llu, SR=$%04X, %.6f s\n", o.reportAt, executed,
                        st.sr, double(scheduler.now()) / rate);
            if (o.traceBack && executed >= o.traceBack) {
                for (unsigned long long n = executed - o.traceBack; n < executed; ++n) {
                    const Past& q = past[size_t(n % o.traceBack)];
                    std::printf("  back $%08X  SR %04X  A7 %08X\n", q.pc, q.sr, q.a7);
                }
            }
            for (int r = 0; r < 8; ++r)
                std::printf("       D%d=$%08X%s", r, st.d[r], r % 4 == 3 ? "\n" : "");
            for (int r = 0; r < 8; ++r)
                std::printf("       A%d=$%08X%s", r, st.a[r], r % 4 == 3 ? "\n" : "");
            for (Address base : o.reportMem) {
                std::printf("      mem $%08X:", base);
                for (unsigned w = 0; w < 32; ++w) std::printf(" %04X", peekWord(base + w * 2u));
                std::printf("\n");
            }
            std::printf("      stack at A7:");
            for (unsigned w = 0; w < 12; ++w) std::printf(" %04X", peekWord(Address(st.a[7] + w * 2u)));
            std::printf("\n");
        }

        if (o.traceBack)
            past[size_t(executed % o.traceBack)] = {cpu.state().pc, cpu.state().sr, cpu.state().a[7]};

        // the frontend's loop: an instruction, then its time; back to back in a
        // burst while no instrument looks at each instruction
        unsigned cycles = 0;
        const bool vectorWatched = ew.left != 0 && ew.any;
        const bool scriptRunning = stepIndex >= steps.size() ||
                                   (steps[stepIndex].kind == Step::Run && stepStarted);
        if (burstsPossible && pace.multiplier() == 1 && scriptRunning && !vectorWatched &&
            traceLeft == 0 && deviceList.empty() && !(writeWatchAt && writeWatchesLeft != 0)) {
            unsigned long long most = stepLimit - executed;
            if (stepIndex < steps.size() && stepDeadline - executed < most)
                most = stepDeadline - executed;
            // the idle look follows the step numbered idleLookAt
            if (*idleLookAt >= executed && *idleLookAt - executed + 1 < most)
                most = *idleLookAt - executed + 1;
            const M68000::Burst b = cpu.runBurst(most ? most : 1, pace.ticksPerCycle(), ~Tick(0));
            cycles = b.lastCycles;
            executed += b.steps - 1;
        } else {
            cycles = cpu.step();
            scheduler.runUntil(scheduler.now() +
                               pace.charge(cycles, scheduler.now(), mac->machine().lastIoAccess()));
        }
        if (cpu.state().halted) {
            const auto& st = cpu.state();
            std::printf("halted (double bus fault) at PC $%08X, SR $%04X, first fault $%08X %s fc %u\n",
                        st.pc, st.sr, st.busErrorAddress, st.busErrorRead ? "read" : "write",
                        st.busErrorFunctionCode);
            if (o.traceBack && executed >= o.traceBack) {
                for (unsigned long long n = executed - o.traceBack; n < executed; ++n) {
                    const Past& q = past[size_t(n % o.traceBack)];
                    std::printf("  back $%08X  SR %04X  A7 %08X\n", q.pc, q.sr, q.a7);
                }
            }
            for (int r = 0; r < 8; ++r)
                std::printf("       D%d=$%08X%s", r, st.d[r], r % 4 == 3 ? "\n" : "");
            for (int r = 0; r < 8; ++r)
                std::printf("       A%d=$%08X%s", r, st.a[r], r % 4 == 3 ? "\n" : "");
            break;
        }
        if (executed >= *idleLookAt) {
            if (idle->look(cpu, mac->machine())) {
                // within a script's run, or the run's own limit; none while a
                // watch prints each exception or bus cycle
                unsigned long long limit = stepLimit;
                if (stepIndex < steps.size())
                    limit = (steps[stepIndex].kind == Step::Run && stepStarted) ? stepDeadline : 0;
                const bool vectorWatched = ew.left != 0 && ew.any;
                if (vectorWatched || !deviceList.empty() ||
                    (writeWatchAt && writeWatchesLeft != 0))
                    limit = 0;
                const unsigned long long budget = limit > executed + 1 ? limit - executed - 1 : 0;
                const uint64_t n = idle->room(scheduler, ~Tick(0), budget);
                idle->repeat(cpu, scheduler, n);
                executed += n * idle->passInstructions();
            }
            *idleLookAt = executed + idle->nextLookIn();
        }
        if (cycles == 0 && (cpu.stopped() || cpu.heldInReset()))
            scheduler.runUntil(scheduler.now() + cpuTick * 64);
        const bool on = mac->supplyOn();
        if (on && !supplyWasOn)
            std::printf("the power supply came on at %.3f s\n", double(scheduler.now()) / rate);
        if (powerKeyHeld && (on || scheduler.now() >= powerKeyUntil)) {
            powerKeyHeld = false;
            mac->powerKey(false);
        }
        if (on) {
            supplyWasOn = true;
        } else if (supplyWasOn && !mac->asleep()) {
            std::printf("the machine switched its power supply off at %.3f s\n",
                        double(scheduler.now()) / rate);
            if (!o.runWhileOff) break;
            supplyWasOn = false;
        }
    }

    if (o.floppyWriteBack) {
        // every mfm track that no longer decodes, field by field
        if (MfmDisk* m = mac->floppyDrive().mfmMedium()) {
            for (unsigned t = 0; t < MfmDisk::kTracks; ++t)
                for (unsigned sd = 0; sd < MfmDisk::kSides; ++sd) {
                    const auto found = m->decodeTrack(t, sd);
                    if (found.size() == m->sectorsPerSide()) continue;
                    const MfmTrack& tr = m->track(t, sd);
                    std::printf("track %u side %u: %zu of %u sectors:", t, sd, found.size(),
                                m->sectorsPerSide());
                    for (const auto& d : found) std::printf(" %u", d.sector);
                    std::printf("\n");
                    for (size_t i = 0; i + 8 < tr.bytes.size(); ++i) {
                        if (!(tr.bytes[i].mark && (i == 0 || !tr.bytes[i - 1].mark))) continue;
                        std::printf("  marks at slot %u:", tr.slotOffset[i]);
                        for (size_t k = i; k < i + 8; ++k)
                            std::printf(" %02X%s", tr.bytes[k].value, tr.bytes[k].mark ? "*" : "");
                        std::printf("\n");
                    }
                }
        }
        if (const auto r = mac->floppyDrive().flush())
            std::printf("floppy written back to %s: %u track(s), %u of %u sector(s) readable, %u changed\n",
                        o.floppy.c_str(), r->tracks, r->decoded, r->expected, r->changed);
        else
            std::printf("floppy: nothing written back\n");
        // each extra drive's disk, to its own file
        for (const Options::BaySpec& b : o.floppyBays) {
            FloppyDrive* d = b.index ? mac->extraFloppyDrive(b.index - 1) : nullptr;
            if (!d || b.file.empty()) continue;
            if (const auto r = d->flush())
                std::printf("floppy bay %u written back to %s: %u track(s), %u of %u sector(s) readable, %u changed\n",
                            b.index, b.file.c_str(), r->tracks, r->decoded, r->expected, r->changed);
            else
                std::printf("floppy bay %u: nothing written back\n", b.index);
        }
    }
    if (!o.audio.empty() && codecRate > 0) {
        const unsigned sampleRate = unsigned(codecRate + 0.5);
        if (writeWave16(o.audio, mixedSpeaker, sampleRate))
            std::printf("wrote %s (%zu samples at %u Hz, 16-bit, the codec's two channels mixed)\n",
                        o.audio.c_str(), mixedSpeaker.size(), sampleRate);
    }
    if (!o.audio.empty() && mac->soundChip()) {
        mac->soundChip()->catchUp();
        const unsigned sampleRate = AppleSoundChip::kSampleRate;
        const bool stereo = o.headphones && !cdBay;
        if (cdBay ? writeWave16(o.audio, mixedSpeaker, sampleRate)
                  : writeWave(o.audio, speaker, sampleRate, stereo ? 2u : 1u))
            std::printf("wrote %s (%zu samples at %u Hz, %s)\n", o.audio.c_str(),
                        cdBay ? mixedSpeaker.size() : speaker.size() / (stereo ? 2u : 1u),
                        sampleRate,
                        cdBay ? "16-bit, the CD bay mixed in"
                              : stereo ? "8-bit stereo, the sound out jack" : "8-bit");
    }
    std::printf("ran %llu instructions, %.3f s of machine time, PC $%08X\n", executed,
                double(scheduler.now()) / rate, cpu.state().pc);
    if (idle->repeated())
        std::printf("idle loop passes: %llu of those instructions counted without being run\n",
                    idle->repeated());
    if (o.processorSpeed > 1)
        std::printf("EXPERIMENTAL faster processor: %llu instruction(s) at the machine's own "
                    "speed, near I/O\n", pace.nearIo());
    // the stall limit is the emulator giving up, not the machine
    if (mac->machine().hung())
        std::printf("HUNG: an access to $%08X stalled past the emulator's limit; "
                    "nothing after it is a Macintosh's behaviour\n",
                    unsigned(mac->machine().hungAddress()));
    reportCdRoms(cdroms);
    if (EthernetPort* port = mac->ethernet()) std::printf("%s\n", port->summary().c_str());
    if (scsiCable) std::printf("%s\n", scsiCable->summary().c_str());
    if (cable)
        std::printf("CABLE %u: %llu frame(s) put on it, %llu taken from it\n", cable->number(),
                    cable->sent(), cable->received());
    if (router) std::printf("%s\n", router->summary().c_str());
    {
        int travelX = 0, travelY = 0;
        unsigned long long reports = 0;
        if (mac->mouseTravel(travelX, travelY, reports))
            std::printf("mouse: %llu report(s) put on the bus, %d,%d of travel still unreported\n",
                        reports, travelX, travelY);
    }
    // who the host talked to on adb
    if (const unsigned* h = mac->adbHistogram()) {
        std::printf("ADB: %u command(s), the last $%02X;", mac->adbCommands(), mac->adbLastCommand());
        for (unsigned c = 0; c < 256; ++c)
            if (h[c]) std::printf(" $%02X x%u", c, h[c]);
        std::printf("\n");
        const std::string trail = mac->adbTrail();
        if (!trail.empty()) std::printf("ADB: the last commands%s\n", trail.c_str());
    } else if (mac->adbLastCommand() != 0x100u) {
        // a bus whose host is a microcontroller's pin: what devices heard
        std::printf("ADB: %u command(s) on the wire, the last $%02X\n", mac->adbCommands(),
                    mac->adbLastCommand());
    }
    if (!o.pramOut.empty()) {
        // the battery's parameter ram: 20 classic bytes, then 256 extended
        std::vector<uint8_t> out(RealTimeClock::kParameterRamSize + RealTimeClock::kExtendedBytes, 0);
        if (mac->hasBatteryController()) {
            for (unsigned i = 0; i < RealTimeClock::kExtendedBytes; ++i)
                out[RealTimeClock::kParameterRamSize + i] = mac->batteryParameterRam(i);
        } else if (RealTimeClock* rtc = mac->clockChip()) {
            rtc->saveBatteryFile(out.data());
        }
        if (std::FILE* f = std::fopen(o.pramOut.c_str(), "wb")) {
            std::fwrite(out.data(), 1, out.size(), f);
            std::fclose(f);
            std::printf("wrote the parameter RAM to %s\n", o.pramOut.c_str());
        }
    }
    // a drive that takes its id at power-up may have moved
    if (disk) {
        std::printf("DISK took %u command(s), the last $%02X; %u refused, %llu overrun(s)",
                    disk->commandCount(), unsigned(disk->lastCommand()), disk->refusalCount(),
                    disk->overruns());
        std::printf(", %llu ring stall(s), %llu identify (%llu allowing disconnect, %llu extended)",
                    disk->mechanism().stalls(), disk->identifies(), disk->disconnectsAllowed(),
                    disk->extendedMessages());
        std::printf(", %llu selection(s) before the controller was up", disk->earlySelections());
        std::printf(", phase %d, byte %zu of %zu", int(disk->phase()), disk->transferProgress(),
                    disk->transferSize());
        if (!disk->refusedCommand().empty())
            std::printf(", the last refused $%02X (key %X, code $%02X)",
                        unsigned(disk->refusedCommand()[0]), unsigned(disk->refusedSenseKey()),
                        unsigned(disk->refusedSenseCode()));
        std::printf("\n");
    }
    for (const auto& extra : extraDisks) {
        std::printf("DISK at ID %u took %u command(s), the last $%02X; %u refused",
                    extra->deviceId(), extra->commandCount(), unsigned(extra->lastCommand()),
                    extra->refusalCount());
        if (!extra->refusedCommand().empty()) {
            std::printf(", the last refused (key %X, code $%02X):",
                        unsigned(extra->refusedSenseKey()), unsigned(extra->refusedSenseCode()));
            for (uint8_t b : extra->refusedCommand()) std::printf(" %02X", unsigned(b));
        }
        std::printf("\n");
        for (const auto& r : extra->recentCommands()) {
            std::printf("      cdb");
            for (uint8_t b : r.cdb) std::printf(" %02X", unsigned(b));
            std::printf("%s\n", r.refused ? "  REFUSED" : "");
        }
    }
    if (disk && !disk->powered())
        std::printf("DISK now unpowered\n");
    else if (disk && disk->deviceId() != o.diskId)
        std::printf("DISK now at SCSI ID %u\n", disk->deviceId());
    if (!o.bayDiskOut.empty() && mac->bayIdeDisk()) {
        std::string why;
        if (DiskImage::fromBlocks(mac->bayIdeDisk()->blocks(), bayFormat).save(o.bayDiskOut, bayFormat, &why))
            std::printf("wrote the bay IDE disk to %s (%llu sector writes)\n", o.bayDiskOut.c_str(),
                        mac->bayIdeDisk()->writes());
        else
            std::printf("could not write the bay IDE disk to %s: %s\n", o.bayDiskOut.c_str(), why.c_str());
    }
    if (!o.diskOut.empty() && mac->ideDisk()) {
        std::string why;
        if (saveIde(o.diskOut, &why))
            std::printf("wrote the IDE drive to %s (%llu sector writes)\n", o.diskOut.c_str(),
                        mac->ideDisk()->writes());
        else
            std::printf("could not write the IDE drive to %s: %s\n", o.diskOut.c_str(), why.c_str());
    } else if (!o.diskOut.empty() && disk) {
        std::string why;
        if (disk->save(o.diskOut, &why))
            std::printf("wrote the hard disk to %s\n", o.diskOut.c_str());
        else
            std::printf("could not write the hard disk to %s: %s\n", o.diskOut.c_str(), why.c_str());
    }
    if (stepIndex < steps.size())
        std::printf("script: stopped at step %zu of %zu\n", stepIndex + 1, steps.size());
    if (!o.screenshot.empty()) {
        const DisplayFrame frame = mac->display();
        if (writeFrameBitmap(o.screenshot, frame))
            std::printf("wrote %s (%u x %u, %u bit(s) per pixel)\n", o.screenshot.c_str(),
                        frame.width, frame.height, frame.bitsPerPixel);
        else
            std::printf("could not write %s: nothing on the screen\n", o.screenshot.c_str());
    }
    return 0;
}

}  // namespace happymac
