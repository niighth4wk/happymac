# HappyMac Machine Status

As of the time writing this file, HappyMac currently emulates 64 Motorola 68k machines and 7 PPC machines. The following is the status for each one:

| Status | Meaning |
|--------|---------|
| **Complete** | Nearly everything works and has been implemented. Either everything has been modelled or only an extremely small part of the machine is left. |
| **Usable** | Runs well for everyday use, but a part of the machine that you might notice is missing or only partly modelled. |
| **Incomplete** | Runs, but large parts of the machine are missing. |
| **Experimental** | Runs only because the emulator fills in a part whose real firmware (or component) is not publicly available. It behaves like the real thing, but doesn't follow real hardware. |

# Motorola 68k machines

> [!WARNING]
> *Machines with a 68040 processor may run slower and are not optimized for low-end PCs just yet. Speeding up the 68040 core is ongoing work.

## Compact Macintosh

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh 128K | Complete | |
| Macintosh 512K | Complete | |
| Macintosh 512Ke | Complete | |
| Macintosh Plus | Complete | |
| Macintosh SE | Complete | |
| Macintosh SE FDHD | Complete | |
| Macintosh SE/30 | Complete | |
| Macintosh Classic | Complete | The screen's brightness control does not dim the picture. |
| Macintosh Classic II | Complete | The screen's brightness control does not dim the picture. |
| Macintosh Color Classic | Usable | The sound chip's volume levels and playthrough are not modelled, and the brightness and contrast controls do not change the picture. |
| Macintosh Color Classic II | Usable | The CD-ROM drive's sound is not heard, and the brightness and contrast controls do not change the picture. |

## Macintosh II family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh II | Complete | |
| Macintosh II FDHD | Complete | |
| Macintosh IIx | Complete | |
| Macintosh IIcx | Complete | |
| Macintosh IIci | Complete | |
| Macintosh IIsi | Complete | |
| Macintosh IIfx | Usable | Two of the ROM's own start-up tests fail (although the machine starts anyway), and some of its I/O processors' registers are not modelled. |
| Macintosh IIvx | Complete | VGA monitors are not offered. |
| Macintosh IIvi | Complete | VGA monitors are not offered. |

## Macintosh LC family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh LC | Complete | |
| Macintosh LC II | Complete | |
| Macintosh LC III | Complete | |
| Macintosh LC 475 | Complete\* | |
| Macintosh LC 520 | Usable | The CD-ROM drive's sound is not heard. |
| Macintosh LC 550 | Complete | The contrast buttons do not change the picture. |
| Macintosh LC 575 | Complete\* | The contrast buttons do not change the picture. |
| Macintosh LC 580 | Usable\* | The external video card and the video-in card are not available. |
| Macintosh LC 630 | Complete\* | Only the Ethernet card is available for the communication slot. No SVGA monitor. |

## Macintosh Centris family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Centris 610 | Complete\* | |
| Macintosh Centris 650 | Complete\* | |
| Macintosh Centris 660AV | Usable\* | No video input, sound input or GeoPort, and its NuBus slot is not available. |

## Macintosh Quadra family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Quadra 605 | Complete\* | |
| Macintosh Quadra 610 | Complete\* | |
| Macintosh Quadra 630 | Complete\* | Only the Ethernet card is available for the communication slot. No SVGA monitor. |
| Macintosh Quadra 650 | Complete\* | |
| Macintosh Quadra 700 | Complete\* | On the 12-inch RGB monitor, black and white (one bit) is not shown correctly. |
| Macintosh Quadra 800 | Complete\* | |
| Macintosh Quadra 840AV | Usable\* | No video input, sound input or GeoPort, and its NuBus slots are not available. |

## Macintosh Performa family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Performa 600 | Complete | |

## Portable Macintosh

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Portable | Complete | |
| Macintosh PowerBook 100 | Usable | SCSI disk mode and the internal modem are not available, and the battery gauge reads its charge only approximately. |
| Macintosh PowerBook 140 | Complete | The internal modem slot is empty. |
| Macintosh PowerBook 145 | Complete | The internal modem slot is empty. |
| Macintosh PowerBook 145B | Complete | The internal modem slot is empty. |
| Macintosh PowerBook 170 | Complete | The internal modem slot is empty. |
| Macintosh PowerBook 160 | Complete | The internal modem slot is empty. External video mirroring is untested. |
| Macintosh PowerBook 165 | Complete | The internal modem slot is empty. |
| Macintosh PowerBook 180 | Complete | The internal modem slot is empty. External video mirroring is untested. |
| Macintosh PowerBook 165c | Usable | The color display controller is partly modelled. No hardware cursor, and the panel's own settings do nothing. |
| Macintosh PowerBook 180c | Usable | The color display controller is partly modelled. No hardware cursor, and the panel's own settings do nothing. |

## Other

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh TV | Usable | The TV portion of it (TV Tuner, video input, remote control, CD-ROM sound) are not available. |
| Twiggy | Usable | 1983 Macintosh Prototype. Newer 400K disks may not work. 

## Experimental

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Quadra 900\* | Experimental | Uses the Egret microcontroller's firmware in place of the original Caboose firmware, which is not available. |
| Macintosh Quadra 950\* | Experimental | Uses the Egret microcontroller's firmware in place of the original Caboose firmware, which is not available. |
| Macintosh PowerBook Duo 210 | Experimental | The Power Manager's 512-byte mask ROM is made up by the emulator. Apple's is not available. The Duo Dock is available without its NuBus slots, and the MiniDock is not available. |
| Macintosh PowerBook Duo 230 | Experimental | As the Duo 210. |
| Macintosh PowerBook Duo 250 | Experimental | As the Duo 210. |
| Macintosh PowerBook Duo 270c | Experimental | As the Duo 210. |
| Macintosh PowerBook Duo 280\* | Experimental | As the Duo 210. |
| Macintosh PowerBook Duo 280c\* | Experimental | As the Duo 210. |
| Macintosh PowerBook 150 | Experimental | The Power Manager's 512-byte mask ROM is made up by the emulator. Apple's is not available. |
| Macintosh PowerBook 190\* | Experimental | Its Power Manager runs the PowerBook 5300's program, as its own ROM sends it. The chip's mask ROM is the emulators own. No PC Card slots. |
| Macintosh PowerBook 190cs\* | Experimental | As the PowerBook 190. ||

# PowerPC machines

> [!NOTE]
> The PowerPC core is still young, and it mimics its real hardware closely, caches included, so the PowerPC machines are currently slow and only available in development builds. You can use the experimental "faster processor" option, together with the JIT, to make them faster.

> [!WARNING]
> The experimental "faster processor" setting is not perfect. It may unintentionally break certain functions/checks that require the machine to run at its ordinary speed. Use this feature only when required.

## Power Macintosh family

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 6100 | Usable | Runs slower than the real machine. The video expansion (HPV) card, the AV card and the DOS card are not available. |
| Power Macintosh 6100/66 | Usable | As the 6100. |
| Power Macintosh 7100 | Usable | Runs slower than the real machine. The AV card is not available. |
| Power Macintosh 7100/80 | Usable | As the 7100. |
| Power Macintosh 8100 | Usable | As the 7100. |
| Power Macintosh 8100/100 | Usable | As the 7100. |
| Power Macintosh 8100/110 | Usable | As the 7100. |

*Last Updated 12/22/2026*
