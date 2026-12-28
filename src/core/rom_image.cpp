// rom_image.cpp - rom loading and identification
// references: Guide to the Macintosh Family Hardware 2e; Apple developer notes for each machine

#include "happymac/core/rom_image.hpp"

#include <cstdio>

#include "happymac/core/file_io.hpp"
#include "happymac/core/memory.hpp"

namespace happymac {
namespace {

// known roms by stored checksum; unknown is said so
constexpr RomIdentity kKnownRoms[] = {
    {0x28BA61CEu, "Macintosh 128K", "64 KB ROM"},
    {0x28BA4E50u, "Macintosh 512K", "64 KB ROM"},
    // the macintosh prototype with the twiggy drive
    {0x2884371Du, "Twiggy", "64 KB ROM"},
    // the 512Ke has the plus's rom (GMFH 2e ch. 1)
    {0x4D1EEEE1u, "Macintosh Plus", "v1 (Lonely Hearts)",
     {"512ke"}},
    {0x4D1EEAE1u, "Macintosh Plus", "v2 (Lonely Heifers)",
     {"512ke"}},
    {0x4D1F8172u, "Macintosh Plus", "v3 (Loud Harmonicas)",
     {"512ke"}},
    // the machines since
    {0xB2E362A8u, "Macintosh SE", "256 KB ROM"},
    {0xB306E171u, "Macintosh SE FDHD", "256 KB ROM"},
    {0x97851DB6u, "Macintosh II", "800K, v1"},
    {0x9779D2C4u, "Macintosh II", "800K, v2"},
    // the ii fdhd kit's revised roms; also iix, iicx, se/30
    {0x97221136u, "Macintosh II FDHD", "also the IIx, IIcx and SE/30",
     {"iix", "iicx", "se30"}},
    {0x96CA3846u, "Macintosh Portable", "256 KB ROM"},
    {0x368CADFEu, "Macintosh IIci", "512 KB ROM"},
    {0x4147DD77u, "Macintosh IIfx", "512 KB ROM"},
    {0x96645F9Cu, "Macintosh PowerBook 100", "256 KB ROM"},
    // 512 KB; the checksum covers the first 256 KB
    {0xA49F9914u, "Macintosh Classic", "512 KB ROM with ROM disk"},
    {0x350EACF0u, "Macintosh LC", "512 KB ROM"},
    {0x36B7FB6Cu, "Macintosh IIsi", "512 KB ROM"},
    {0x3193670Eu, "Macintosh Classic II", "512 KB ROM"},
    {0x35C28F5Fu, "Macintosh LC II", "512 KB ROM"},
    {0xECD99DC0u, "Macintosh Color Classic", "1 MB ROM"},
    // the lc iii's two roms
    {0xECBBC41Cu, "Macintosh LC III", "1 MB ROM"},
    // centris 610/650 and quadra 610/650/800 on either
    {0xF1A6F343u, "Macintosh Centris 610/650", "also the Quadra 800",
     {"centris610", "centris650", "quadra800"}},
    {0xF1ACAD13u, "Macintosh Quadra 610/650", "also the Quadra 800 and Centris 610/650",
     {"quadra610", "quadra650", "quadra800", "centris610", "centris650"}},
    {0xEC904829u, "Macintosh LC III", "1 MB ROM, earlier"},
    // one image for three boards, october 1993
    {0xFF7439EEu, "Macintosh Quadra 605", "also the LC 475 and LC 575",
     {"lc475", "lc575"}},
    // lc 520, lc 550, color classic ii; not the macintosh tv
    {0xEDE66CBDu, "Macintosh LC 550", "also the LC 520 and Color Classic II",
     {"lc520", "colorclassic2"}},
    {0xEAF1678Du, "Macintosh TV", "1 MB ROM"},
    // one image for both boards, july 1994
    {0x06684214u, "Macintosh Quadra 630", "also the LC 630",
     {"lc630"}},
    // lc 580 and performa 580cd/588cd, april 1995
    {0x064DC91Du, "Macintosh LC 580", "also the Performa 580CD and 588CD"},
    // the 840av and 660av share a rom (their DN ch. 1)
    {0x5BF10FD1u, "Macintosh Quadra 840AV", "also the Centris 660AV",
     {"centris660av"}},
    // quadra 700, 900, powerbook 140, 170
    {0x420DBFF3u, "Macintosh Quadra 700", "also the Quadra 900, PowerBook 140 and 170",
     {"quadra900", "pb140", "pb145", "pb145b", "pb170"}},
    {0x3DC27823u, "Macintosh Quadra 950", "1 MB ROM"},
    // powerbook 160, 165, 165c, 180, 180c
    {0xE33B2724u, "Macintosh PowerBook 160", "also the PowerBook 165, 165c, 180 and 180c",
     {"pb165", "pb165c", "pb180", "pb180c"}},
    // duo 210, 230, 250, with the duo pmgr program
    {0xECFA989Bu, "Macintosh PowerBook Duo 210", "also the PowerBook Duo 230 and 250",
     {"duo230", "duo250"}},
    // duo 270c: the 210's, 230's and its own records
    {0x0024D346u, "Macintosh PowerBook Duo 270c", "also the PowerBook Duo 210 and 230",
     {"duo210", "duo230"}},
    // duo 280 and 280c: one record, cpu id $1000, box flag $61
    {0x015621D7u, "Macintosh PowerBook Duo 280", "also the PowerBook Duo 280c",
     {"duo280c"}},
    // powerbook 150: cpu id $1001, box flag $6D
    {0xFDA22562u, "Macintosh PowerBook 150", "also the PowerBook Duo 210, 230, 270c and 280",
     {"duo210", "duo230", "duo270c", "duo280"}},
    // powerbook 520, 520c, 540, 540c: box flag $42, cpu id $1808
    {0xB6909089u, "Macintosh PowerBook 520", "also the PowerBook 520c, 540 and 540c",
     {"pb520c", "pb540", "pb540c"}},
    // powerbook 190, 190cs: decoder $15, cpu id $180B, box flag $4F
    {0x4D27039Cu, "Macintosh PowerBook 190", "also the PowerBook 190cs",
     {"pb190cs"}},
    // powerbook 5300, 5300cs, 5300c, 5300ce: cpu id $180A, box flag $7A; release $27F3
    {0x852CFBDFu, "Macintosh PowerBook 5300", "also the PowerBook 5300cs, 5300c and 5300ce",
     {"pb5300cs", "pb5300c", "pb5300ce"}},
    // duo 2300c: cpu id $1809, box flag $76; release $2AF2, also the powerbook 500's powerpc
    // upgrade. it starts a 5300 too, which system software then takes for another machine
    {0x83C54F75u, "Macintosh PowerBook Duo 2300c", "also starts the PowerBook 5300, 5300cs, 5300c and 5300ce",
     {"pb5300", "pb5300cs", "pb5300c", "pb5300ce"}},
    // powerbook 1400cs, 1400c: cpu id $180A, box flag $131
    {0x83A21950u, "Macintosh PowerBook 1400cs/117", "also the PowerBook 1400c", {"pb1400c", "pb1400cs-133", "pb1400c-133"}},
    // the 166 MHz models' own, for the faster clock (DN1400/166 ch. 1); the slower ones start from it too
    {0x838C0831u, "Macintosh PowerBook 1400c/166", "also the PowerBook 1400cs/166", {"pb1400cs-166"}},
    // power macintosh 6100, 7100 and 8100: one 4 MB rom (DN ch. 2)
    {0x9FEB69B3u, "Power Macintosh 6100", "also the 7100, 8100 and 6100/66",
     {"pm7100", "pm8100", "pm6100-66"}},
    // the enhanced models' new rom, release $23F1, august 1994: the 7100/80,
    // 8100/100 and 8100/110; the 6100/66 kept the first (their DN table 1-3)
    {0x9B7A3AADu, "Power Macintosh 7100/80", "also the 8100/100 and 8100/110",
     {"pm8100-100", "pm8100-110"}},
    // the workgroup server 9150's two, releases $22F1 and $25F1
    {0x9C7C98F7u, "Workgroup Server 9150/80", nullptr},
    {0x9B037F6Fu, "Workgroup Server 9150/120", nullptr},
    // the 603 machines on the 630's board
    {0x63ABFD3Fu, "Power Macintosh 5200", "also the 6200, 5260, 5300 and 6300", {"pm6200", "pm5260", "pm5260-120"}},
    // the 603e pci machines on psx and o'hare
    {0x6F5724C0u, "Power Macintosh 5400/100", "also the Performa and Power Macintosh 6400", {"pm5400-120", "pm6400", "pm6400-200"}},
    {0x6E92FE08u, "Power Macintosh 5500/225", "also the 6500", {"pm5500-250", "pm6500", "pm6500-250", "pm6500-275", "pm6500-300"}},
    // the LPX-40 board: apple's own, and motorola's StarMax
    {0x58F03416u, "Power Macintosh 4400/200", "also the 7220"},
    {0x276EC1F1u, "Macintosh PowerBook 3400c/180", "also the 3400c/200 and 3400c/240", {"pb3400-200", "pb3400-240"}},
    {0x2560F229u, "Macintosh PowerBook G3", "the first one, of 1997"},
    // the first g3s: releases 4.0 and 4.5 (their DN ch. 1)
    {0x79D68D63u, "Power Macintosh G3/233", "also the G3/266 and the G3 All-in-one", {"pmg3-266", "pmg3aio", "pmg3aio-266"}},
    {0x78F57389u, "Power Macintosh G3/300", "also the G3/333 and the G3 All-in-one", {"pmg3-333", "pmg3aio", "pmg3aio-266"}},
    {0x78FDB784u, "Power Macintosh G3/300", "also the G3/333 and the G3 All-in-one", {"pmg3-333", "pmg3aio", "pmg3aio-266"}},
    // the first pci power macintoshes: two releases of one 4 MB rom
    {0x96CD923Du, "Power Macintosh 7200/75", "also the 7200/90, 7500, 8500 and 9500", {"pm7200-90", "pm9500", "pm9500-132", "pm7500", "pm8500", "pm8500-132", "pm8500-150"}},
    {0x9630C68Bu, "Power Macintosh 7200/75", "also the 7200/90, 7500, 7600, 8500 and 9500", {"pm7200-90", "pm9500", "pm9500-132", "pm9500-150", "pm7500", "pm7600", "pm7600-132", "pm8500", "pm8500-132", "pm8500-150", "pm8500-180", "pm9500-200"}},
    // its 1997 release, $34F2
    {0x960E4BE9u, "Power Macintosh 7600/120", "also the 7300, 8500, 8600, 9500 and 9600", {"pm7600-132", "pm7600-200", "pm7300", "pm7300-180", "pm7300-200", "pm8500-180", "pm8600", "pm9500-150", "pm9500-200", "pm9600"}},
    // the enhanced 8600 and 9600's, release $34F5: the only one that knows the 604ev and its inline cache
    {0x960FC647u, "Power Macintosh 9600/350", "also the 9600/300, 8600/250 and 8600/300", {"pm9600-300", "pm8600-250", "pm8600-300"}},
    // iivx, iivi and performa 600
    {0x4957EB49u, "Macintosh IIvx", "also the IIvi and Performa 600",
     {"iivi", "performa600"}},
};

}  // namespace

std::optional<RomImage> RomImage::load(const std::string& path) {
    std::FILE* f = openFile(path, "rb");
    if (!f) return std::nullopt;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0) { std::fclose(f); return std::nullopt; }

    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    const size_t got = std::fread(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    if (got != bytes.size()) return std::nullopt;
    return RomImage(std::move(bytes));
}

uint32_t RomImage::storedChecksum() const {
    if (bytes_.size() < 4) return 0;
    return static_cast<uint32_t>(readBigEndian(bytes_.data(), 4));
}

uint32_t RomImage::computedChecksum() const {
    uint32_t sum = 0;
    for (size_t i = 4; i + 1 < bytes_.size(); i += 2)
        sum += static_cast<uint32_t>(readBigEndian(&bytes_[i], 2));
    return sum;
}

uint32_t RomImage::resetPc() const {
    if (bytes_.size() < 8) return 0;
    return static_cast<uint32_t>(readBigEndian(&bytes_[4], 4));
}

std::span<const RomIdentity> RomImage::known() { return kKnownRoms; }

const RomIdentity* RomImage::identify() const {
    const uint32_t c = storedChecksum();
    for (const auto& r : kKnownRoms)
        if (r.checksum == c) return &r;
    return nullptr;
}

}  // namespace happymac
