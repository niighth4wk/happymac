// machine_config.hpp - a machine's folder and its machine.ini
// references: Inside Macintosh Vol II (the clock chip's valid byte); Inside Macintosh V, The Start Manager

#pragma once

// a machine is a folder: machine.ini beside its parameter ram
// the profile says what the model has; this file the user's choices

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QRandomGenerator>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <array>
#include <vector>

#include "happymac/devices/expansion/display_card.hpp"
#include "happymac/devices/scsi/scsi_cdrom.hpp"
#include "happymac/machines/experimental.hpp"
#include "happymac/machines/floppy_bays.hpp"
#include "happymac/machines/machine_profile.hpp"

#include "frontend_common.hpp"

namespace {

// the model list: grouped by family, each with its release year
// a model with no listing or an empty year fails the build
struct ModelListing {
    MachineKind kind;
    const char* category;
    const char* year;
    // false keeps a built model that does not boot out of the list
    bool offered = true;
};

inline constexpr ModelListing kModelListings[] = {
    {MachineKind::Macintosh128K,   "Compact Macintosh",    "1984"},
    {MachineKind::Macintosh512K,   "Compact Macintosh",    "1984"},
    // 1986, from the user; the 512ke has no rom of its own
    {MachineKind::Macintosh512Ke,  "Compact Macintosh",    "1986"},
    {MachineKind::MacintoshPlus,   "Compact Macintosh",    "1986"},
    {MachineKind::MacintoshSE,     "Compact Macintosh",    "1987"},
    {MachineKind::MacintoshSeFdhd, "Compact Macintosh",    "1989"},
    // 1990: the DN and the rom (october 1990)
    {MachineKind::MacintoshClassic, "Compact Macintosh",   "1990"},
    // 1991: the DN and the rom (october 1991)
    {MachineKind::MacintoshClassicII, "Compact Macintosh", "1991"},
    // 1990: the DN and the rom (october 1990)
    {MachineKind::MacintoshLC,     "Macintosh LC family",  "1990"},
    // 1992: the DN and the rom (march 1992)
    {MachineKind::MacintoshLCII,   "Macintosh LC family",  "1992"},
    // 1993: the DN and the rom (february 1993)
    {MachineKind::MacintoshLCIII, "Macintosh LC family", "1993"},
    // 1993: the quadra 605's DN and rom (october 1993)
    {MachineKind::MacintoshLC475, "Macintosh LC family", "1993"},
    // 1994: the lc 575 DN
    {MachineKind::MacintoshLC575, "Macintosh LC family", "1994"},
    // 1994, from the user: the lc 550 replaced the 520
    {MachineKind::MacintoshLC550, "Macintosh LC family", "1994"},
    // 1994: the DN and the rom (july 1994)
    {MachineKind::MacintoshLC630, "Macintosh LC family", "1994"},
    // 1995: the Technical Information sheet and the rom (april 1995)
    {MachineKind::MacintoshLC580, "Macintosh LC family", "1995"},
    // 1993: the Service Module Identification Manual, "Sep 93"
    {MachineKind::MacintoshLC520, "Macintosh LC family", "1993"},
    // 1993: the rom (february 1993); the centris was its own line
    {MachineKind::MacintoshCentris610, "Macintosh Centris family", "1993"},
    {MachineKind::MacintoshCentris650, "Macintosh Centris family", "1993"},
    // 1993: the quadra 840av's DN and rom
    {MachineKind::MacintoshCentris660AV, "Macintosh Centris family", "1993"},
    // 1989, from the user
    {MachineKind::MacintoshSE30,   "Compact Macintosh",    "1989"},
    // categories are apple's product lines, not board designs (the user)
    // 1993: the rom (february 1993)
    {MachineKind::MacintoshColorClassic, "Compact Macintosh", "1993"},
    // 1993, from the user
    {MachineKind::MacintoshColorClassicII, "Compact Macintosh", "1993"},
    // 1989, from the user
    {MachineKind::MacintoshPortable, "Portable Macintosh", "1989"},
    // 1991: the DN and the rom (october 1991)
    {MachineKind::MacintoshPowerBook100, "Portable Macintosh", "1991"},
    // 1991: the DN and the rom (october 1991)
    {MachineKind::MacintoshPowerBook140, "Portable Macintosh", "1991"},
    // 1991: as the powerbook 140
    {MachineKind::MacintoshPowerBook170, "Portable Macintosh", "1991"},
    // 1992: the DN; released 3 august 1992 (the user)
    {MachineKind::MacintoshPowerBook145, "Portable Macintosh", "1992"},
    // 1993, from the user
    {MachineKind::MacintoshPowerBook145B, "Portable Macintosh", "1993"},
    // 1992: the DN and the rom (october 1992)
    {MachineKind::MacintoshPowerBook160, "Portable Macintosh", "1992"},
    // 1992: introduced with the 160 (the user)
    {MachineKind::MacintoshPowerBook180, "Portable Macintosh", "1992"},
    // 1993: its DN
    {MachineKind::MacintoshPowerBook165, "Portable Macintosh", "1993"},
    // 1993, from the user, for both colour models
    {MachineKind::MacintoshPowerBook165c, "Portable Macintosh", "1993"},
    {MachineKind::MacintoshPowerBook180c, "Portable Macintosh", "1993"},
    {MachineKind::MacintoshII,    "Macintosh II family",  "1987"},
    // 1989, from the user: released with the se fdhd
    {MachineKind::MacintoshIIFdhd, "Macintosh II family",  "1989"},
    // 1989: the DN and the rom (september 1989)
    {MachineKind::MacintoshIIci,   "Macintosh II family",  "1989"},
    // 1990: the rom (march 1990) and Technical Note HW 9
    {MachineKind::MacintoshIIfx,   "Macintosh II family",  "1990"},
    // 1988, from the user
    {MachineKind::MacintoshIIx,    "Macintosh II family",  "1988"},
    // 1989, from the user
    {MachineKind::MacintoshIIcx,   "Macintosh II family",  "1989"},
    // 1990: STP's iisi tab and the rom (october 1990)
    {MachineKind::MacintoshIIsi,   "Macintosh II family",  "1990"},
    // 1991: the rom (october 1991)
    {MachineKind::MacintoshQuadra700, "Macintosh Quadra family", "1991"},
    // 1993: Developer Note Number 3, available since march 1993
    {MachineKind::MacintoshQuadra800, "Macintosh Quadra family", "1993"},
    // 1993: their DN, october 1993
    {MachineKind::MacintoshQuadra610, "Macintosh Quadra family", "1993"},
    {MachineKind::MacintoshQuadra650, "Macintosh Quadra family", "1993"},
    // 1993: their DN and the rom (october 1993)
    {MachineKind::MacintoshQuadra605, "Macintosh Quadra family", "1993"},
    // 1994: as the lc 630
    {MachineKind::MacintoshQuadra630, "Macintosh Quadra family", "1994"},
    // 1993: their DN and the rom (july 1993)
    {MachineKind::MacintoshQuadra840AV, "Macintosh Quadra family", "1993"},
    // 1992: the DN and the rom (october 1992)
    {MachineKind::MacintoshIIvx,   "Macintosh II family",  "1992"},
    // 1992: as the iivx
    {MachineKind::MacintoshIIvi,   "Macintosh II family",  "1992"},
    // 1992: as the iivx, the same rom; a performa, not a macintosh ii (the user)
    {MachineKind::MacintoshPerforma600, "Macintosh Performa family", "1992"},
    // 1994: the DN; the first powerpc line
    {MachineKind::PowerMacintosh6100, "Power Macintosh family", "1994"},
    // 1994: the DN; the 7100 and 8100 came out with the 6100
    {MachineKind::PowerMacintosh7100, "Power Macintosh family", "1994"},
    {MachineKind::PowerMacintosh8100, "Power Macintosh family", "1994"},
    // the enhanced models: the DN gives "October-January, 1994-95"; the years per model from the user
    {MachineKind::PowerMacintosh6100_66, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh7100_80, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh8100_100, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh8100_110, "Power Macintosh family", "1994"},
    {MachineKind::WorkgroupServer9150_80, "Workgroup Server family", "1994"},
    {MachineKind::WorkgroupServer9150_120, "Workgroup Server family", "1995"},
    // 1995: its developer note
    {MachineKind::PowerMacintosh5200_75, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh6200_75, "Power Macintosh family", "1995"},
    // 1995: apple's specifications, introduced 8 august 1995
    {MachineKind::PowerMacintosh7200_75, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh7200_90, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh9500_120, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh9500_132, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh7500_100, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh8500_120, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh8500_132, "Power Macintosh family", "1995"},
    {MachineKind::PowerMacintosh8500_150, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh7600_200, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh7300_166, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh7300_180, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh7300_200, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh8500_180, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh8600_200, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh8600_250, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh8600_300, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh9500_150, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh9500_200, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh9600_200, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh9600_300, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh9600_350, "Power Macintosh family", "1997"},
    // 1996: their developer notes
    {MachineKind::PowerMacintosh7600_120, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh7600_132, "Power Macintosh family", "1996"},
    // 1996: apple's specifications, introduced 15 april and 1 october 1996
    {MachineKind::PowerMacintosh5260_100, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh5260_120, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh5400_100, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh5400_120, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh6400_180, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh6400_200, "Power Macintosh family", "1996"},
    {MachineKind::PowerMacintosh5500_225, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh5500_250, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh6500_225, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh6500_250, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh6500_275, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh6500_300, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintosh4400_200, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintoshG3_233, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintoshG3_266, "Power Macintosh family", "1997"},
    {MachineKind::PowerMacintoshG3_300, "Power Macintosh family", "1998"},
    {MachineKind::PowerMacintoshG3_333, "Power Macintosh family", "1998"},
    {MachineKind::PowerMacintoshG3AllInOne_233, "Power Macintosh family", "1998"},
    {MachineKind::PowerMacintoshG3AllInOne_266, "Power Macintosh family", "1998"},
    // other: the twiggy prototype, never sold; 1983, from the user
    {MachineKind::MacintoshTwiggy, "Other", "1983"},
    // the macintosh tv, its own line; 1993, from the user
    {MachineKind::MacintoshTV, "Other", "1993"},
    // experimental, listed last: the quadra 900 on egret's firmware
    // 1991: the rom (october 1991)
    {MachineKind::MacintoshQuadra900, "Experimental", "1991"},
    // 1992: the DN and the rom (may 1992); experimental for caboose
    {MachineKind::MacintoshQuadra950, "Experimental", "1992"},
    // 1992: the DN; experimental for the power manager's mask rom
    {MachineKind::MacintoshPowerBookDuo210, "Experimental", "1992"},
    {MachineKind::MacintoshPowerBookDuo230, "Experimental", "1992"},
    // 1993, from the user
    {MachineKind::MacintoshPowerBookDuo250, "Experimental", "1993"},
    // 1993, from the user
    {MachineKind::MacintoshPowerBookDuo270c, "Experimental", "1993"},
    // 1994: their DN, may 1994
    {MachineKind::MacintoshPowerBookDuo280, "Experimental", "1994"},
    {MachineKind::MacintoshPowerBookDuo280c, "Experimental", "1994"},
    // 1994: its DN; the duo's board, experimental likewise
    {MachineKind::MacintoshPowerBook150, "Experimental", "1994"},
    // 1994: the rom (may 1994) and DN; not offered: they do not boot
    {MachineKind::MacintoshPowerBook520, "Experimental", "1994", false},
    {MachineKind::MacintoshPowerBook520c, "Experimental", "1994", false},
    {MachineKind::MacintoshPowerBook540, "Experimental", "1994", false},
    {MachineKind::MacintoshPowerBook540c, "Experimental", "1994", false},
    // 1995: its DN and rom (august 1995); experimental as the 150
    {MachineKind::MacintoshPowerBook190, "Experimental", "1995"},
    {MachineKind::MacintoshPowerBook190cs, "Experimental", "1995"},
    {MachineKind::MacintoshPowerBook5300, "Experimental", "1995"},
    {MachineKind::MacintoshPowerBook5300cs, "Experimental", "1995"},
    {MachineKind::MacintoshPowerBook5300c, "Experimental", "1995"},
    {MachineKind::MacintoshPowerBook5300ce, "Experimental", "1995"},
    {MachineKind::MacintoshPowerBookDuo2300c, "Experimental", "1995"},
    // october 1996, and 1997 for the 133 MHz models (service source)
    {MachineKind::MacintoshPowerBook1400cs_117, "Experimental", "1996"},
    {MachineKind::MacintoshPowerBook1400c_117, "Experimental", "1996"},
    {MachineKind::MacintoshPowerBook1400cs_133, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBook1400c_133, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBook1400cs_166, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBook1400c_166, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBook3400c_180, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBook3400c_200, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBook3400c_240, "Experimental", "1997"},
    {MachineKind::MacintoshPowerBookG3, "Experimental", "1997"},
};

// the cuda firmware a model's settings name, or null
// 341S0417 (cuda 2.35) on the color classic; 341S0788 (2.37) elsewhere
inline const char* cudaFirmware(MachineKind kind) {
    switch (kind) {
    case MachineKind::MacintoshColorClassic:
        return "341S0417, Cuda 2.35";
    case MachineKind::MacintoshLC475:
    case MachineKind::MacintoshQuadra605:
    case MachineKind::MacintoshLC575:
    case MachineKind::MacintoshLC630:
    case MachineKind::MacintoshQuadra630:
    case MachineKind::MacintoshLC580:
    case MachineKind::MacintoshQuadra840AV:
    case MachineKind::MacintoshCentris660AV:
    case MachineKind::MacintoshLC550:
    case MachineKind::MacintoshLC520:
    case MachineKind::MacintoshColorClassicII:
    case MachineKind::MacintoshTV:
    case MachineKind::PowerMacintosh6100:
    case MachineKind::PowerMacintosh7100:
    case MachineKind::PowerMacintosh8100:
    case MachineKind::PowerMacintosh6100_66:
    case MachineKind::PowerMacintosh7100_80:
    case MachineKind::PowerMacintosh8100_100:
    case MachineKind::PowerMacintosh8100_110:
    case MachineKind::WorkgroupServer9150_80:
    case MachineKind::WorkgroupServer9150_120:
    case MachineKind::PowerMacintosh5200_75:
    case MachineKind::PowerMacintosh6200_75:
    case MachineKind::PowerMacintosh5260_100:
    case MachineKind::PowerMacintosh5260_120:
    case MachineKind::PowerMacintosh7200_75:
    case MachineKind::PowerMacintosh7200_90:
    case MachineKind::PowerMacintosh9500_120:
    case MachineKind::PowerMacintosh9500_132:
    case MachineKind::PowerMacintosh7500_100:
    case MachineKind::PowerMacintosh7600_120:
    case MachineKind::PowerMacintosh7600_132:
    case MachineKind::PowerMacintosh8500_120:
    case MachineKind::PowerMacintosh8500_132:
    case MachineKind::PowerMacintosh8500_150:
    case MachineKind::PowerMacintosh7600_200:
    case MachineKind::PowerMacintosh7300_166:
    case MachineKind::PowerMacintosh7300_180:
    case MachineKind::PowerMacintosh7300_200:
    case MachineKind::PowerMacintosh8500_180:
    case MachineKind::PowerMacintosh8600_200:
    case MachineKind::PowerMacintosh8600_250:
    case MachineKind::PowerMacintosh8600_300:
    case MachineKind::PowerMacintosh9500_150:
    case MachineKind::PowerMacintosh9500_200:
    case MachineKind::PowerMacintosh9600_200:
    case MachineKind::PowerMacintosh9600_300:
    case MachineKind::PowerMacintosh9600_350:
    case MachineKind::PowerMacintosh5400_100:
    case MachineKind::PowerMacintosh5400_120:
    case MachineKind::PowerMacintosh6400_180:
    case MachineKind::PowerMacintosh6400_200:
    case MachineKind::PowerMacintosh5500_225:
    case MachineKind::PowerMacintosh5500_250:
    case MachineKind::PowerMacintosh6500_225:
    case MachineKind::PowerMacintosh6500_250:
    case MachineKind::PowerMacintosh6500_275:
    case MachineKind::PowerMacintosh6500_300:
    case MachineKind::PowerMacintosh4400_200:
        return "341S0788, Cuda 2.37";
    // its firmware reads the dimms' presence eeproms (gossamer schematic sheet 16)
    case MachineKind::PowerMacintoshG3_233:
    case MachineKind::PowerMacintoshG3_266:
    case MachineKind::PowerMacintoshG3_300:
    case MachineKind::PowerMacintoshG3_333:
    case MachineKind::PowerMacintoshG3AllInOne_233:
    case MachineKind::PowerMacintoshG3AllInOne_266:
        return "341S0060, Cuda 2.40";
    default:
        return nullptr;
    }
}

constexpr bool everyModelHasAYear() {
    for (const happymac::MachineProfile& p : happymac::kMachineProfiles) {
        bool listed = false;
        for (const ModelListing& m : kModelListings)
            if (m.kind == p.kind) listed = m.year != nullptr && m.year[0] != '\0';
        if (!listed) return false;
    }
    return true;
}
static_assert(everyModelHasAYear(),
              "ERROR! MachineProfile must require a kModelListings entry containing a release year.");

// --- one model sold at several processor speeds ---

// one entry in the lists; each speed is still a machine of its own
struct SpeedFamily {
    struct Speed {
        MachineKind kind;
        unsigned mhz;  // as sold; slowest first
    };
    const char* name;
    std::vector<Speed> speeds;
};

inline const std::vector<SpeedFamily>& speedFamilies() {
    static const std::vector<SpeedFamily> kFamilies = {
        {"Power Macintosh 6100", {{MachineKind::PowerMacintosh6100, 60}, {MachineKind::PowerMacintosh6100_66, 66}}},
        {"Power Macintosh 7100", {{MachineKind::PowerMacintosh7100, 66}, {MachineKind::PowerMacintosh7100_80, 80}}},
        {"Power Macintosh 8100", {{MachineKind::PowerMacintosh8100, 80}, {MachineKind::PowerMacintosh8100_100, 100},
                                  {MachineKind::PowerMacintosh8100_110, 110}}},
        {"Workgroup Server 9150", {{MachineKind::WorkgroupServer9150_80, 80},
                                   {MachineKind::WorkgroupServer9150_120, 120}}},
        {"Power Macintosh 7200", {{MachineKind::PowerMacintosh7200_75, 75}, {MachineKind::PowerMacintosh7200_90, 90}}},
        {"Power Macintosh 7600", {{MachineKind::PowerMacintosh7600_120, 120},
                                  {MachineKind::PowerMacintosh7600_132, 132}, {MachineKind::PowerMacintosh7600_200, 200}}},
        {"Power Macintosh 7300", {{MachineKind::PowerMacintosh7300_166, 166}, {MachineKind::PowerMacintosh7300_180, 180},
                                  {MachineKind::PowerMacintosh7300_200, 200}}},
        {"Power Macintosh 8500", {{MachineKind::PowerMacintosh8500_120, 120}, {MachineKind::PowerMacintosh8500_132, 132},
                                  {MachineKind::PowerMacintosh8500_150, 150}, {MachineKind::PowerMacintosh8500_180, 180}}},
        {"Power Macintosh 9500", {{MachineKind::PowerMacintosh9500_120, 120},
                                  {MachineKind::PowerMacintosh9500_132, 132}, {MachineKind::PowerMacintosh9500_150, 150},
                                  {MachineKind::PowerMacintosh9500_200, 200}}},
        {"Power Macintosh 8600", {{MachineKind::PowerMacintosh8600_200, 200}, {MachineKind::PowerMacintosh8600_250, 250},
                                  {MachineKind::PowerMacintosh8600_300, 300}}},
        {"Power Macintosh 9600", {{MachineKind::PowerMacintosh9600_200, 200}, {MachineKind::PowerMacintosh9600_300, 300},
                                  {MachineKind::PowerMacintosh9600_350, 350}}},
        {"Power Macintosh 5260", {{MachineKind::PowerMacintosh5260_100, 100},
                                  {MachineKind::PowerMacintosh5260_120, 120}}},
        {"Power Macintosh 5400", {{MachineKind::PowerMacintosh5400_100, 100},
                                  {MachineKind::PowerMacintosh5400_120, 120}}},
        {"Power Macintosh 6400", {{MachineKind::PowerMacintosh6400_180, 180},
                                  {MachineKind::PowerMacintosh6400_200, 200}}},
        {"Power Macintosh 5500", {{MachineKind::PowerMacintosh5500_225, 225},
                                  {MachineKind::PowerMacintosh5500_250, 250}}},
        {"Power Macintosh 6500", {{MachineKind::PowerMacintosh6500_225, 225}, {MachineKind::PowerMacintosh6500_250, 250},
                                  {MachineKind::PowerMacintosh6500_275, 275}, {MachineKind::PowerMacintosh6500_300, 300}}},
        {"Power Macintosh G3", {{MachineKind::PowerMacintoshG3_233, 233}, {MachineKind::PowerMacintoshG3_266, 266},
                                {MachineKind::PowerMacintoshG3_300, 300}, {MachineKind::PowerMacintoshG3_333, 333}}},
        {"Power Macintosh G3 All-in-one", {{MachineKind::PowerMacintoshG3AllInOne_233, 233},
                                           {MachineKind::PowerMacintoshG3AllInOne_266, 266}}},
        {"Macintosh PowerBook 1400cs", {{MachineKind::MacintoshPowerBook1400cs_117, 117},
                                        {MachineKind::MacintoshPowerBook1400cs_133, 133},
                                        {MachineKind::MacintoshPowerBook1400cs_166, 166}}},
        {"Macintosh PowerBook 1400c", {{MachineKind::MacintoshPowerBook1400c_117, 117},
                                       {MachineKind::MacintoshPowerBook1400c_133, 133},
                                       {MachineKind::MacintoshPowerBook1400c_166, 166}}},
        {"Macintosh PowerBook 3400c", {{MachineKind::MacintoshPowerBook3400c_180, 180},
                                       {MachineKind::MacintoshPowerBook3400c_200, 200},
                                       {MachineKind::MacintoshPowerBook3400c_240, 240}}},
    };
    return kFamilies;
}

// the family this model is a speed of, or null
inline const SpeedFamily* speedFamily(MachineKind kind) {
    for (const SpeedFamily& f : speedFamilies())
        for (const SpeedFamily::Speed& s : f.speeds)
            if (s.kind == kind) return &f;
    return nullptr;
}
inline const SpeedFamily* speedFamily(const QString& modelId) {
    const MachineProfile* p = happymac::profileForId(modelId.toStdString());
    return p ? speedFamily(p->kind) : nullptr;
}
// the model itself, or another speed of it
inline bool sameModelLine(const QString& a, const QString& b) {
    return a == b || (speedFamily(a) != nullptr && speedFamily(a) == speedFamily(b));
}
// the slowest speed stands for the family in a list
inline bool listedAsAnotherSpeed(MachineKind kind) {
    const SpeedFamily* f = speedFamily(kind);
    return f && f->speeds.front().kind != kind;
}

// "(1987) Macintosh II"; experimental models under their own heading
inline QString modelLabel(const MachineProfile& p, const char* name = nullptr) {
    QString label = QString::fromLatin1(name ? name : p.name);
    for (const ModelListing& m : kModelListings)
        if (m.kind == p.kind && m.year[0] != '\0')
            label = QString("(%1) %2").arg(QString::fromLatin1(m.year), label);
    return label;
}

// the model's category in the listings, or empty
inline QString modelCategory(MachineKind kind) {
    for (const ModelListing& m : kModelListings)
        if (m.kind == kind) return QString::fromLatin1(m.category);
    return QString();
}

// every category once, in listing order
inline QStringList modelCategories() {
    QStringList out;
    for (const ModelListing& m : kModelListings)
        if (!out.contains(QString::fromLatin1(m.category)))
            out << QString::fromLatin1(m.category);
    return out;
}

inline QString ramLabel(size_t bytes) {
    if (bytes >= 1024u * 1024u && bytes % (1024u * 1024u) == 0)
        return QString("%1 MB").arg(bytes / (1024u * 1024u));
    if (bytes >= 1024u * 1024u)
        return QString("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    return QString("%1 KB").arg(bytes / 1024u);
}

struct MachineConfig {
    // scsi ids a disk can take; 7 is the macintosh
    static constexpr int kScsiIds = 7;
    // the memory override's largest: 64 GB
    static constexpr unsigned long long kOverrideMaxMegabytes = 64ull * 1024;
    static constexpr const char* kFileName = "machine.ini";
    static constexpr const char* kLockName = "machine.lock";
    // the manager asks a running machine to open its settings with this file
    static constexpr const char* kSettingsRequestName = "settings.request";
    static constexpr const char* kFrontRequestName = "front.request";
    static constexpr const char* kParameterRamName = "parameter-ram.bin";

    QString folder;  // absolute path of the machine's folder
    QString name;

    // --- machine ---
    static constexpr const char* kDefaultModel = "plus";
    QString model = QString::fromLatin1(kDefaultModel);
    QString rom;  // the machine's rom image; required to start
    QString declarationRom;  // the video card's rom, where video is not on the board
    // nubus slot -> the declaration rom of the video card there
    QMap<unsigned, QString> slotCards;
    // the pds card's declaration rom, or empty; and its station address
    // 00:05:02 and three random bytes, made once (the user); also the board's
    QString pdsCard;
    // the colour panel's declaration rom (165c, 180c); required
    QString panelRom;
    // the duo dock's rom, or empty; its vram simm and 68882
    QString dock;
    bool dockVramSimm = false;
    // the vram expansion card's rom, or empty; its simms and its monitor
    QString vramCard;
    bool vramCardSimms = false;
    QString vramCardMonitor;
    bool dockFpu = false;
    QString ethernetAddress;
    // the pds card's own address when the board has an ethernet port too
    QString pdsEthernetAddress;
    // the ethernet cable: 1 to kLoopbackCables, or 0 for none
    unsigned ethernetCable = 1;
    // the cable routed to this computer's network (tcp/ip), and the /24 it gives the macs
    bool hostNetwork = false;
    QString hostNetworkAddress = "10.0.2.0";
    unsigned long long ramBytes = 0;  // 0: the model's default
    bool fpuCard = false;  // an MC68882 card, where offered
    bool parity = false;   // the parity chip and 9-bit simms, where offered
    bool cacheSimm = false; // the l2 cache simm, where offered
    QString videoInput;     // "", "bars", "pal-bars", "file" or "camera"
    QString videoInputFile;                          // a picture or a movie
    QString videoInputCamera, videoInputCameraName;  // the system's id for it, and its name
    bool videoInputPal = false;                      // a file's or camera's signal
    bool television = false; // one on the video output
    bool pagedMmu = false; // an MC68851 in the ii's amu socket
    // the clock: from the host at each start, or kept as its offset from it
    bool clockFromHost = true;
    long long clockOffset = 0;  // machine minus host, seconds
    // the macintosh epoch, 1904, in unix seconds
    static constexpr long long kMacEpochInUnixSeconds = -2082844800LL;
    // the host's local date and time as clock seconds since 1904
    static long long hostClockSeconds() {
        const QDateTime now = QDateTime::currentDateTime();
        const QDateTime asUtc(now.date(), now.time(), QTimeZone::utc());
        return asUtc.toSecsSinceEpoch() - kMacEpochInUnixSeconds;
    }
    bool lc040 = false;  // an MC68LC040, where offered
    bool ethernetFitted = true;  // the board's ethernet, where optional
    bool videoCard = false;  // the optional external video card
    bool avCard = false;     // a power macintosh g3's audio/video card
    bool commSlotEthernet = false;  // an ethernet card in the comm slot
    bool modemEthernet = false;     // the ethernet and modem card in a powerbook's expansion slot
    unsigned long long videoRamBytes = 0;  // vram fitted in simms; 0: soldered only
    QString monitor;  // a profile monitor's name; empty: the first
    int brightness = 255;  // a backlit panel's slider, 0-255
    bool powerAdapter = false;  // a powerbook's charger plugged in
    bool headphones = false;  // a plug in the sound out jack
    // the scsi cable: 1 to kCables, or 0; and the hdi-30 disk adapter
    unsigned scsiCable = 0;
    // the serial ports' cables: 1 to kCables, or 0
    unsigned modemCable = 0, printerCable = 0;
    bool scsiDiskAdapter = false;

    // --- floppy drives ---
    QString floppy;             // image in the internal drive
    // write protected by default, the user's choice; old files read as off
    bool floppyReadOnly = true;

    // --- the extra floppy positions: drive kind, disk and tab ---
    static constexpr int kFloppyBays = 2;
    std::array<QString, kFloppyBays> floppyBayKind;
    std::array<QString, kFloppyBays> floppyBayDisk;
    std::array<bool, kFloppyBays> floppyBayReadOnly = [] {
        std::array<bool, kFloppyBays> on;
        on.fill(true);  // protected by default, as the internal drive
        return on;
    }();

    // --- hard disks ---
    std::array<QString, kScsiIds> hardDisks;
    // true: the disk is on the external bus; one id space
    std::array<bool, kScsiIds> hardDiskExternal{};
    // the internal ide drive's image (powerbook 150)
    QString ideDisk;
    // read-only: the file is never written back; the drive is not told
    std::array<bool, kScsiIds> hardDiskReadOnly{};
    // scsi disks ready at power-on, skipping the spin-up
    bool instantDisks = false;
    bool ideReadOnly = false;
    // cd-rom drives: external at an id, or the bay's internal one
    struct CdRomDrive {
        int id = 3;
        bool internal = false;
        QString disc;  // the disc in the drive; empty: none
        // what the drive answers INQUIRY with: vendor and product
        QString vendor = QString::fromLatin1(ScsiCdRom::kDefaultCdVendor);
        QString product = QString::fromLatin1(ScsiCdRom::kDefaultCdProduct);
        // the same drive, the disc aside
        bool sameDrive(const CdRomDrive& o) const {
            return id == o.id && internal == o.internal && vendor == o.vendor && product == o.product;
        }
        bool operator==(const CdRomDrive&) const = default;
    };
    std::vector<CdRomDrive> cdromDrives;
    // whether a drive is in the bay
    bool inBay(const CdRomDrive& d) const { return d.internal && profile().hasCdRom; }
    // the bay's drive on the ide cable takes no scsi id
    bool onIde(const CdRomDrive& d) const { return inBay(d) && profile().ideCdRom(); }
    bool sameCdRomDrives(const MachineConfig& o) const {
        if (cdromDrives.size() != o.cdromDrives.size()) return false;
        for (size_t i = 0; i < cdromDrives.size(); ++i)
            if (!cdromDrives[i].sameDrive(o.cdromDrives[i])) return false;
        return true;
    }
    // the startup disk: unset, first found, or a scsi id
    static constexpr int kStartupAsTheMacChose = -2;
    static constexpr int kStartupFirstFound = -1;
    int startupDevice = kStartupAsTheMacChose;

    // --- extra ---
    unsigned long long stopAfterInstructions = 0;   // 0: never
    // faster than real time; see MainWindow::turboChanged
    bool turbo = false;
    QString parameterRamFile;  // empty: the machine's folder
    bool debugLogging = false;
    bool consoleOnStart = false;
    bool closeOnShutDown = true;  // where the machine switches itself off
    bool modemPortDebugger = true;  // the console's debugger host on the modem port
    // the window: its scale (1x to 5x in half steps) and filter
    double viewScale = 1.0;
    bool viewSmooth = true;  // linear unless chosen otherwise
    QString screenshotFolder;  // the last screenshot's folder; empty: none yet

    // --- experimental ---
    bool memoryOverride = false;
    unsigned long long overrideMegabytes = 0;
    bool displayCard = false;
    unsigned displayCardWidth = 1024;
    unsigned displayCardHeight = 768;
    // 0: the highest free slot
    unsigned displayCardSlot = 0;
    // false: the card is the machine's only screen
    bool displayCardExternal = false;
    bool fasterProcessor = false;
    // the faster processor's multiplier
    unsigned processorMultiplier = 2;
    // a powerpc 603, 604 or 750's; no other machine has it
    bool estimatedTiming = false;
    // the faster processor's translated blocks (a powerpc machine's); they change no result
    bool translatedBlocks = true;
    static constexpr unsigned kMinProcessorMultiplier = 2;
    static constexpr unsigned kMaxProcessorMultiplier = 16;
    unsigned effectiveProcessorMultiplier() const {
        return fasterProcessor ? processorMultiplier : 1;
    }

    QString iniPath() const { return folder + "/" + kFileName; }

    // the screenshot folder: the last one, or screenshots/ in the folder
    QString screenshotStart() const {
        if (!screenshotFolder.isEmpty() && QDir(screenshotFolder).exists()) return screenshotFolder;
        const QString made = folder + "/screenshots";
        QDir().mkpath(made);
        return made;
    }
    // remember the screenshot folder, writing only that key
    void rememberScreenshotFolder(const QString& dir) {
        screenshotFolder = dir;
        QSettings s(iniPath(), QSettings::IniFormat);
        s.setValue("Extra/screenshotFolder", dir);
    }
    QString lockPath() const { return folder + "/" + kLockName; }

    // the drive in extra position i, or as the machine shipped
    happymac::FloppyKind bayKind(int i) const {
        const auto& bays = happymac::floppyBaysFor(profile().kind);
        if (i < 0 || size_t(i) >= bays.size()) return happymac::FloppyKind::None;
        if (floppyBayKind[i].isEmpty()) return bays[size_t(i)].asShipped;
        const happymac::FloppyKind k = happymac::floppyKindFromName(floppyBayKind[i].toStdString());
        return bays[size_t(i)].takes(k) ? k : bays[size_t(i)].asShipped;
    }
    std::array<happymac::FloppyKind, kFloppyBays> bayKinds() const {
        std::array<happymac::FloppyKind, kFloppyBays> out{};
        for (int i = 0; i < kFloppyBays; ++i) out[size_t(i)] = bayKind(i);
        return out;
    }

    const MachineProfile& profile() const {
        const MachineProfile* p = happymac::profileForId(model.toStdString());
        return p ? *p : *happymac::profileForId(kDefaultModel);
    }

    // the battery: one parameter ram file per machine (IM II, the valid byte)
    QString parameterRamPath() const {
        return parameterRamFile.isEmpty()
                   ? folder + "/" + kParameterRamName
                   : parameterRamFile;
    }

    // the memory to build: a size the model never had needs the override
    size_t effectiveRam() const {
        const MachineProfile& p = profile();
        if (memoryOverride && overrideMegabytes > 0)
            return static_cast<size_t>(overrideMegabytes * 1024ull * 1024ull);
        if (ramBytes != 0 && p.supportsRamSize(static_cast<size_t>(ramBytes)))
            return static_cast<size_t>(ramBytes);
        return p.defaultRam;
    }

    happymac::Experimental experimental() const {
        happymac::Experimental e;
        e.memoryOverride = memoryOverride;
        e.displayCard = displayCard;
        e.fasterProcessor = fasterProcessor;
        e.estimatedTiming = estimatedTiming && happymac::offersEstimatedTiming(profile());
        return e;
    }

    // the display card's slot, or 0
    unsigned effectiveDisplayCardSlot() const {
        if (!displayCard) return 0;
        const MachineProfile& p = profile();
        const QMap<unsigned, QString> taken = effectiveSlotCards();
        for (unsigned i = 0; i < p.nuBusCardSlotCount; ++i)
            if (p.nuBusCardSlots[i] == displayCardSlot && !taken.contains(displayCardSlot))
                return displayCardSlot;
        for (unsigned i = p.nuBusCardSlotCount; i-- > 0;)
            if (!taken.contains(p.nuBusCardSlots[i])) return p.nuBusCardSlots[i];
        return 0;
    }

    // the display card as the only screen: no slot $9 card, no monitor
    bool displayCardIsScreen() const {
        return effectiveDisplayCardSlot() != 0 && !displayCardExternal;
    }
    // whether the machine's own video is a slot $9 card
    bool videoCardInSlot9() const {
        const MachineProfile& p = profile();
        return !p.videoOnLogicBoard && !p.egretRom && !p.powerManagerRom;
    }

    // no defaults: the owner supplies the rom
    QString romPath() const { return rom; }
    QString declarationRomPath() const { return declarationRom; }

    // the pds card, where the model has the slot
    QString effectivePdsCard() const { return profile().pdsCardOption ? pdsCard : QString(); }
    // the colour panel's rom, where the model has the panel
    QString effectivePanelRom() const { return profile().panelDeclarationRom ? panelRom : QString(); }
    // the duo dock's rom, where the model docks
    QString effectiveDock() const { return profile().dockOption ? dock : QString(); }
    QString effectiveVramCard() const { return profile().vramExpansionCard ? vramCard : QString(); }
    const Monitor* effectiveVramCardMonitor() const {
        for (const Monitor* m : happymac::kHpvMonitors)
            if (vramCardMonitor == QString::fromLatin1(m->name)) return m;
        return happymac::kHpvMonitors[0];
    }
    bool effectiveDockVramSimm() const { return !effectiveDock().isEmpty() && dockVramSimm; }
    bool effectiveDockFpu() const { return !effectiveDock().isEmpty() && dockFpu; }
    // the board's ethernet: always where built in, else as set
    bool boardEthernet() const {
        return (profile().builtInEthernet && (!profile().optionalEthernet || ethernetFitted)) ||
               commSlotCard();
    }
    // a comm slot ethernet card counts as the board's
    bool commSlotCard() const { return profile().commSlotEthernet && (commSlotEthernet || modemCard()); }
    bool modemCard() const { return profile().takesModemEthernet() && modemEthernet; }
    // an ethernet port on the board or a card
    bool hasEthernet() const { return boardEthernet() || !effectivePdsCard().isEmpty(); }
    // a new station address: 00:05:02 and three random bytes
    // built in: apple's 08:00:07, which the 7.5.2 driver requires
    static QString newEthernetAddress(bool builtIn = false) {
        return newEthernetAddressWith(builtIn ? "08:00:07" : "00:05:02");
    }
    // an ethertalk nb card: 3com's 02:60:8C, as dumped cards carry
    static QString newNuBusCardEthernetAddress() { return newEthernetAddressWith("02:60:8C"); }
    static QString newEthernetAddressWith(const char* prefix) {
        const quint32 r = QRandomGenerator::system()->generate();
        return (QString::fromLatin1(prefix) + ":%1:%2:%3")
            .arg((r >> 16) & 0xFF, 2, 16, QChar('0'))
            .arg((r >> 8) & 0xFF, 2, 16, QChar('0'))
            .arg(r & 0xFF, 2, 16, QChar('0'))
            .toUpper();
    }
    // ethernetAddress as six bytes; false if malformed
    bool ethernetAddressBytes(std::array<uint8_t, 6>& out) const { return addressBytes(ethernetAddress, out); }
    static bool addressBytes(const QString& text, std::array<uint8_t, 6>& out) {
        const QStringList parts = text.split(':');
        if (parts.size() != 6) return false;
        for (int i = 0; i < 6; ++i) {
            bool ok = false;
            const uint v = parts[i].toUInt(&ok, 16);
            if (!ok || parts[i].size() != 2 || v > 0xFF) return false;
            out[size_t(i)] = uint8_t(v);
        }
        return true;
    }

    // the ini key of a nubus slot's card
    static QString slotKey(unsigned slot) {
        return QStringLiteral("Slots/card%1").arg(slot, 1, 16).toUpper();
    }
    // the cards to fit: offered slots with a rom chosen
    static constexpr unsigned kFirstPciSlot = 0xA, kLastSlot = 0xF;
    // a pci slot's name on the board: A1, B1, C1, D2, E2, F2
    static QString pciSlotName(unsigned slot) {
        return QString(QChar('A' + int(slot - kFirstPciSlot))) + (slot - kFirstPciSlot < 3 ? "1" : "2");
    }
    QMap<unsigned, QString> effectiveSlotCards() const {
        QMap<unsigned, QString> out;
        const MachineProfile& p = profile();
        for (unsigned i = 0; i < p.nuBusCardSlotCount; ++i) {
            const unsigned slot = p.nuBusCardSlots[i];
            if (!slotCards.value(slot).isEmpty()) out[slot] = slotCards.value(slot);
        }
        for (unsigned slot = kFirstPciSlot; slot < kFirstPciSlot + p.pciSlotCount; ++slot)
            if (!slotCards.value(slot).isEmpty()) out[slot] = slotCards.value(slot);
        return out;
    }

    static bool exists(const QString& folder) {
        return QFileInfo::exists(folder + "/" + kFileName);
    }

    bool load(const QString& from, QString* why = nullptr) {
        folder = QDir(from).absolutePath();
        if (!exists(folder)) {
            if (why) *why = QString("%1 has no %2").arg(folder, kFileName);
            return false;
        }
        QSettings s(iniPath(), QSettings::IniFormat);
        name = s.value("Machine/name", QFileInfo(folder).fileName()).toString();
        model = s.value("Machine/model", kDefaultModel).toString();
        rom = s.value("Machine/rom").toString();
        declarationRom = s.value("Machine/declarationRom").toString();
        slotCards.clear();
        for (unsigned slot = 0x9; slot <= kLastSlot; ++slot) {
            const QString rom = s.value(slotKey(slot)).toString();
            if (!rom.isEmpty()) slotCards[slot] = rom;
        }
        pdsCard = s.value("Machine/pdsCard").toString();
        panelRom = s.value("Machine/panelRom").toString();
        dock = s.value("Machine/dock").toString();
        dockVramSimm = s.value("Machine/dockVramSimm", false).toBool();
        vramCard = s.value("Machine/vramCard").toString();
        vramCardSimms = s.value("Machine/vramCardSimms", false).toBool();
        vramCardMonitor = s.value("Machine/vramCardMonitor").toString();
        dockFpu = s.value("Machine/dockFpu", false).toBool();
        ethernetAddress = s.value("Machine/ethernetAddress").toString();
        pdsEthernetAddress = s.value("Machine/pdsEthernetAddress").toString();
        ethernetCable = s.value("Machine/ethernetCable", 1).toUInt();
        hostNetwork = s.value("Machine/hostNetwork", false).toBool();
        hostNetworkAddress = s.value("Machine/hostNetworkAddress", "10.0.2.0").toString();
        ramBytes = s.value("Machine/ramBytes", 0).toULongLong();
        fpuCard = s.value("Machine/fpuCard", false).toBool();
        parity = s.value("Machine/parity", false).toBool();
        cacheSimm = s.value("Machine/cacheSimm", profile().cacheSimmStandard).toBool();
        videoInput = s.value("Machine/videoInput").toString();
        videoInputFile = s.value("Machine/videoInputFile").toString();
        videoInputCamera = s.value("Machine/videoInputCamera").toString();
        videoInputCameraName = s.value("Machine/videoInputCameraName").toString();
        videoInputPal = s.value("Machine/videoInputPal", false).toBool();
        television = s.value("Machine/television", false).toBool();
        pagedMmu = s.value("Machine/pmmu", false).toBool();
        clockFromHost = s.value("Machine/clockFromHost", true).toBool();
        clockOffset = s.value("Machine/clockOffset", 0).toLongLong();
        lc040 = s.value("Machine/lc040", false).toBool();
        ethernetFitted = s.value("Machine/ethernetFitted", true).toBool();
        videoCard = s.value("Machine/videoCard", false).toBool();
        avCard = s.value("Machine/avCard", false).toBool();
        commSlotEthernet = s.value("Machine/commSlotEthernet", false).toBool();
        modemEthernet = s.value("Machine/modemEthernet", false).toBool();
        videoRamBytes = s.value("Machine/videoRamBytes", 0).toULongLong();
        monitor = s.value("Machine/monitor").toString();
        brightness = s.value("Machine/brightness", 255).toInt();
        powerAdapter = s.value("Machine/powerAdapter", false).toBool();
        headphones = s.value("Machine/headphones", false).toBool();
        scsiCable = s.value("Machine/scsiCable", 0).toUInt();
        modemCable = s.value("Machine/modemCable", 0).toUInt();
        printerCable = s.value("Machine/printerCable", 0).toUInt();
        scsiDiskAdapter = s.value("Machine/scsiDiskAdapter", false).toBool();
        floppy = s.value("Floppy/internal").toString();
        floppyReadOnly = s.value("Floppy/readOnly", false).toBool();
        for (int i = 0; i < kFloppyBays; ++i) {
            floppyBayKind[i] = s.value(QString("Floppy/bay%1Drive").arg(i + 1)).toString();
            floppyBayDisk[i] = s.value(QString("Floppy/bay%1Disk").arg(i + 1)).toString();
            floppyBayReadOnly[i] = s.value(QString("Floppy/bay%1ReadOnly").arg(i + 1), false).toBool();
        }
        for (int id = 0; id < kScsiIds; ++id)
            hardDisks[id] = s.value(QString("HardDisks/id%1").arg(id)).toString();
        for (int id = 0; id < kScsiIds; ++id)
            hardDiskExternal[id] = s.value(QString("HardDisks/external%1").arg(id), false).toBool();
        ideDisk = s.value("HardDisks/ide").toString();
        for (int id = 0; id < kScsiIds; ++id)
            hardDiskReadOnly[id] = s.value(QString("HardDisks/readOnly%1").arg(id), false).toBool();
        ideReadOnly = s.value("HardDisks/ideReadOnly", false).toBool();
        instantDisks = s.value("HardDisks/instant", false).toBool();
        cdromDrives.clear();
        if (s.contains("CdRom/drives")) {
            const int n = std::clamp(s.value("CdRom/drives", 0).toInt(), 0, kScsiIds);
            for (int i = 1; i <= n; ++i) {
                CdRomDrive d;
                const QString key = QString("CdRom/drive%1").arg(i);
                d.id = s.value(key + "Id", 3).toInt();
                if (d.id < 0 || d.id >= kScsiIds) continue;
                d.internal = s.value(key + "Internal", false).toBool();
                d.disc = s.value(key + "Disc").toString();
                d.vendor = s.value(key + "Vendor", d.vendor).toString().left(8);
                d.product = s.value(key + "Product", d.product).toString().left(16);
                cdromDrives.push_back(d);
            }
        } else if (s.value("CdRom/fitted", false).toBool()) {
            // an old file's one cd drive was the bay's
            CdRomDrive d;
            d.id = s.value("CdRom/id", 3).toInt();
            if (d.id < 0 || d.id >= kScsiIds) d.id = 3;
            d.internal = profile().hasCdRom;
            d.disc = s.value("CdRom/disc").toString();
            d.vendor = s.value("CdRom/vendor", d.vendor).toString().left(8);
            d.product = s.value("CdRom/product", d.product).toString().left(16);
            cdromDrives.push_back(d);
        }
        {
            const QString startup = s.value("HardDisks/startup").toString();
            bool isId = false;
            const int id = startup.toInt(&isId);
            startupDevice = startup == "first" ? kStartupFirstFound
                          : isId && id >= 0 && id < kScsiIds ? id
                          : kStartupAsTheMacChose;
        }
        stopAfterInstructions = s.value("Extra/stopAfterInstructions", 0).toULongLong();
        turbo = s.value("Extra/turbo", false).toBool();
        parameterRamFile = s.value("Extra/parameterRamFile").toString();
        debugLogging = s.value("Extra/debugLogging", false).toBool();
        consoleOnStart = s.value("Extra/consoleOnStart", false).toBool();
        closeOnShutDown = s.value("Extra/closeOnShutDown", true).toBool();
        modemPortDebugger = s.value("Extra/modemPortDebugger", true).toBool();
        // a half step from 1x to 5x; anything else is 1x
        viewScale = s.value("View/scale", 1.0).toDouble();
        if (!(viewScale >= 1.0 && viewScale <= 5.0) || viewScale * 2 != int(viewScale * 2))
            viewScale = 1.0;
        viewSmooth = s.value("View/smooth", true).toBool();
        screenshotFolder = s.value("Extra/screenshotFolder").toString();
        memoryOverride = s.value("Experimental/memoryOverride", false).toBool();
        overrideMegabytes = s.value("Experimental/overrideMegabytes", 0).toULongLong();
        if (overrideMegabytes > kOverrideMaxMegabytes)
            overrideMegabytes = kOverrideMaxMegabytes;
        displayCard = s.value("Experimental/displayCard", false).toBool();
        displayCardWidth = happymac::HappyMacDisplayCard::clampSide(
            s.value("Experimental/displayCardWidth", displayCardWidth).toUInt());
        displayCardHeight = happymac::HappyMacDisplayCard::clampSide(
            s.value("Experimental/displayCardHeight", displayCardHeight).toUInt());
        displayCardSlot = s.value("Experimental/displayCardSlot", 0).toUInt();
        displayCardExternal = s.value("Experimental/displayCardExternal", false).toBool();
        fasterProcessor = s.value("Experimental/fasterProcessor", false).toBool();
        estimatedTiming = s.value("Experimental/estimatedTiming", false).toBool();
        processorMultiplier = std::clamp(
            s.value("Experimental/processorMultiplier", processorMultiplier).toUInt(),
            kMinProcessorMultiplier, kMaxProcessorMultiplier);
        translatedBlocks = s.value("Experimental/translatedBlocks", true).toBool();
        return true;
    }

    // only the window's view, as it changes
    void saveView() const {
        if (folder.isEmpty() || !QFileInfo::exists(iniPath())) return;
        QSettings s(iniPath(), QSettings::IniFormat);
        s.setValue("View/scale", viewScale);
        s.setValue("View/smooth", viewSmooth);
        s.sync();
    }

    // only the clock's offset, as the machine leaves it
    void saveClock() const {
        if (folder.isEmpty() || !QFileInfo::exists(iniPath())) return;
        QSettings s(iniPath(), QSettings::IniFormat);
        s.setValue("Machine/clockOffset", clockOffset);
        s.sync();
    }

    // only turbo, from the tools menu
    void saveTurbo() const {
        if (folder.isEmpty() || !QFileInfo::exists(iniPath())) return;
        QSettings s(iniPath(), QSettings::IniFormat);
        s.setValue("Extra/turbo", turbo);
        s.sync();
    }

    bool save(QString* why = nullptr) const {
        if (!QDir().mkpath(folder)) {
            if (why) *why = QString("could not create %1").arg(folder);
            return false;
        }
        QSettings s(iniPath(), QSettings::IniFormat);
        s.setValue("Machine/name", name);
        s.setValue("Machine/model", model);
        s.setValue("Machine/rom", rom);
        s.setValue("Machine/declarationRom", declarationRom);
        for (unsigned slot = 0x9; slot <= kLastSlot; ++slot) {
            if (slotCards.value(slot).isEmpty())
                s.remove(slotKey(slot));
            else
                s.setValue(slotKey(slot), slotCards.value(slot));
        }
        if (pdsCard.isEmpty()) s.remove("Machine/pdsCard");
        else s.setValue("Machine/pdsCard", pdsCard);
        if (panelRom.isEmpty()) s.remove("Machine/panelRom");
        else s.setValue("Machine/panelRom", panelRom);
        if (vramCard.isEmpty()) s.remove("Machine/vramCard");
        else s.setValue("Machine/vramCard", vramCard);
        s.setValue("Machine/vramCardSimms", vramCardSimms);
        s.setValue("Machine/vramCardMonitor", vramCardMonitor);
        if (dock.isEmpty()) s.remove("Machine/dock");
        else s.setValue("Machine/dock", dock);
        s.setValue("Machine/dockVramSimm", dockVramSimm);
        s.setValue("Machine/dockFpu", dockFpu);
        if (ethernetAddress.isEmpty()) s.remove("Machine/ethernetAddress");
        else s.setValue("Machine/ethernetAddress", ethernetAddress);
        if (pdsEthernetAddress.isEmpty()) s.remove("Machine/pdsEthernetAddress");
        else s.setValue("Machine/pdsEthernetAddress", pdsEthernetAddress);
        s.setValue("Machine/ethernetCable", ethernetCable);
        s.setValue("Machine/hostNetwork", hostNetwork);
        s.setValue("Machine/hostNetworkAddress", hostNetworkAddress);
        s.setValue("Machine/ramBytes", ramBytes);
        s.setValue("Machine/fpuCard", fpuCard);
        s.setValue("Machine/parity", parity);
        s.setValue("Machine/cacheSimm", cacheSimm);
        s.setValue("Machine/videoInput", videoInput);
        s.setValue("Machine/videoInputFile", videoInputFile);
        s.setValue("Machine/videoInputCamera", videoInputCamera);
        s.setValue("Machine/videoInputCameraName", videoInputCameraName);
        s.setValue("Machine/videoInputPal", videoInputPal);
        s.setValue("Machine/television", television);
        s.setValue("Machine/pmmu", pagedMmu);
        s.setValue("Machine/clockFromHost", clockFromHost);
        s.setValue("Machine/clockOffset", clockOffset);
        s.setValue("Machine/lc040", lc040);
        s.setValue("Machine/ethernetFitted", ethernetFitted);
        s.setValue("Machine/videoCard", videoCard);
        s.setValue("Machine/avCard", avCard);
        s.setValue("Machine/commSlotEthernet", commSlotEthernet);
        s.setValue("Machine/modemEthernet", modemEthernet);
        s.setValue("Machine/videoRamBytes", videoRamBytes);
        s.setValue("Machine/monitor", monitor);
        s.setValue("Machine/brightness", brightness);
        s.setValue("Machine/powerAdapter", powerAdapter);
        s.setValue("Machine/headphones", headphones);
        s.setValue("Machine/scsiCable", scsiCable);
        s.setValue("Machine/modemCable", modemCable);
        s.setValue("Machine/printerCable", printerCable);
        s.setValue("Machine/scsiDiskAdapter", scsiDiskAdapter);
        s.setValue("Floppy/internal", floppy);
        s.setValue("Floppy/readOnly", floppyReadOnly);
        for (int i = 0; i < kFloppyBays; ++i) {
            s.setValue(QString("Floppy/bay%1Drive").arg(i + 1), floppyBayKind[i]);
            s.setValue(QString("Floppy/bay%1Disk").arg(i + 1), floppyBayDisk[i]);
            s.setValue(QString("Floppy/bay%1ReadOnly").arg(i + 1), floppyBayReadOnly[i]);
        }
        for (int id = 0; id < kScsiIds; ++id)
            s.setValue(QString("HardDisks/id%1").arg(id), hardDisks[id]);
        for (int id = 0; id < kScsiIds; ++id)
            s.setValue(QString("HardDisks/external%1").arg(id), hardDiskExternal[id]);
        if (ideDisk.isEmpty()) s.remove("HardDisks/ide");
        else s.setValue("HardDisks/ide", ideDisk);
        for (int id = 0; id < kScsiIds; ++id) {
            const QString key = QString("HardDisks/readOnly%1").arg(id);
            if (hardDiskReadOnly[id] && !hardDisks[id].isEmpty()) s.setValue(key, true);
            else s.remove(key);
        }
        if (ideReadOnly && !ideDisk.isEmpty()) s.setValue("HardDisks/ideReadOnly", true);
        else s.remove("HardDisks/ideReadOnly");
        if (instantDisks) s.setValue("HardDisks/instant", true);
        else s.remove("HardDisks/instant");
        for (const char* old : {"CdRom/fitted", "CdRom/id", "CdRom/disc", "CdRom/vendor", "CdRom/product"})
            s.remove(old);
        for (int i = 1; i <= kScsiIds; ++i) {
            const QString key = QString("CdRom/drive%1").arg(i);
            for (const char* field : {"Id", "Internal", "Disc", "Vendor", "Product"}) s.remove(key + field);
        }
        s.setValue("CdRom/drives", int(cdromDrives.size()));
        for (size_t i = 0; i < cdromDrives.size(); ++i) {
            const CdRomDrive& d = cdromDrives[i];
            const QString key = QString("CdRom/drive%1").arg(i + 1);
            s.setValue(key + "Id", d.id);
            s.setValue(key + "Internal", d.internal);
            s.setValue(key + "Disc", d.disc);
            s.setValue(key + "Vendor", d.vendor);
            s.setValue(key + "Product", d.product);
        }
        if (startupDevice == kStartupAsTheMacChose) s.remove("HardDisks/startup");
        else s.setValue("HardDisks/startup", startupDevice == kStartupFirstFound
                                                 ? QString("first") : QString::number(startupDevice));
        s.setValue("Extra/stopAfterInstructions", stopAfterInstructions);
        s.setValue("Extra/turbo", turbo);
        s.setValue("Extra/parameterRamFile", parameterRamFile);
        s.setValue("Extra/debugLogging", debugLogging);
        s.setValue("Extra/consoleOnStart", consoleOnStart);
        s.setValue("Extra/closeOnShutDown", closeOnShutDown);
        s.setValue("Extra/modemPortDebugger", modemPortDebugger);
        s.setValue("View/scale", viewScale);
        s.setValue("View/smooth", viewSmooth);
        if (screenshotFolder.isEmpty()) s.remove("Extra/screenshotFolder");
        else s.setValue("Extra/screenshotFolder", screenshotFolder);
        s.setValue("Experimental/memoryOverride", memoryOverride);
        s.setValue("Experimental/overrideMegabytes", overrideMegabytes);
        s.setValue("Experimental/displayCard", displayCard);
        s.setValue("Experimental/displayCardWidth", displayCardWidth);
        s.setValue("Experimental/displayCardHeight", displayCardHeight);
        s.setValue("Experimental/displayCardSlot", displayCardSlot);
        s.setValue("Experimental/displayCardExternal", displayCardExternal);
        s.setValue("Experimental/fasterProcessor", fasterProcessor);
        s.setValue("Experimental/estimatedTiming", estimatedTiming);
        s.setValue("Experimental/processorMultiplier", processorMultiplier);
        s.setValue("Experimental/translatedBlocks", translatedBlocks);
        s.sync();
        if (s.status() != QSettings::NoError) {
            if (why) *why = QString("could not write %1").arg(iniPath());
            return false;
        }
        return true;
    }

    // the vram to build with: chosen, else the model's smallest
    size_t effectiveVideoRam() const {
        const MachineProfile& p = profile();
        for (unsigned i = 0; i < p.videoRamSizeCount; ++i)
            if (p.videoRamSizes[i] == videoRamBytes) return size_t(videoRamBytes);
        return p.videoRamSizeCount ? p.videoRamSizes[0] : 0;
    }

    // the monitor: the one named if driven, else the first
    const Monitor* effectiveMonitor() const {
        const MachineProfile& p = profile();
        for (unsigned i = 0; i < p.monitorCount; ++i)
            if (monitor == QString::fromLatin1(p.monitors[i]->name)) return p.monitors[i];
        return p.monitorCount ? p.monitors[0] : nullptr;
    }

    // the scsi hard disks as placed: image and bus per id
    bool sameHardDisks(const MachineConfig& before) const {
        return hardDisks == before.hardDisks && hardDiskExternal == before.hardDiskExternal;
    }

    // countDisks false: a running machine switches its scsi disks on and off instead;
    // countMonitor false: its monitor plugs in
    bool needsRestartFrom(const MachineConfig& before, bool countDisks = true, bool countMonitor = true) const {
        return model != before.model || rom != before.rom ||
               declarationRom != before.declarationRom ||
               effectiveSlotCards() != before.effectiveSlotCards() ||
               effectivePdsCard() != before.effectivePdsCard() ||
               effectivePanelRom() != before.effectivePanelRom() ||
               effectiveVramCard() != before.effectiveVramCard() ||
               (!effectiveVramCard().isEmpty() &&
                (vramCardSimms != before.vramCardSimms ||
                 effectiveVramCardMonitor() != before.effectiveVramCardMonitor())) ||
               effectiveDock() != before.effectiveDock() ||
               effectiveDockVramSimm() != before.effectiveDockVramSimm() ||
               effectiveDockFpu() != before.effectiveDockFpu() ||
               ethernetAddress != before.ethernetAddress ||
               boardEthernet() != before.boardEthernet() ||
               ethernetCable != before.ethernetCable ||
               scsiCable != before.scsiCable ||
               modemCable != before.modemCable || printerCable != before.printerCable ||
               effectiveRam() != before.effectiveRam() ||
               parity != before.parity ||
               cacheSimm != before.cacheSimm ||
               television != before.television ||
               pagedMmu != before.pagedMmu ||
               fpuCard != before.fpuCard ||
               lc040 != before.lc040 ||
               videoCard != before.videoCard ||
               avCard != before.avCard ||
               (countDisks && !sameHardDisks(before)) ||
               ideDisk != before.ideDisk ||
               !sameCdRomDrives(before) ||
               bayKinds() != before.bayKinds() ||
               effectiveVideoRam() != before.effectiveVideoRam() ||
               (countMonitor && effectiveMonitor() != before.effectiveMonitor()) ||
               memoryOverride != before.memoryOverride ||
               (memoryOverride && overrideMegabytes != before.overrideMegabytes) ||
               effectiveDisplayCardSlot() != before.effectiveDisplayCardSlot() ||
               displayCardIsScreen() != before.displayCardIsScreen() ||
               (displayCard && (displayCardWidth != before.displayCardWidth ||
                                displayCardHeight != before.displayCardHeight)) ||
               effectiveProcessorMultiplier() != before.effectiveProcessorMultiplier() ||
               parameterRamPath() != before.parameterRamPath();
    }
};

}  // namespace
