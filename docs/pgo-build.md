# Building a profile-guided build

A profile-guided build is a faster build of HappyMac, made by showing the compiler which parts of the code run most. The process involves running a special build of HappyMac that runs several machines and records what they use. The compiler then builds HappyMac again with that knowledge. The result behaves the same as the normal build, only faster.


Keep in mind that for some people, this could be a lengthy process that could take several minutes to do, so it is worth stating that **you do not need to build a profile-guided build to use HappyMac.** The normal build works the same, and the point of a profile-guided build is for squeezing out the last bit of speed. Measurements give about 6 to 14% less processor time on Windows, depending on the machine.

Luckily, a Python script that is designed for this specific process (`tools/pgo.py`) does everything, training included. It runs in the background so you could do other tasks while building.

## What you need

* Everything a normal build needs (see "Building" in the README), with **GCC** as the compiler, and **Python 3.8** or later. On Windows, install Python from the **MINGW64** shell with `pacman -S mingw-w64-x86_64-python`.
* About 1 GB of free disk space, and some minutes. The emulator is compiled twice during the build and runs up to seven machines, one for each processor type. The process could take quite a bit depending on your hardware.
* You must provide your own ROMs and disk images as stated below. HappyMac does not provide any of these to avoid copyright issues, but you may use the table below as a reference to determine whether you've acquired the right images.

### ROMs

To start training, you must have several ROM files and disk images prepared following the table below. Put the ROMs and firmware inside of one folder, anywhere you like. Subfolders are searched as well and file names do not matter as the script searches for a known checksum to determine whether a ROM is correct or not.

The table below is the recommended configuration for training:

| Machine | Processor | ROM checksum | Firmware | Disk |
|---------|---------------------|--------------|----------|------|
| Macintosh Plus | 68000 | `4D1F8172` | | System 7 |
| Macintosh IIci | 68030 | `368CADFE` | | System 7 |
| Macintosh Quadra 700 | 68040 | `420DBFF3` | | Mac OS 8.1 |
| Power Macintosh 6100/60 | PowerPC 601 | `9FEB69B3` | Cuda `341S0788` | Mac OS 8.1 |
| Power Macintosh 5400/100 | PowerPC 603e | `6F5724C0` | Cuda `341S0788` | Mac OS 8.1 |
| Power Macintosh 7600/120 | PowerPC 604 | `9630C68B` | Cuda `341S0788` | Mac OS 8.1 |
| Power Macintosh G3/233 | PowerPC 750 (G3) | `79D68D63` | Cuda `341S0060` | Mac OS 8.1 |


**Keep in mind that you do not need all of them.** The script trains every machine it has the files for and skips the rest. You may only train the processors you use, and a processor that was not trained runs about as fast as in a normal build. If you're not planning to train each machine, it is recommended to go for the Quadra 700 and one Power Macintosh (the G3 is recommended).

### Disks

While you don't exactly have to use System 7 and Mac OS 8.1 for training, before considering other options, it's worth researching whether the models you are training support whatever Mac OS/System Software release you are planning to use. We will use the following for this guide:

* **Mac OS 8.1**: The hard disk image that will be used for both a 68040 Macintosh and a Power Macintosh. When you install, choose Custom Setup and choose the option that allows you to install the system software for **any Macintosh**. A clean installation is recommended. Install it on a machine with a SCSI hard disk, such as the Quadra 700 or the Power Macintosh 6100, as a disk set up on an IDE machine may not start the others.
* **System 7**: This is optional for the two older machines as they cannot run Mac OS 8. Any version ranging from System 7.0 to 7.5.5 will do.

**Notes:**
* To ensure proper training, the machine you set up the disks on must be **properly shut down** to prevent the system from being blocked by a notice that it was not shut down properly while training.
* To prevent any accidental corruption, the script copies your disks separately to use for testing and deletes them afterwards once done.

## The steps
Use the same shell as for a normal build (MSYS2's **MINGW64** shell on Windows, any terminal on Linux), in the source folder.

1. See which machines your files can train:
   ```
   python3 tools/pgo.py --roms /path/to/roms --disk8 "/path/to/Mac OS 8.1.img" --disk7 "/path/to/System 7.img" --list
   ```
   If a machine is ready for training, it will display `ready` and what disk image it starts from, or if not, it will show what is missing.

2. Run it again without `--list`. On Windows, add `--qt C:/Qt/6.8.3/mingw_64` (or wherever Qt is installed). On Linux, you only need `--qt` if you use Qt's own installer.
   ```
   python3 tools/pgo.py --roms /path/to/roms --disk8 "/path/to/Mac OS 8.1.img" --disk7 "/path/to/System 7.img" --qt C:/Qt/6.8.3/mingw_64
   ```
   It builds the specialized version for recording, starts each machine for a while, and builds HappyMac again.

3. Once it is done, the finished program should be inside `build-pgo/HappyMac`. On Linux it uses your system's Qt, as the normal build does.

`--build FOLDER` uses another build folder. If the sources change, run the script again. Note that old recordings do not fit new code.

## If something goes wrong

* **"A profile-guided build needs GCC"**: CMake found another compiler. Add GCC to the front of your `PATH`, delete `build-pgo`, and try again.
* **A machine is skipped although you have its ROM**: the file may be byte-swapped, split in parts, or another revision. Compare its first four bytes with the table.
* **"stopped early"**: the machine did not run. The line below it says why. The others still count.
