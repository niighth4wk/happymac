// cdrom_attach.hpp - --cdrom: a cd-rom drive on a scsi bus
// references: SCSI-2 (ANSI X3.131-1994) ch. 14

#pragma once

// --cdrom ID:FILE for both runner paths: a drive with a disc in it

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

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

// each drive's opcodes: how often asked, how often refused
inline void reportCdRoms(const std::vector<std::unique_ptr<ScsiCdRom>>& drives) {
    for (const auto& d : drives) {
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
