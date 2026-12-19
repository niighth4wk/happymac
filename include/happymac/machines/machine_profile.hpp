// machine_profile.hpp - what each machine has, and what it offers
// references: Guide to the Macintosh Family Hardware 2e; Inside Macintosh Vol IV; each machine's developer note and service manual

#pragma once

#include "happymac/devices/video/monitor.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

namespace happymac {

// which macintosh, in order of introduction
enum class MachineKind {
    Macintosh128K,
    Macintosh512K,
    Macintosh512Ke,
    MacintoshPlus,
    MacintoshSE,
    MacintoshSeFdhd,
    MacintoshII,
    MacintoshIIFdhd,
    MacintoshIIx,
    MacintoshIIcx,
    MacintoshSE30,
    MacintoshPortable,
    MacintoshIIci,
    MacintoshIIfx,
    MacintoshPowerBook100,
    MacintoshClassic,
    MacintoshLC,
    MacintoshIIsi,
    MacintoshClassicII,
    MacintoshLCII,
    MacintoshQuadra700,
    MacintoshQuadra900,
    MacintoshPowerBook140,
    MacintoshPowerBook170,
    MacintoshPowerBook145,
    MacintoshPowerBook145B,
    MacintoshQuadra950,
    MacintoshIIvx,
    MacintoshIIvi,
    MacintoshPowerBook160,
    MacintoshPowerBook180,
    MacintoshColorClassic,
    // the prototype with the lisa's twiggy drive, listed under "other"
    MacintoshTwiggy,
    MacintoshPowerBook165,
    MacintoshPowerBook165c,
    MacintoshPowerBook180c,
    // the duo 210 and 230, experimental: the pmgr mask rom is a fiction
    MacintoshPowerBookDuo210,
    MacintoshPowerBookDuo230,
    MacintoshPowerBookDuo250,
    // experimental for the same reason
    MacintoshPowerBookDuo270c,
    // the duo 280 and 280c, experimental for the same reason
    MacintoshPowerBookDuo280,
    MacintoshPowerBookDuo280c,
    // the powerbook 150, on the duo 230's board; experimental likewise
    MacintoshPowerBook150,
    // the lc iii
    MacintoshLCIII,
    // the centris 610 and 650
    MacintoshCentris610,
    MacintoshCentris650,
    // the quadra 610, 650 and 800: the same boards
    MacintoshQuadra610,
    MacintoshQuadra650,
    MacintoshQuadra800,
    // the lc 475 and quadra 605: one board
    MacintoshLC475,
    MacintoshQuadra605,
    // the lc 575: the 475's electronics in the 520's case
    MacintoshLC575,
    // the lc 550: the color classic ii's board
    MacintoshLC550,
    // the lc 520 and color classic ii: the same rom's other records
    MacintoshLC520,
    MacintoshColorClassicII,
    // the macintosh tv: its own rom, EAF1678D
    MacintoshTV,
    // the lc 630 and quadra 630: one board
    MacintoshLC630,
    MacintoshQuadra630,
    // the lc 580: the 630s' family with a built-in display
    MacintoshLC580,
    // the quadra 840av and centris 660av: one rom, ymca and psc
    MacintoshQuadra840AV,
    MacintoshCentris660AV,
    // the powerbook 520/540, experimental: the 190's pmgr program
    MacintoshPowerBook520,
    MacintoshPowerBook520c,
    MacintoshPowerBook540,
    MacintoshPowerBook540c,
    // the powerbook 190 and 190cs: its rom downloads the pmgr program
    MacintoshPowerBook190,
    MacintoshPowerBook190cs,
    // the performa 600: the iivx's board without its cache
    MacintoshPerforma600,
};

// what a machine has, so a feature can be refused, not ignored
// each field is hardware from a source, never a switch or workaround
struct MachineProfile {
    MachineKind kind;
    // what --machine takes, and what the frontend stores
    const char* id;
    const char* name;
    // the processor, for reporting
    const char* processor;

    // --- memory ---
    size_t romSize;
    // the ram configurations built; nothing outside them
    const size_t* ramSizes;
    unsigned ramSizeCount;
    size_t defaultRam;

    // --- input ---
    // the pre-adb keyboard on the via's shift register
    bool hasClassicKeyboard;
    // the pre-adb quadrature mouse
    bool hasQuadratureMouse;
    // apple desktop bus: the se and later
    bool hasAdb;

    // --- storage ---
    unsigned internalFloppyDrives;
    bool hasExternalFloppyPort;
    // an 800K double-sided mechanism, not a 400K
    bool doubleSidedFloppy;
    bool hasScsi;
    // the BBU's pseudo-dma hold-off (GMFH ch. 3); not the plus's pals
    bool hasScsiPseudoDmaHoldoff;
    // a cd-rom bay of its own (iivx, iivi, centris 610/650: id 3)
    bool hasCdRom;

    // --- the rest of the board ---
    bool hasSound;
    // the se's processor-direct slot
    bool hasExpansionSlot;
    // a bus error watchdog: the se's 265 ms (GMFH ch. 3)
    bool hasBusErrorWatchdog;
    unsigned busErrorWatchdogMilliseconds;

    // --- display ---
    // video on the logic board; a ii needs a card (GMFH)
    bool videoOnLogicBoard = true;
    // the se/30's 8 KB video declaration rom (GMFH ch. 12)
    bool videoRomOnLogicBoard = false;
    // a power manager whose microcode is its own image
    bool powerManagerRom = false;
    // egret or cuda, whose firmware is its own image
    bool egretRom = false;
    // an MC68882 on a card the board decodes (lc, iisi, classic ii DNs)
    bool fpuCardOption = false;
    // a sound input jack
    bool hasSoundInput = false;
    // the machine switches its own supply off at shut down
    bool softPowerOff = false;
    // vram the owner can fit, smallest first
    const size_t* videoRamSizes = nullptr;
    unsigned videoRamSizeCount = 0;
    // monitors the built-in video drives, the first connected
    const Monitor* const* monitors = nullptr;
    unsigned monitorCount = 0;
    // a brightness slider for a backlit panel
    bool brightnessSlider = false;
    // a power adapter that can be plugged in or not
    bool powerAdapter = false;
    // a second scsi bus: the quadra 900's two 53C96s, one id space
    bool hasExternalScsiBus = false;
    // the floppy drive is a twiggy; it takes twiggy images
    bool twiggyDrive = false;
    // nubus slots that take a card, by slot number
    const unsigned* nuBusCardSlots = nullptr;
    unsigned nuBusCardSlotCount = 0;
    // a processor-direct slot for the lc ethernet card
    bool pdsCardOption = false;
    // ethernet on the board: sonic or mace; its address is a setting
    bool builtInEthernet = false;
    // scsi disk mode through the hdi-30 adapter (pb 160/180 DN)
    bool scsiDiskMode = false;
    // a colour panel's own declaration rom in slot $C (pb 165c/180c DN)
    bool panelDeclarationRom = false;
    // a duo dock with its own declaration rom (duo DN ch. 14)
    bool dockOption = false;
    // built-in ethernet optional (centris 610/650 DN table 1-1)
    bool optionalEthernet = false;
    // an MC68LC040 may replace the MC68040 (table 1-1)
    bool lc040Option = false;
    // the bay's cd audio enters the codec (lc 520 DN)
    // the machine's cdThroughCodec() says where; unknown: not mixed in
    bool cdAudioThroughCodec = false;
    // the internal drive is ide, not scsi (pb 150 DN)
    bool internalIdeDrive = false;
    // the comm slot takes an ethernet card (lc 630 DN ch. 1)
    bool commSlotEthernet = false;
    // an expansion bay swapped while running (pb 190 DN ch. 4)
    bool expansionBay = false;
    // an optional external video card (pb 190 DN)
    bool videoCardOption = false;
    // the optional parity generator/checker and 9-bit simms (iici DN ch. 3)
    bool parityOption = false;
    // an MC68851 pmmu may replace the amu (the ii board, GMFH ch. 3)
    bool pagedMmuOption = false;

    bool supportsRamSize(size_t bytes) const {
        for (unsigned i = 0; i < ramSizeCount; ++i)
            if (ramSizes[i] == bytes) return true;
        return false;
    }
};

// a sound out jack modelled with its plug: the asc machines of GMFH ch. 13,
// the quadra 700/900/950 (their schematics), and the asc-derived machines
// whose plug disconnects the speaker (IM III; their developer notes)
constexpr bool hasHeadphoneJack(MachineKind k) {
    switch (k) {
        case MachineKind::MacintoshII: case MachineKind::MacintoshIIFdhd:
        case MachineKind::MacintoshIIx: case MachineKind::MacintoshIIcx:
        case MachineKind::MacintoshSE30: case MachineKind::MacintoshPortable:
        case MachineKind::MacintoshIIci: case MachineKind::MacintoshIIfx:
        case MachineKind::MacintoshIIsi: case MachineKind::MacintoshQuadra700:
        case MachineKind::MacintoshQuadra900: case MachineKind::MacintoshQuadra950:
        case MachineKind::MacintoshLC: case MachineKind::MacintoshLCII:
        case MachineKind::MacintoshLCIII: case MachineKind::MacintoshClassicII:
        case MachineKind::MacintoshColorClassic: case MachineKind::MacintoshTV:
        case MachineKind::MacintoshIIvx: case MachineKind::MacintoshIIvi:
        case MachineKind::MacintoshPerforma600:
        case MachineKind::MacintoshCentris610: case MachineKind::MacintoshCentris650:
        case MachineKind::MacintoshQuadra610: case MachineKind::MacintoshQuadra650:
        case MachineKind::MacintoshQuadra800:
        case MachineKind::MacintoshLC475: case MachineKind::MacintoshLC575:
        case MachineKind::MacintoshQuadra605:
        case MachineKind::MacintoshLC520: case MachineKind::MacintoshLC550:
        case MachineKind::MacintoshColorClassicII:
        case MachineKind::MacintoshLC580: case MachineKind::MacintoshLC630:
        case MachineKind::MacintoshQuadra630:
        case MachineKind::MacintoshPowerBook140: case MachineKind::MacintoshPowerBook145:
        case MachineKind::MacintoshPowerBook145B: case MachineKind::MacintoshPowerBook170:
        case MachineKind::MacintoshPowerBook160: case MachineKind::MacintoshPowerBook165:
        case MachineKind::MacintoshPowerBook180: case MachineKind::MacintoshPowerBook165c:
        case MachineKind::MacintoshPowerBook180c:
        case MachineKind::MacintoshPowerBookDuo210: case MachineKind::MacintoshPowerBookDuo230:
        case MachineKind::MacintoshPowerBookDuo250: case MachineKind::MacintoshPowerBookDuo270c:
        case MachineKind::MacintoshPowerBookDuo280: case MachineKind::MacintoshPowerBookDuo280c:
        case MachineKind::MacintoshPowerBook150:
            return true;
        default:
            return false;
    }
}

// one size, soldered
inline constexpr size_t kMac128RamSizes[] = { 128u * 1024 };

// soldered, one bank, one size
inline constexpr size_t kMac512RamSizes[] = { 512u * 1024 };

// the plus's five configurations (IM IV)
inline constexpr size_t kPlusRamSizes[] = {
    512u * 1024, 1024u * 1024, 2048u * 1024,
    2560u * 1024, 4096u * 1024,
};

// the se's five (GMFH figure 3-3)
inline constexpr size_t kSeRamSizes[] = {
    512u * 1024, 1024u * 1024, 2048u * 1024,
    2560u * 1024, 4096u * 1024,
};

// bank a, or bank a and b; larger ics in a (GMFH ch. 5; Service
// Technical Procedures vol. two, take-apart 12.17)
inline constexpr size_t kMacIIRamSizes[] = {
    1024u * 1024,          // four 256 Kbit rows
    2048u * 1024,          // eight
    4096u * 1024,          // four 1 Mbit
    5120u * 1024,          // four 1 Mbit, four 256 Kbit
    8192u * 1024,          // eight 1 Mbit
    16384u * 1024,         // four 4 Mbit
    32768u * 1024,         // eight
};
// the ii's own 1987 rom sizes no 4 Mbit simms: apple's five (take-apart 12.17)
inline constexpr size_t kMacIIOriginalRomRamSizes[] = {
    1024u * 1024, 2048u * 1024, 4096u * 1024, 5120u * 1024, 8192u * 1024,
};

// 1 MB soldered; apple's 1 and 4 MB cards; the map's 8 MB of expansion
// (GMFH ch. 5, "a total of 9 MB of system RAM")
inline constexpr size_t kPortableRamSizes[] = {
    1024u * 1024, 2048u * 1024, 5120u * 1024, 9216u * 1024,
};

// two banks of four simms, bank A never empty (IIci DN figure 3-1)
inline constexpr size_t kIIciRamSizes[] = {
    1u * 1024 * 1024, 2u * 1024 * 1024, 4u * 1024 * 1024, 5u * 1024 * 1024,
    8u * 1024 * 1024, 16u * 1024 * 1024, 17u * 1024 * 1024,
    20u * 1024 * 1024, 32u * 1024 * 1024,
};

// two banks of four 1/4/16 MB simms; the rom's fmc sizes (GMFH ch. 5)
inline constexpr size_t kIIfxRamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 16u * 1024 * 1024,
    20u * 1024 * 1024, 32u * 1024 * 1024, 64u * 1024 * 1024,
    68u * 1024 * 1024, 80u * 1024 * 1024, 128u * 1024 * 1024,
};

// 2 MB plus a 2, 4 or 6 MB card (pb 100 and 140 DNs)
inline constexpr size_t kPowerBook140RamSizes[] = {
    2u * 1024 * 1024, 4u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024,
};
// 4 MB plus a 2 or 4 MB card (pb 145B DN)
inline constexpr size_t kPowerBook145BRamSizes[] = {
    4u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024,
};
// 4 MB plus 2-10 MB cards in 2 MB banks (pb 160/180 DN)
inline constexpr size_t kPowerBook160RamSizes[] = {
    4u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024, 10u * 1024 * 1024,
    12u * 1024 * 1024, 14u * 1024 * 1024,
};
// 4 MB plus 4, 8 or 16-Mbit cards to 24 MB (duo DN ch. 6)
inline constexpr size_t kPowerBookDuoRamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 12u * 1024 * 1024, 24u * 1024 * 1024,
};
// 4 MB plus cards to 32 MB (duo 270c DN)
inline constexpr size_t kPowerBookDuo270cRamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 12u * 1024 * 1024, 24u * 1024 * 1024,
    32u * 1024 * 1024,
};
// 4 MB plus cards to 40 MB; the rom walks eight banks (duo 280 DN)
inline constexpr size_t kPowerBookDuo280RamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 12u * 1024 * 1024, 24u * 1024 * 1024,
    32u * 1024 * 1024, 40u * 1024 * 1024,
};
// 4 MB plus duo cards to 40 MB (pb 150 DN)
inline constexpr size_t kPowerBook150RamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 12u * 1024 * 1024, 24u * 1024 * 1024,
    32u * 1024 * 1024, 40u * 1024 * 1024,
};
// 4 MB plus cards of 2-4 banks, to 36 MB (pb 520/540 DN)
inline constexpr size_t kPowerBook500RamSizes[] = {
    4u * 1024 * 1024, 12u * 1024 * 1024, 16u * 1024 * 1024, 20u * 1024 * 1024,
    28u * 1024 * 1024, 36u * 1024 * 1024,
};
// 4 or 8 MB plus a card to 40 MB (pb 190 DN)
inline constexpr size_t kPowerBook190RamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 12u * 1024 * 1024, 16u * 1024 * 1024,
    24u * 1024 * 1024, 40u * 1024 * 1024,
};
inline constexpr size_t kPowerBook100RamSizes[] = {
    2u * 1024 * 1024, 4u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024,
};

// 1 MB, 2, 2.5 or 4 MB with the card (Classic DN)
inline constexpr size_t kClassicRamSizes[] = {
    1024u * 1024, 2048u * 1024, 2560u * 1024, 4096u * 1024,
};

// 2 MB soldered, 4 or 10 MB with simms (LC DN)
inline constexpr size_t kLcRamSizes[] = {
    2048u * 1024, 4096u * 1024, 10240u * 1024,
};

// 1 MB, plus four simms: 1-17 MB (STP table 1)
inline constexpr size_t kIIsiRamSizes[] = {
    1u * 1024 * 1024, 2u * 1024 * 1024, 3u * 1024 * 1024, 5u * 1024 * 1024,
    9u * 1024 * 1024, 17u * 1024 * 1024,
};

// 2 MB soldered, 4, 6 or 10 MB (Classic II DN)
inline constexpr size_t kClassicIIRamSizes[] = {
    2u * 1024 * 1024, 4u * 1024 * 1024, 6u * 1024 * 1024, 10u * 1024 * 1024,
};

// 4 MB soldered, 6, 8 or 10 MB (LC II DN)
inline constexpr size_t kLcIIRamSizes[] = {
    4u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024, 10u * 1024 * 1024,
};

// 4 MB soldered, four simms of one size: to 68 MB (IIvx DN)
inline constexpr size_t kIIvxRamSizes[] = {
    4u * 1024 * 1024, 5u * 1024 * 1024, 8u * 1024 * 1024, 12u * 1024 * 1024,
    20u * 1024 * 1024, 68u * 1024 * 1024,
};
// 512 KB or 1 MB of vram (IIvx DN)
inline constexpr size_t kIIvxVideoRamSizes[] = {512u * 1024, 1024u * 1024};
// vga is not offered: its parameter ram setting is unknown
// slots $C-$E: the iici's, iivx's and iivi's (GMFH ch. 4)
inline constexpr unsigned kNuBusSlotsCDE[] = {0xC, 0xD, 0xE};
// slots $A-$E beside the video card in $9 (GMFH ch. 3)
inline constexpr unsigned kNuBusSlotsAToE[] = {0xA, 0xB, 0xC, 0xD, 0xE};
// the iicx's $A-$B beside $9 (GMFH ch. 3)
inline constexpr unsigned kNuBusSlotsAB[] = {0xA, 0xB};
// the quadra 700's $D-$E (DN ch. 2); the 900/950's $A-$E
inline constexpr unsigned kNuBusSlotsDE[] = {0xD, 0xE};
// the centris 610's one slot, $E (DN ch. 2)
inline constexpr unsigned kNuBusSlotsE[] = {0xE};
// the iisi's one, through its nubus adapter card
inline constexpr unsigned kNuBusSlots9[] = {0x9};

// 256 KB vram, a simm to 512 KB (Color Classic DN)
inline constexpr size_t kColorClassicVideoRamSizes[] = {256u * 1024, 512u * 1024};

// 4 MB plus one simm: to 36 MB (LC III DN table 1-2)
inline constexpr size_t kLcIIIRamSizes[] = {
    4u * 1024 * 1024, 5u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024,
    12u * 1024 * 1024, 20u * 1024 * 1024, 36u * 1024 * 1024,
};
// 4 MB plus two simm slots: every sum (LC 580 Service Source)
inline constexpr size_t kLc580RamSizes[] = {
    4u * 1024 * 1024, 5u * 1024 * 1024, 6u * 1024 * 1024, 7u * 1024 * 1024,
    8u * 1024 * 1024, 9u * 1024 * 1024, 10u * 1024 * 1024, 12u * 1024 * 1024,
    13u * 1024 * 1024, 16u * 1024 * 1024, 20u * 1024 * 1024, 21u * 1024 * 1024,
    22u * 1024 * 1024, 24u * 1024 * 1024, 28u * 1024 * 1024, 36u * 1024 * 1024,
    37u * 1024 * 1024, 40u * 1024 * 1024, 52u * 1024 * 1024,
};
// 4 MB plus a 1, 2 or 4 MB simm (Macintosh TV Service Source)
inline constexpr size_t kMacTvRamSizes[] = {
    4u * 1024 * 1024, 5u * 1024 * 1024, 6u * 1024 * 1024, 8u * 1024 * 1024,
};
// 512 KB vram, no simm
inline constexpr size_t kMacTvVideoRamSizes[] = {512u * 1024};
// 512 KB vram, a simm to 768 KB (LC III DN)
inline constexpr size_t kLcIIIVideoRamSizes[] = {512u * 1024, 768u * 1024};

// 4 MB plus up to two 4-32 MB simms (Centris DN ch. 2; LC 475 DN)
inline constexpr size_t kCentris610RamSizes[] = {
    4u * 1024 * 1024,  8u * 1024 * 1024,  12u * 1024 * 1024, 16u * 1024 * 1024,
    20u * 1024 * 1024, 24u * 1024 * 1024, 28u * 1024 * 1024, 36u * 1024 * 1024,
    40u * 1024 * 1024, 44u * 1024 * 1024, 52u * 1024 * 1024, 68u * 1024 * 1024,
};
// 4 or 8 MB plus up to four simms (Centris DN)
inline constexpr size_t kCentris650RamSizes[] = {
    4u * 1024 * 1024,   8u * 1024 * 1024,   12u * 1024 * 1024,  16u * 1024 * 1024,
    20u * 1024 * 1024,  24u * 1024 * 1024,  28u * 1024 * 1024,  32u * 1024 * 1024,
    36u * 1024 * 1024,  40u * 1024 * 1024,  44u * 1024 * 1024,  48u * 1024 * 1024,
    52u * 1024 * 1024,  56u * 1024 * 1024,  60u * 1024 * 1024,  64u * 1024 * 1024,
    68u * 1024 * 1024,  72u * 1024 * 1024,  76u * 1024 * 1024,  80u * 1024 * 1024,
    84u * 1024 * 1024,  88u * 1024 * 1024,  92u * 1024 * 1024,  96u * 1024 * 1024,
    100u * 1024 * 1024, 104u * 1024 * 1024, 108u * 1024 * 1024, 112u * 1024 * 1024,
    116u * 1024 * 1024, 120u * 1024 * 1024, 132u * 1024 * 1024, 136u * 1024 * 1024,
};
// 8 MB plus up to four simms (Centris DN)
inline constexpr size_t kQuadra800RamSizes[] = {
    8u * 1024 * 1024,   12u * 1024 * 1024,  16u * 1024 * 1024,  20u * 1024 * 1024,
    24u * 1024 * 1024,  28u * 1024 * 1024,  32u * 1024 * 1024,  36u * 1024 * 1024,
    40u * 1024 * 1024,  44u * 1024 * 1024,  48u * 1024 * 1024,  52u * 1024 * 1024,
    56u * 1024 * 1024,  60u * 1024 * 1024,  64u * 1024 * 1024,  68u * 1024 * 1024,
    72u * 1024 * 1024,  76u * 1024 * 1024,  80u * 1024 * 1024,  84u * 1024 * 1024,
    88u * 1024 * 1024,  92u * 1024 * 1024,  96u * 1024 * 1024,  104u * 1024 * 1024,
    108u * 1024 * 1024, 112u * 1024 * 1024, 120u * 1024 * 1024, 136u * 1024 * 1024,
};
// 512 KB vram, expandable to 1 MB (Centris DN)
inline constexpr size_t kCentrisVideoRamSizes[] = {512u * 1024, 1024u * 1024};
// the centris's monitors (DN table 1-4); ntsc and pal not offered
inline constexpr const Monitor* kCentrisMonitors[] = {
    &kMonitor13InchRgb, &kMonitor12InchRgb, &kMonitorPortrait, &kMonitor16InchRgb,
    &kMonitor19InchRgb, &kMonitor21InchRgb, &kMonitorTwoPage, &kMonitorVga,
};

// valkyrie's monitors (LC 630 DN table 3-11)
inline constexpr const Monitor* kValkyrieMonitors[] = {
    &kMonitor13InchRgb, &kMonitor12InchRgb, &kMonitorVga, &kMonitor16InchRgb,
};
// 1 MB display memory, not expandable (LC 630 DN ch. 2)
inline constexpr size_t kValkyrieVideoRamSizes[] = {1024u * 1024};

// the pb 160/180's monitors (DN table 1-8); none attached first
inline constexpr const Monitor* kPowerBook160Monitors[] = {
    &kMonitorNone, &kMonitor12InchRgb, &kMonitor13InchRgb, &kMonitorPortrait,
    &kMonitorVga, &kMonitor16InchRgb,
};

// the pb 190 video card's monitors (DN tables 4-11, 4-13); none first
inline constexpr const Monitor* kPowerBook190Monitors[] = {
    &kMonitorNone, &kMonitor12InchRgb, &kMonitor13InchRgb, &kMonitorPortrait,
    &kMonitorVga, &kMonitor16InchRgb,
};

// the lc iii's monitors (DN tables 1-4, 1-6)
inline constexpr const Monitor* kLcIIIMonitors[] = {
    &kMonitor13InchRgb, &kMonitor12InchRgb, &kMonitorVga, &kMonitorPortrait,
    &kMonitor16InchRgb,
};

// the rbv's monitors (IIci DN table 5-2, GMFH table 12-8); the 12" b&w shares the 13"'s code
inline constexpr const Monitor* kRbvMonitors[] = {
    &kMonitor13InchRgb, &kMonitorPortrait,
};
// the iisi's add the 12-inch rgb (IIsi DN table 4-2)
inline constexpr const Monitor* kIIsiMonitors[] = {
    &kMonitor13InchRgb, &kMonitorPortrait, &kMonitor12InchRgb,
};

// the v8's monitors (LC II DN ch. 1): the 12-inch and 13-inch rgb
inline constexpr const Monitor* kV8Monitors[] = {
    &kMonitor12InchRgb, &kMonitor13InchRgb,
};

inline constexpr const Monitor* kIIvxMonitors[] = {
    &kMonitor13InchRgb, &kMonitor12InchRgb,
};

// 4 MB soldered, four simms of 1 or 4 MB (Quadra 700 DN)
// vram: one, two or four banks (table 1-1)
inline constexpr size_t kQuadra700VideoRamSizes[] = {512u * 1024, 1024u * 1024, 2048u * 1024};
// dafb's monitors, by sResource pair; the 12-inch not offered
inline constexpr const Monitor* kQuadra700Monitors[] = {
    &kMonitor13InchRgb, &kMonitorPortrait, &kMonitorTwoPage,
    &kMonitor16InchRgb, &kMonitor21InchRgb, &kMonitorVga,
    &kMonitorNtsc, &kMonitorPal,
};
// four banks of four 1 or 4 MB simms: 4 to 64 MB (072-0228 5.2)
inline constexpr size_t kQuadra900RamSizes[] = {
    4u * 1024 * 1024,  8u * 1024 * 1024,  12u * 1024 * 1024, 16u * 1024 * 1024,
    20u * 1024 * 1024, 24u * 1024 * 1024, 28u * 1024 * 1024, 32u * 1024 * 1024,
    36u * 1024 * 1024, 40u * 1024 * 1024, 48u * 1024 * 1024, 52u * 1024 * 1024,
    64u * 1024 * 1024,
};
// 1 MB vram, 2 MB expanded (072-0228 5.4)
inline constexpr size_t kQuadra900VideoRamSizes[] = {1024u * 1024, 2048u * 1024};
inline constexpr size_t kQuadra700RamSizes[] = {
    4u * 1024 * 1024, 8u * 1024 * 1024, 20u * 1024 * 1024,
};
// all ram on simms, four sockets, to 128 MB (840AV DN ch. 2)
// simm sizes taken as the centris's; the 660AV uses the 610's sums
inline constexpr size_t kQuadra840avRamSizes[] = {
    4u * 1024 * 1024,   8u * 1024 * 1024,   12u * 1024 * 1024,  16u * 1024 * 1024,
    20u * 1024 * 1024,  24u * 1024 * 1024,  28u * 1024 * 1024,  32u * 1024 * 1024,
    36u * 1024 * 1024,  40u * 1024 * 1024,  44u * 1024 * 1024,  48u * 1024 * 1024,
    52u * 1024 * 1024,  56u * 1024 * 1024,  60u * 1024 * 1024,  64u * 1024 * 1024,
    68u * 1024 * 1024,  72u * 1024 * 1024,  76u * 1024 * 1024,  80u * 1024 * 1024,
    84u * 1024 * 1024,  88u * 1024 * 1024,  96u * 1024 * 1024,  100u * 1024 * 1024,
    104u * 1024 * 1024, 112u * 1024 * 1024, 128u * 1024 * 1024,
};
// 1 or 2 MB vram on the 840av; 1 MB on the 660av (DN ch. 2)
inline constexpr size_t kQuadra840avVideoRamSizes[] = {1024u * 1024, 2048u * 1024};

inline constexpr MachineProfile kMachineProfiles[] = {
    {
        MachineKind::Macintosh128K, "128k", "Macintosh 128K", "MC68000",
        /*romSize*/ 64u * 1024,
        kMac128RamSizes, 1, 128u * 1024,
        /*hasClassicKeyboard*/ true,
        /*hasQuadratureMouse*/ true,
        /*hasAdb*/ false,
        // one bay and one port (IM III)
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        // 400 KB, one head
        /*doubleSidedFloppy*/ false,
        /*hasScsi*/ false,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
    },
    {
        MachineKind::Macintosh512K, "512k", "Macintosh 512K", "MC68000",
        /*romSize*/ 64u * 1024,
        kMac512RamSizes, 1, 512u * 1024,
        /*hasClassicKeyboard*/ true,
        /*hasQuadratureMouse*/ true,
        /*hasAdb*/ false,
        // the 128k's bay and port (IM III)
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        // 400 KB, one head; a 512k with an 800K is a 512ke
        /*doubleSidedFloppy*/ false,
        /*hasScsi*/ false,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
    },
    {
        MachineKind::Macintosh512Ke, "512ke", "Macintosh 512Ke", "MC68000",
        // the plus's rom (GMFH ch. 1)
        /*romSize*/ 128u * 1024,
        // the 512k's memory (GMFH ch. 1)
        kMac512RamSizes, 1, 512u * 1024,
        /*hasClassicKeyboard*/ true,
        /*hasQuadratureMouse*/ true,
        /*hasAdb*/ false,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        // the plus's 800 KB drive
        /*doubleSidedFloppy*/ true,
        // no scsi: the plus introduced it (GMFH)
        /*hasScsi*/ false,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
    },
    {
        MachineKind::MacintoshPlus, "plus", "Macintosh Plus", "MC68000",
        /*romSize*/ 128u * 1024,
        kPlusRamSizes, 5, 1024u * 1024,
        /*hasClassicKeyboard*/ true,
        /*hasQuadratureMouse*/ true,
        /*hasAdb*/ false,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
    },
    {
        MachineKind::MacintoshSE, "se", "Macintosh SE", "MC68000",
        /*romSize*/ 256u * 1024,
        kSeRamSizes, 5, 1024u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        // two internal bays, the upper optional, and a port (GMFH table 4-3)
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ true,
        /*busErrorWatchdogMilliseconds*/ 265,
    },
    {
        // the se fdhd: the se's profile; its swim and superdrives read 1.44 MB
        MachineKind::MacintoshSeFdhd, "sefdhd", "Macintosh SE FDHD", "MC68000",
        /*romSize*/ 256u * 1024,
        kSeRamSizes, 5, 1024u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ true,
        /*busErrorWatchdogMilliseconds*/ 265,
    },
    {
        // the macintosh ii: an MC68020 and MC68881
        MachineKind::MacintoshII, "ii", "Macintosh II", "MC68020",
        /*romSize*/ 256u * 1024,
        kMacIIOriginalRomRamSizes, 5, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        // two internal bays, no port (Service Procedures Vol. Two)
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        // the handshaked window holds /DSACK0 until the transfer completes
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        // sound through the apple sound chip
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        // no watchdog is described for the ii
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ false,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsAToE, 5,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ false,
        /*commSlotEthernet*/ false,
        /*expansionBay*/ false,
        /*videoCardOption*/ false,
        /*parityOption*/ false,
        // an MC68851 in place of the amu (GMFH ch. 3)
        /*pagedMmuOption*/ true,
    },
    {
        // a ii with the fdhd upgrade kit; the profile is the ii's
        MachineKind::MacintoshIIFdhd, "iifdhd", "Macintosh II FDHD", "MC68020",
        /*romSize*/ 256u * 1024,
        kMacIIRamSizes, 7, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ false,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsAToE, 5,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ false,
        /*commSlotEthernet*/ false,
        /*expansionBay*/ false,
        /*videoCardOption*/ false,
        /*parityOption*/ false,
        // an MC68851 in place of the amu (GMFH ch. 3)
        /*pagedMmuOption*/ true,
    },
    {
        // the iix (GMFH ch. 1); two bays, as the ii
        MachineKind::MacintoshIIx, "iix", "Macintosh IIx", "MC68030",
        /*romSize*/ 256u * 1024,
        kMacIIRamSizes, 7, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ false,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsAToE, 5,
    },
    {
        // the iicx: three slots, one bay, an external port (GMFH ch. 2)
        MachineKind::MacintoshIIcx, "iicx", "Macintosh IIcx", "MC68030",
        /*romSize*/ 256u * 1024,
        kMacIIRamSizes, 7, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ false,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsAB, 2,
    },
    {
        // the se/30: one fdhd, a port, a pds, video with its own rom (GMFH ch. 1)
        MachineKind::MacintoshSE30, "se30", "Macintosh SE/30", "MC68030",
        /*romSize*/ 256u * 1024,
        kMacIIRamSizes, 7, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        // the pds is there; no card for it is modelled
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ true,
    },
    {
        // the portable: two bays, an external port, a pds, video on board
        MachineKind::MacintoshPortable, "portable", "Macintosh Portable",
        "MC68HC000",
        /*romSize*/ 256u * 1024,
        kPortableRamSizes, 4, 1024u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 2,  // GMFH ch. 2: "two internal connectors"
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
    },
    {
        // the iici: one internal drive, a port, three slots, video on board
        MachineKind::MacintoshIIci, "iici", "Macintosh IIci", "MC68030",
        /*romSize*/ 512u * 1024,
        kIIciRamSizes, 9, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ kRbvMonitors, 2,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ false,
        /*commSlotEthernet*/ false,
        /*expansionBay*/ false,
        /*videoCardOption*/ false,
        /*parityOption*/ true,
    },
    {
        // the iifx: six slots, scsi dma, two internal connectors (GMFH table 1-1)
        MachineKind::MacintoshIIfx, "iifx", "Macintosh IIfx", "MC68030",
        /*romSize*/ 512u * 1024,
        kIIfxRamSizes, 9, 8u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ false,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsAToE, 5,
    },
    {
        // the powerbook 100: an external floppy port only, the portable's pmgr
        MachineKind::MacintoshPowerBook100, "pb100", "Macintosh PowerBook 100",
        "MC68HC000",
        /*romSize*/ 256u * 1024,
        kPowerBook100RamSizes, 4, 2u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 0,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
    },
    {
        // the classic: one superdrive, a port, no slot, a 512 KB rom
        MachineKind::MacintoshClassic, "classic", "Macintosh Classic",
        "MC68000",
        /*romSize*/ 512u * 1024,
        kClassicRamSizes, 4, 1024u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ true,
        /*busErrorWatchdogMilliseconds*/ 265,
    },
    {
        // the lc: two internal connectors, no port, a pds, video on board
        MachineKind::MacintoshLC, "lc", "Macintosh LC", "MC68020",
        /*romSize*/ 512u * 1024,
        kLcRamSizes, 3, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 2,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        nullptr, 0,
        /*monitors*/ kV8Monitors, 2,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,  // the LC Ethernet Card in the 68020 Direct Slot
    },
    {
        // the iisi: one superdrive, a port, one slot, video on board, egret (STP)
        MachineKind::MacintoshIIsi, "iisi", "Macintosh IIsi", "MC68030",
        /*romSize*/ 512u * 1024,
        kIIsiRamSizes, 6, 2048u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        /*videoRamSizes*/ nullptr, 0,
        /*monitors*/ kIIsiMonitors, 3,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlots9, 1,  // through the nubus adapter card (DCD table 7-1)
    },
    {
        // the classic ii: one superdrive, a port, sound in, 512 x 342, egret
        MachineKind::MacintoshClassicII, "classicii", "Macintosh Classic II",
        "MC68030",
        /*romSize*/ 512u * 1024,
        kClassicIIRamSizes, 4, 2048u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ true,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
    },
    {
        // the lc ii: the lc's board with a 68030 and one drive (its DN)
        MachineKind::MacintoshLCII, "lcii", "Macintosh LC II", "MC68030",
        /*romSize*/ 512u * 1024,
        kLcIIRamSizes, 4, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        nullptr, 0,
        /*monitors*/ kV8Monitors, 2,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,  // the LC Ethernet Card in the 68020 Direct Slot
    },
    {
        // the quadra 700: one superdrive, dafb, slots $D-$E, a pds (DN)
        MachineKind::MacintoshQuadra700, "quadra700", "Macintosh Quadra 700",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kQuadra700RamSizes, 3, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kQuadra700VideoRamSizes, 3,
        kQuadra700Monitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsDE, 2,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
    },
    {
        // the quadra 900: two 53C96s, dafb, five slots, the iops (DN)
        MachineKind::MacintoshQuadra900, "quadra900", "Macintosh Quadra 900",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kQuadra900RamSizes, 13, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,  // Caboose's firmware
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,  // through Caboose's place; Shut Down switches the supply off
        kQuadra900VideoRamSizes, 2,
        kQuadra700Monitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ true,
        /*twiggyDrive*/ false,
        kNuBusSlotsAToE, 5,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
    },
    {
        // the quadra 950: the 900 at 33.333 MHz (its DN)
        MachineKind::MacintoshQuadra950, "quadra950", "Macintosh Quadra 950",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kQuadra900RamSizes, 13, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,  // Caboose's firmware
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kQuadra900VideoRamSizes, 2,
        kQuadra700Monitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ true,
        /*twiggyDrive*/ false,
        kNuBusSlotsAToE, 5,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
    },
    {
        // the iivx: superdrive, combo scsi, the vasp, three slots, egret (DN)
        MachineKind::MacintoshIIvx, "iivx", "Macintosh IIvx", "MC68030",
        /*romSize*/ 1024u * 1024,
        kIIvxRamSizes, 6, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        // a cd-rom in some configurations, at id 3 (DN)
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kIIvxVideoRamSizes, 2,
        kIIvxMonitors, 2,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
    },
    {
        // the iivi: the iivx at 15.6672 MHz, no cache, fpu optional (DN)
        MachineKind::MacintoshIIvi, "iivi", "Macintosh IIvi", "MC68030",
        /*romSize*/ 1024u * 1024,
        kIIvxRamSizes, 6, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        // a cd-rom in some configurations, at id 3 (DN)
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kIIvxVideoRamSizes, 2,
        kIIvxMonitors, 2,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
    },
    {
        // the performa 600: the iivx at 31.3344 MHz, no cache, fpu optional (DN)
        MachineKind::MacintoshPerforma600, "performa600", "Macintosh Performa 600", "MC68030",
        /*romSize*/ 1024u * 1024,
        kIIvxRamSizes, 6, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        // a cd-rom in some configurations, at id 3 (DN)
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kIIvxVideoRamSizes, 2,
        kIIvxMonitors, 2,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
    },
    {
        // the powerbook 140: one superdrive, no port, a panel, its own pmgr (DN)
        MachineKind::MacintoshPowerBook140, "pb140", "Macintosh PowerBook 140",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook140RamSizes, 4, 2u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,  // the Power Manager turns the system off (DN)
        nullptr, 0,  // no VRAM to fit
        nullptr, 0,  // the panel is its only display
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
    },
    {
        // the powerbook 170: the 140's board at 25 MHz with a 68882 (DN)
        MachineKind::MacintoshPowerBook170, "pb170", "Macintosh PowerBook 170",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook140RamSizes, 4, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
    },
    {
        // the powerbook 145: the 140's board at 25 MHz, no fpu (DN)
        MachineKind::MacintoshPowerBook145, "pb145", "Macintosh PowerBook 145",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook140RamSizes, 4, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
    },
    {
        // the powerbook 145B: the 145 with 4 MB on board (DN)
        MachineKind::MacintoshPowerBook145B, "pb145b", "Macintosh PowerBook 145B",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook145BRamSizes, 3, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
    },
    {
        // the powerbook 160: 25 MHz, 4-14 MB, a 640 x 400 grey panel (DN)
        MachineKind::MacintoshPowerBook160, "pb160", "Macintosh PowerBook 160",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook160RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ true,
    },
    {
        // the powerbook 180: the 160's board at 33 MHz with a 68882 (DN)
        MachineKind::MacintoshPowerBook180, "pb180", "Macintosh PowerBook 180",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook160RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ true,
    },
    {
        // the powerbook 165: the 160 at 33 MHz, scsi disk mode (DN)
        MachineKind::MacintoshPowerBook165, "pb165", "Macintosh PowerBook 165",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook160RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ true,
    },
    {
        // the powerbook 165c: 33 MHz, a 68882, a colour panel with its own rom (DN)
        MachineKind::MacintoshPowerBook165c, "pb165c", "Macintosh PowerBook 165c",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook160RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ true,
        /*panelDeclarationRom*/ true,
    },
    {
        // the powerbook 180c: the 165c with an active matrix panel (DN)
        MachineKind::MacintoshPowerBook180c, "pb180c", "Macintosh PowerBook 180c",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook160RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ true,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ true,
        /*panelDeclarationRom*/ true,
    },
    {
        // the color classic: 4-10 MB, 256-512 KB vram, 512 x 384, a pds, cuda (DN)
        MachineKind::MacintoshColorClassic, "colorclassic", "Macintosh Color Classic",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kLcIIRamSizes, 4, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kColorClassicVideoRamSizes, 2,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,
    },
    {
        // the twiggy prototype: the 128k's board, a 64 KB rom, one bay
        MachineKind::MacintoshTwiggy, "twiggy", "Twiggy",
        "MC68000",
        /*romSize*/ 64u * 1024,
        kMac128RamSizes, 1, 128u * 1024,
        /*hasClassicKeyboard*/ true,
        /*hasQuadratureMouse*/ true,
        /*hasAdb*/ false,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        // two heads: the twiggy is double-sided
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ false,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ false,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ true,
    },
    {
        // the duo 210, experimental: 25 MHz, 4 MB plus a card, the floppy adapter (DN)
        MachineKind::MacintoshPowerBookDuo210, "duo210", "Macintosh PowerBook Duo 210",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBookDuoRamSizes, 4, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ true,  // the Duo Dock's (dockOption)
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ true,
    },
    {
        // the duo 230: the 210's board at 33 MHz (DN)
        MachineKind::MacintoshPowerBookDuo230, "duo230", "Macintosh PowerBook Duo 230",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBookDuoRamSizes, 4, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ true,  // the Duo Dock's (dockOption)
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ true,
    },
    {
        // the duo 250: the 230 with an active-matrix grey panel (DN)
        MachineKind::MacintoshPowerBookDuo250, "duo250", "Macintosh PowerBook Duo 250",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBookDuoRamSizes, 4, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ true,  // the Duo Dock's (dockOption)
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ true,
    },
    {
        // the duo 270c: the 230's board with the csc, colour and a 68882 (DN)
        MachineKind::MacintoshPowerBookDuo270c, "duo270c", "Macintosh PowerBook Duo 270c",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBookDuo270cRamSizes, 5, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ true,  // the Duo Dock's (dockOption)
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ true,
    },
    {
        // the duo 280: an MC68LC040, the msc ii, a grey panel (DN)
        MachineKind::MacintoshPowerBookDuo280, "duo280", "Macintosh PowerBook Duo 280",
        "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kPowerBookDuo280RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ true,  // the Duo Dock's (dockOption)
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ true,
    },
    {
        // the duo 280c: the 280 with the 270c's colour panel (DN)
        MachineKind::MacintoshPowerBookDuo280c, "duo280c", "Macintosh PowerBook Duo 280c",
        "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kPowerBookDuo280RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook160Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ true,  // the Duo Dock's (dockOption)
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ true,
    },
    {
        // the powerbook 150: the duo 230's board, an ide disk, hdi-30 scsi (DN)
        // no sound input, video out, adb port, dock or disk mode
        MachineKind::MacintoshPowerBook150, "pb150", "Macintosh PowerBook 150", "MC68030",
        /*romSize*/ 1024u * 1024,
        kPowerBook150RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ false,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ true,
    },
    {
        // the lc iii: 25 MHz, 4-36 MB, vram simm, egret, a 114-pin pds (DN)
        MachineKind::MacintoshLCIII, "lciii", "Macintosh LC III", "MC68030",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        kLcIIIVideoRamSizes, 2,
        kLcIIIMonitors, 5,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,
    },
    {
        // the centris 610: MC68LC040 at 20 MHz, optional ethernet, one pds (DN)
        MachineKind::MacintoshCentris610, "centris610", "Macintosh Centris 610",
        "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kCentris610RamSizes, 12, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,  // "an internal CD-ROM drive included in some configurations" (DN ch. 5)
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsE, 1,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ true,
        /*lc040Option*/ false,
    },
    {
        // the centris 650: MC68040 at 25 MHz, four simms, slots $C-$E (DN)
        MachineKind::MacintoshCentris650, "centris650", "Macintosh Centris 650",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kCentris650RamSizes, 32, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,  // the same bay as the 610 (DN ch. 5)
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ true,
        /*lc040Option*/ true,
    },
    {
        // the quadra 610: the centris 610 at 25 MHz (Quadra 610/650 DN)
        MachineKind::MacintoshQuadra610, "quadra610", "Macintosh Quadra 610",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kCentris610RamSizes, 12, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,  // as the Centris 610's (Quadra 610/650 DN)
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsE, 1,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ true,
        /*lc040Option*/ true,
    },
    {
        // the quadra 650: the centris 650 at 33 MHz, ethernet always (DN)
        MachineKind::MacintoshQuadra650, "quadra650", "Macintosh Quadra 650",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kCentris650RamSizes, 32, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,  // the Centris 650's bay
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
    },
    {
        // the quadra 800: 33.33 MHz, 8 MB, slots $C-$E, ethernet (Centris DN)
        MachineKind::MacintoshQuadra800, "quadra800", "Macintosh Quadra 800",
        "MC68040",
        /*romSize*/ 1024u * 1024,
        kQuadra800RamSizes, 28, 8192u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        kNuBusSlotsCDE, 3,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
    },
    {
        // the lc 475: MC68LC040 at 25 MHz, the lc iii's sums, cuda, an lc pds (DN)
        // an fpu is an MC68040 in the socket
        MachineKind::MacintoshLC475, "lc475", "Macintosh LC 475", "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,  // "accepts PDS cards designed for the Macintosh LC series"
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
    },
    {
        // the quadra 605: the lc 475's board, CPUID_2 strapped the other way
        MachineKind::MacintoshQuadra605, "quadra605", "Macintosh Quadra 605", "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ false,
        kCentrisVideoRamSizes, 2,
        kCentrisMonitors, 8,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,  // the LC 475's slot
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
    },
    {
        // the lc 575: MC68LC040 at 33 MHz, a built-in display, cd through the dfac ii (DN)
        // cuda with soft power; an fpu is an MC68040 in the socket
        MachineKind::MacintoshLC575, "lc575", "Macintosh LC 575", "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kCentrisVideoRamSizes, 2,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,  // "1 I/O slot (compatible with Macintosh LC series PDS cards)"
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ true,
        /*internalIdeDrive*/ false,
        /*commSlotEthernet*/ true,
    },
    {
        // the lc 550: the lc 520's board at 33 MHz (DN; service manual 1.5.8)
        MachineKind::MacintoshLC550, "lc550", "Macintosh LC 550", "MC68030",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        // the AppleCD 300i at scsi id 3 (LC 520 DN)
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kLcIIIVideoRamSizes, 2,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ true,
    },
    {
        // the lc 520: the board at 25 MHz, the AppleCD 300i (its Service Source)
        MachineKind::MacintoshLC520, "lc520", "Macintosh LC 520", "MC68030",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kLcIIIVideoRamSizes, 2,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ true,
    },
    {
        // the color classic ii: the lc 550's board in the color classic's case
        // 512 x 384, 256-512 KB vram, no cd-rom (its Service Source)
        MachineKind::MacintoshColorClassicII, "colorclassic2", "Macintosh Color Classic II",
        "MC68030",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kColorClassicVideoRamSizes, 2,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ true,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
    },
    {
        // the macintosh tv: the color classic's design at 32 MHz (Service Source)
        // 4-8 MB, 512K vram, cd-rom, no expansion slot; tuner not modelled
        MachineKind::MacintoshTV, "mactv", "Macintosh TV", "MC68030",
        /*romSize*/ 1024u * 1024,
        kMacTvRamSizes, 4, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kMacTvVideoRamSizes, 1,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ true,
    },
    {
        // the lc 630: MC68LC040 at 33 MHz, ide disk, optional cd-rom, cuda (DN)
        MachineKind::MacintoshLC630, "lc630", "Macintosh LC 630", "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ true,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kValkyrieVideoRamSizes, 1,
        kValkyrieMonitors, 4,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ true,
        /*commSlotEthernet*/ true,
    },
    {
        // the quadra 630: the lc 630 with an MC68040 (DN)
        MachineKind::MacintoshQuadra630, "quadra630", "Macintosh Quadra 630", "MC68040",
        /*romSize*/ 1024u * 1024,
        kLcIIIRamSizes, 7, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kValkyrieVideoRamSizes, 1,
        kValkyrieMonitors, 4,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ true,
        /*commSlotEthernet*/ true,
    },
    {
        // the lc 580: MC68LC040 at 33 MHz, 4-52 MB, built-in display (Service Source)
        // no source says the cpu is socketed: no fpu option
        MachineKind::MacintoshLC580, "lc580", "Macintosh LC 580", "MC68LC040",
        /*romSize*/ 1024u * 1024,
        kLc580RamSizes, 19, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kValkyrieVideoRamSizes, 1,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ true,
        /*commSlotEthernet*/ true,
    },
    {
        // the quadra 840av, in bring-up: MC68040 at 40 MHz (DN)
        // what is not built is not offered: nubus, monitors
        MachineKind::MacintoshQuadra840AV, "quadra840av", "Macintosh Quadra 840AV", "MC68040",
        /*romSize*/ 2048u * 1024,
        kQuadra840avRamSizes, 27, 8192u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        kQuadra840avVideoRamSizes, 2,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,  // MACE
    },
    {
        // the centris 660av: 25 MHz, one slot, 4 MB soldered (DN)
        MachineKind::MacintoshCentris660AV, "centris660av", "Macintosh Centris 660AV", "MC68040",
        /*romSize*/ 2048u * 1024,
        kCentris610RamSizes, 12, 4096u * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ false,
        /*hasCdRom*/ true,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ true,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ true,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ false,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ true,  // MACE
    },    {
        // the powerbook 520: MC68LC040 at 25/50 MHz, grey panel (DN table 3-6)
        // experimental: its power manager's program
        MachineKind::MacintoshPowerBook520, "pb520", "Macintosh PowerBook 520", "MC68LC040",
        /*romSize*/ 2048u * 1024,
        kPowerBook500RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,  // the ROM file holding its program (experimental)
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,  // SONIC not fitted yet
    },
    {
        // the 520 with the dualscan colour panel (DN table 3-6)
        MachineKind::MacintoshPowerBook520c, "pb520c", "Macintosh PowerBook 520c", "MC68LC040",
        /*romSize*/ 2048u * 1024,
        kPowerBook500RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,  // the ROM file holding its program (experimental)
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,  // SONIC not fitted yet
    },
    {
        // 33/66 MHz, the active-matrix grey panel (DN table 3-6)
        MachineKind::MacintoshPowerBook540, "pb540", "Macintosh PowerBook 540", "MC68LC040",
        /*romSize*/ 2048u * 1024,
        kPowerBook500RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,  // the ROM file holding its program (experimental)
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,  // SONIC not fitted yet
    },
    {
        // 33/66 MHz, the active-matrix colour panel (DN table 3-6)
        MachineKind::MacintoshPowerBook540c, "pb540c", "Macintosh PowerBook 540c", "MC68LC040",
        /*romSize*/ 2048u * 1024,
        kPowerBook500RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ true,  // the ROM file holding its program (experimental)
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        nullptr, 0,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,  // SONIC not fitted yet
    },
    {
        // the powerbook 190: MC68LC040 at 33/66 MHz, ide, the bay, hdi-30 (DN)
        // its rom downloads the power manager's program
        MachineKind::MacintoshPowerBook190, "pb190", "Macintosh PowerBook 190", "MC68LC040",
        /*romSize*/ 2048u * 1024,
        kPowerBook190RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,  // its ROM downloads the program
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook190Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ true,
        /*commSlotEthernet*/ false,
        /*expansionBay*/ true,
        /*videoCardOption*/ true,
    },
    {
        // the 190cs: the colour panel (DN table 1-1)
        MachineKind::MacintoshPowerBook190cs, "pb190cs", "Macintosh PowerBook 190cs", "MC68LC040",
        /*romSize*/ 2048u * 1024,
        kPowerBook190RamSizes, 6, 4u * 1024 * 1024,
        /*hasClassicKeyboard*/ false,
        /*hasQuadratureMouse*/ false,
        /*hasAdb*/ true,
        /*internalFloppyDrives*/ 1,
        /*hasExternalFloppyPort*/ false,
        /*doubleSidedFloppy*/ true,
        /*hasScsi*/ true,
        /*hasScsiPseudoDmaHoldoff*/ true,
        /*hasCdRom*/ false,
        /*hasSound*/ true,
        /*hasExpansionSlot*/ false,
        /*hasBusErrorWatchdog*/ false,
        /*busErrorWatchdogMilliseconds*/ 0,
        /*videoOnLogicBoard*/ true,
        /*videoRomOnLogicBoard*/ false,
        /*powerManagerRom*/ false,
        /*egretRom*/ false,
        /*fpuCardOption*/ false,
        /*hasSoundInput*/ true,
        /*softPowerOff*/ true,
        nullptr, 0,
        kPowerBook190Monitors, 6,
        /*brightnessSlider*/ false,
        /*powerAdapter*/ true,
        /*hasExternalScsiBus*/ false,
        /*twiggyDrive*/ false,
        nullptr, 0,
        /*pdsCardOption*/ false,
        /*builtInEthernet*/ false,
        /*scsiDiskMode*/ false,
        /*panelDeclarationRom*/ false,
        /*dockOption*/ false,
        /*optionalEthernet*/ false,
        /*lc040Option*/ false,
        /*cdAudioThroughCodec*/ false,
        /*internalIdeDrive*/ true,
        /*commSlotEthernet*/ false,
        /*expansionBay*/ true,
        /*videoCardOption*/ true,
    },
};

inline const MachineProfile& profileFor(MachineKind kind) {
    for (const MachineProfile& p : kMachineProfiles)
        if (p.kind == kind) return p;
    return kMachineProfiles[0];
}

// a machine by --machine name; null if unknown
inline const MachineProfile* profileForId(const std::string& id) {
    for (const MachineProfile& p : kMachineProfiles)
        if (id == p.id) return &p;
    return nullptr;
}

}  // namespace happymac
