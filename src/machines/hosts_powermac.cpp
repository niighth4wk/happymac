// hosts_powermac.cpp - the power macintoshes behind MachineHost
// references: none; the machine's own header names its sources

#include "machine_hosts.hpp"
#include "happymac/machines/powermac/power_macintosh_5200_host.hpp"
#include "happymac/machines/powermac/power_macintosh_5400_host.hpp"
#include "happymac/machines/powermac/power_macintosh_6100_host.hpp"
#include "happymac/machines/powermac/power_macintosh_7200_host.hpp"
#include "happymac/machines/powermac/power_macintosh_7500_host.hpp"
#include "happymac/machines/powermac/power_macintosh_9500_host.hpp"
#include "happymac/machines/powermac/power_macintosh_g3_host.hpp"
#include "happymac/machines/powermac/powerbook_3400_host.hpp"

namespace happymac {

// one family's machines; nothing for another's kind, rom and card untouched
std::unique_ptr<MachineHost> createPowermacHost(MachineKind kind, RomImage& rom, size_t ramBytes,
    [[maybe_unused]] Experimental experimental, std::vector<uint8_t>& card,
    [[maybe_unused]] unsigned cardSlot, size_t videoRamBytes) {
    switch (kind) {
        // cuda's firmware in card
        case MachineKind::PowerMacintosh6100:
        case MachineKind::PowerMacintosh7100:
        case MachineKind::PowerMacintosh8100:
        case MachineKind::PowerMacintosh6100_66:
        case MachineKind::PowerMacintosh7100_80:
        case MachineKind::PowerMacintosh8100_100:
        case MachineKind::PowerMacintosh8100_110:
        case MachineKind::WorkgroupServer9150_80:
        case MachineKind::WorkgroupServer9150_120:
            return std::make_unique<PowerMacintosh6100Host>(std::move(rom), ramBytes, std::move(card), kind);
        case MachineKind::PowerMacintosh5200_75:
        case MachineKind::PowerMacintosh6200_75:
            return std::make_unique<PowerMacintosh5200Host>(
                std::move(rom), ramBytes, videoRamBytes, std::move(card),
                kind == MachineKind::PowerMacintosh6200_75 ? PowerMacintosh5200::k6200 : PowerMacintosh5200::k5200);
        case MachineKind::PowerMacintosh5260_100:
        case MachineKind::PowerMacintosh5260_120:
            return std::make_unique<PowerMacintosh5260Host>(
                std::move(rom), ramBytes, videoRamBytes, std::move(card),
                kind == MachineKind::PowerMacintosh5260_120 ? PowerMacintosh5260::k5260at120
                                                            : PowerMacintosh5260::k5260at100);
        case MachineKind::PowerMacintosh5400_100:
        case MachineKind::PowerMacintosh5400_120:
            return std::make_unique<PowerMacintosh5400Host>(std::move(rom), ramBytes, std::move(card), kind);
        case MachineKind::PowerMacintosh6400_180:
        case MachineKind::PowerMacintosh6400_200:
        case MachineKind::PowerMacintosh5500_225:
        case MachineKind::PowerMacintosh5500_250:
        case MachineKind::PowerMacintosh6500_225:
        case MachineKind::PowerMacintosh6500_250:
        case MachineKind::PowerMacintosh6500_275:
        case MachineKind::PowerMacintosh6500_300:
            return std::make_unique<PowerMacintosh6400Host>(std::move(rom), ramBytes, std::move(card), kind);
        case MachineKind::PowerMacintosh4400_200:
            return std::make_unique<PowerMacintosh6400Host>(std::move(rom), ramBytes, std::move(card), kind, videoRamBytes);
        // the rom downloads the power management unit's program
        case MachineKind::MacintoshPowerBook3400c_180:
        case MachineKind::MacintoshPowerBook3400c_200:
        case MachineKind::MacintoshPowerBook3400c_240:
            return std::make_unique<PowerBook3400Host>(std::move(rom), ramBytes, kind);
        case MachineKind::MacintoshPowerBookG3:
            return std::make_unique<PowerBookG3Host>(std::move(rom), ramBytes, kind);
        case MachineKind::PowerMacintoshG3_233:
        case MachineKind::PowerMacintoshG3_266:
        case MachineKind::PowerMacintoshG3_300:
        case MachineKind::PowerMacintoshG3_333:
        case MachineKind::PowerMacintoshG3AllInOne_233:
        case MachineKind::PowerMacintoshG3AllInOne_266:
            return std::make_unique<PowerMacintoshG3Host>(std::move(rom), ramBytes, videoRamBytes, std::move(card), kind);
        case MachineKind::PowerMacintosh7200_75:
        case MachineKind::PowerMacintosh7200_90:
            return std::make_unique<PowerMacintosh7200Host>(std::move(rom), ramBytes, videoRamBytes, std::move(card),
                                                            kind);
        case MachineKind::PowerMacintosh9500_120:
        case MachineKind::PowerMacintosh9500_132:
        case MachineKind::PowerMacintosh9500_150:
            return std::make_unique<PowerMacintosh9500Host>(std::move(rom), ramBytes, std::move(card), kind);
        case MachineKind::PowerMacintosh7500_100:
            return std::make_unique<PowerMacintosh7500Host>(std::move(rom), ramBytes, videoRamBytes, std::move(card),
                                                            kind);
        case MachineKind::PowerMacintosh7600_120:
        case MachineKind::PowerMacintosh7600_132:
        case MachineKind::PowerMacintosh8500_120:
        case MachineKind::PowerMacintosh8500_132:
        case MachineKind::PowerMacintosh8500_150:
            return std::make_unique<PowerMacintosh8500Host>(std::move(rom), ramBytes, videoRamBytes, std::move(card),
                                                            kind);
        case MachineKind::PowerMacintosh9500_200:
        case MachineKind::PowerMacintosh9600_200:
        case MachineKind::PowerMacintosh9600_300:
        case MachineKind::PowerMacintosh9600_350:
            return std::make_unique<PowerMacintosh9600Host>(std::move(rom), ramBytes, std::move(card), kind);
        case MachineKind::PowerMacintosh7300_166:
        case MachineKind::PowerMacintosh7300_180:
        case MachineKind::PowerMacintosh7300_200:
        case MachineKind::PowerMacintosh7600_200:
        case MachineKind::PowerMacintosh8500_180:
        case MachineKind::PowerMacintosh8600_200:
        case MachineKind::PowerMacintosh8600_250:
        case MachineKind::PowerMacintosh8600_300:
            return std::make_unique<PowerMacintosh8600Host>(std::move(rom), ramBytes, videoRamBytes, std::move(card),
                                                            kind);
        default:
            return nullptr;
    }
}

}  // namespace happymac
