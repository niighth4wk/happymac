# HappyMac Machine Status

As of the time writing this file, HappyMac currently emulates 64 Motorola 68k machines and 31 PPC machines, and 68 PPC machines if we count each speed configuration. The following is the status for each one:

| Status | Meaning |
|--------|---------|
| **Complete** | Nearly everything works and has been implemented. Either everything has been modelled or only an extremely small part of the machine is left. |
| **Usable** | Runs well for everyday use, but a part of the machine that you might notice is missing or only partly modelled. |
| **Incomplete** | Runs, but large parts of the machine are missing. |
| **Experimental** | Runs only because the emulator fills in a part whose real firmware (or component) is not publicly available. It behaves like the real thing, but doesn't follow real hardware. |

# Motorola 68k machines

> [!WARNING]
> *Machines with a 68040 processor need a faster PC than the other 68k machines, and may run slower than the real ones on a low-end PC.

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
| Macintosh IIvx | Complete | |
| Macintosh IIvi | Complete | |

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
| Macintosh Centris 660AV | Usable\* | No video input, sound input or GeoPort. |

## Macintosh Quadra family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Quadra 605 | Complete\* | |
| Macintosh Quadra 610 | Complete\* | |
| Macintosh Quadra 630 | Complete\* | Only the Ethernet card is available for the communication slot. No SVGA monitor. |
| Macintosh Quadra 650 | Complete\* | |
| Macintosh Quadra 700 | Complete\* | On the 12-inch RGB monitor, black and white (one bit) is not shown correctly. |
| Macintosh Quadra 800 | Complete\* | |
| Macintosh Quadra 840AV | Usable\* | No video input, sound input or GeoPort. |

## Macintosh Performa family

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Performa 600 | Complete | |

## Portable Macintosh

| Machine | Status | Notes |
|---------|--------|-------|
| Macintosh Portable | Complete | |
| Macintosh PowerBook 100 | Usable | The internal modem is not available, and the battery gauge reads its charge only approximately. |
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
| Twiggy | Usable | 1983 Macintosh Prototype. Newer 400K disks may not work. |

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
| Macintosh PowerBook 190\* | Experimental | Its Power Manager runs the PowerBook 5300's program, as its own ROM sends it. The chip's mask ROM is the emulator's own. PC Card slots take a CompactFlash card (a disk image) or an SRAM card. |
| Macintosh PowerBook 190cs\* | Experimental | As the PowerBook 190. |

# PowerPC machines

> [!NOTE]
> The PowerPC cores mimic the real hardware closely, caches included. On a relatively new PC, most of these machines keep up with how real machines perform. The fastest models may fall behind in busy programs. If a machine is slow, leave "Run the machine with JIT" on, and try the experimental "Estimate the processor's timing" (PowerPC 603, 604 and G3) or the "faster processor" option. These machines are only available in development builds.

> [!WARNING]
> The experimental "faster processor" setting is not perfect. It may unintentionally break certain functions/checks that require the machine to run at its ordinary speed. Use this feature only when required.

## Power Macintosh 4000 series

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 4400 (200) | Usable | No video acceleration. |

## Power Macintosh 5000 series

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 5200 (75) | Usable | The video-in and TV cards are not available. |
| Power Macintosh 5260 (100/120) | Usable | As the 5200. The L2 cache is always fitted. |
| Power Macintosh 5400 (100/120) | Usable | Only the Ethernet card is available for the communication slot. The video input, TV tuner and SRS surround sound are not available. |
| Power Macintosh 5500 (225/250) | Usable | 3D acceleration at thousands and millions of colours. No television tuner or video input. |

## Power Macintosh 6000 series

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 6100 (60/66) | Usable | The video expansion (HPV) card, the AV card and the DOS card are not available. |
| Power Macintosh 6200 (75) | Usable | The video-in and TV cards are not available. |
| Power Macintosh 6400 (180/200) | Usable | Only the Ethernet card is available for the communication slot. The video input, TV tuner and SRS surround sound are not available. |
| Power Macintosh 6500 (225/250/275/300) | Usable | 3D acceleration at thousands and millions of colours. No television tuner or video input. |

## Power Macintosh 7000 series

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 7100 (66/80) | Usable | The AV card is not available. |
| Power Macintosh 7200 (75/90) | Usable | Of the PCI cards, only Apple's Mach64 graphics card is available. |
| Power Macintosh 7300 (166/180/200) | Usable | May run slower than the real machine in busy programs. |
| Power Macintosh 7500 (100) | Usable | The video input takes a picture, a movie (without its sound) or a camera, and on Linux, a picture only. |
| Power Macintosh 7600 (120/132/200) | Usable | As the 7500. The 200 MHz model may run slower than the real machine in busy programs. |

## Power Macintosh 8000 series

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 8100 (80/100/110) | Usable | The AV card is not available. |
| Power Macintosh 8500 (120/132/150/180) | Usable | The video input takes a picture, a movie (without its sound) or a camera, and on Linux, a picture only. The television output needs 4 MB of video RAM. The 180 MHz model may run slower than the real machine in busy programs. |
| Power Macintosh 8600 (200/250/300) | Usable | The video input and television output are as the 8500's. May run slower than the real machine in busy programs. On the 250 and 300 MHz models, the speed of the inline cache is an estimate. |

## Power Macintosh 9000 series

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh 9500 (120/132/150/200) | Usable | Needs a PCI graphics card's ROM. Only Apple's Mach64 graphics card is available. |
| Power Macintosh 9600 (200/300/350) | Usable | As the 9500. The two-processor 9600/200MP is not available. On the 300 and 350 MHz models, the speed of the inline cache is an estimate. |

## Power Macintosh G3 family

| Machine | Status | Notes |
|---------|--------|-------|
| Power Macintosh G3 (233/266/300/333) | Usable | Runs slower than the real machine in busy programs. You may enable the experimental "Estimate the processor's timing" to increase speed. 3D acceleration at thousands and millions of colours. The audio/video card takes a picture, a movie (without its sound) or a camera (on Linux, a picture only), and has no television output. |
| Power Macintosh G3 All-in-one (233/266) | Usable | As the G3. |

## Workgroup Server family

| Machine | Status | Notes |
|---------|--------|-------|
| Workgroup Server 9150 (80/120) | Usable | The key switch is always on. |

## Experimental

| Machine | Status | Notes |
|---------|--------|-------|
| PowerBook 5300 (100) | Experimental | Its Power Manager runs the program in the machine's own ROM. PC Card slots take a CompactFlash card (a disk image) or an SRAM card. |
| PowerBook 5300cs (100) | Experimental | As the 5300. |
| PowerBook 5300c (100) | Experimental | As the 5300. |
| PowerBook 5300ce (117) | Experimental | As the 5300. |
| PowerBook 1400cs (117/133/166) | Experimental | As the 5300. The expansion bay takes the CD-ROM drive module. |
| PowerBook 1400c (117/133/166) | Experimental | As the 1400cs. |
| PowerBook 3400c (180/200/240) | Experimental | PC Card slots take a CompactFlash card (a disk image) or an SRAM card and other PC Cards are not available. The Ethernet and modem card is available although the modem has no telephone line. An external monitor connected while it runs is used after the next sleep or restart. |
| PowerBook G3 ("Kanga") | Experimental | As the 3400c, and slower than the real machine in busy programs, as the Power Macintosh G3. |
| PowerBook Duo 2300c (100) | Experimental | As the 5300. The Duo Dock is available without its NuBus slots. |

*Last Updated 12/28/2026*
