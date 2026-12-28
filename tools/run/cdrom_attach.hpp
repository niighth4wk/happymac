// cdrom_attach.hpp - --cdrom: a cd-rom drive on a scsi bus
// references: SCSI-2 (ANSI X3.131-1994) ch. 14

#pragma once

// --cdrom ID:FILE for both runner paths: a drive with a disc in it

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "happymac/devices/ide/atapi_cdrom.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_cdrom.hpp"

namespace happymac {

inline bool attachCdRom(ScsiBus& bus,
                        std::vector<std::unique_ptr<ScsiCdRom>>& drives,
                        unsigned id, const std::string& path,
                        const std::string& vendor = ScsiCdRom::kDefaultCdVendor,
                        const std::string& product = ScsiCdRom::kDefaultCdProduct) {
    // `--cdrom ID:` alone: the drive with no disc
    if (path.empty()) {
        drives.push_back(std::make_unique<ScsiCdRom>("cdrom", id));
        drives.back()->setIdentity(vendor, product);
        bus.attach(drives.back().get());
        std::printf("CDROM drive at SCSI ID %u, no disc\n", id);
        return true;
    }
    std::string why;
    auto image = ScsiCdRom::readImage(path, &why);
    if (!image) {
        std::printf("could not attach %s as a CD-ROM: %s\n", path.c_str(),
                    why.c_str());
        return false;
    }
    drives.push_back(std::make_unique<ScsiCdRom>("cdrom", id));
    drives.back()->setIdentity(vendor, product);
    drives.back()->insertMedium(std::move(*image), path);
    bus.attach(drives.back().get());
    std::printf("CDROM %s\n      %zu blocks of %u bytes at SCSI ID %u\n",
                path.c_str(), drives.back()->blocks(),
                drives.back()->blockSize(), id);
    return true;
}

// --cdrom ide:FILE: the bay's drive on a machine that has it on the ide cable
constexpr unsigned kIdeCdRom = ~0u;
inline std::unique_ptr<AtapiCdRom> ideCdRom(const std::string& path) {
    auto drive = std::make_unique<AtapiCdRom>("CD-ROM drive");
    if (path.empty()) {
        std::printf("CDROM drive on the IDE cable, no disc\n");
        return drive;
    }
    std::string why;
    auto image = ScsiCdRom::readImage(path, &why);
    if (!image) {
        std::printf("could not insert %s: %s\n", path.c_str(), why.c_str());
        return nullptr;
    }
    drive->insertMedium(std::move(*image), path);
    std::printf("CDROM %s\n      %zu blocks of %u bytes on the IDE cable\n", path.c_str(), drive->blocks(), drive->blockSize());
    return drive;
}
inline bool cdRomIs(const ScsiCdRom& d, unsigned id) {
    const bool ide = dynamic_cast<const AtapiCdRom*>(&d);
    return id == kIdeCdRom ? ide : !ide && d.deviceId() == id;
}
// a script's `cdrelease`: the release hole, for a drive the machine has locked
inline void releaseCdByHand(const std::vector<std::unique_ptr<ScsiCdRom>>& drives, unsigned id) {
    for (const auto& d : drives) {
        if (!cdRomIs(*d, id) || !d->hasMedium()) continue;
        std::printf("script: released the disc by hand, the drive %s\n", d->removalPrevented() ? "locked" : "not locked");
        d->ejectByHand();
    }
}
// the packets an ide drive took, the latest with how each ended
inline void reportIdeCdRom(const char* what, const AtapiCdRom& cd) {
    if (!cd.packets()) return;
    std::printf("%s took %llu packet(s)%s; the latest:\n", what, cd.packets(), cd.hasMedium() ? "" : ", no disc");
    for (const auto& r : cd.recentPackets()) {
        std::printf("      ");
        for (uint8_t b : r.cdb) std::printf(" %02X", unsigned(b));
        if (r.key || r.code) std::printf("  check: key %X code %02X", unsigned(r.key), unsigned(r.code));
        std::printf("\n");
    }
}

// each drive's opcodes: how often asked, how often refused
inline void reportCdRoms(const std::vector<std::unique_ptr<ScsiCdRom>>& drives) {
    for (const auto& d : drives) {
        if (const auto* ide = dynamic_cast<const AtapiCdRom*>(d.get())) {
            reportIdeCdRom("CDROM on the IDE cable", *ide);
            continue;
        }
        std::printf("CDROM at ID %u: %u command(s)%s, block size %u\n",
                    d->deviceId(), d->commandCount(),
                    d->hasMedium() ? "" : ", no disc", d->blockSize());
        for (const auto& r : d->recent()) {
            std::printf("      cdb");
            for (uint8_t b : r.cdb) std::printf(" %02X", unsigned(b));
            std::printf("%s\n", r.refused ? "  REFUSED" : "");
        }
        for (const auto& [opcode, t] : d->tally())
            std::printf("      $%02X x%u%s\n", unsigned(opcode), t.sent,
                        t.refused ? (" (" + std::to_string(t.refused) +
                                     " refused)").c_str() : "");
    }
}

}  // namespace happymac
