<p align="center">
  <img src="images/happymac_wordmark.png" width="500" alt="HappyMac">
</p>
<p align="center">
  <img src="images/demo.png" width="450" alt="HappyMac running Mac OS 8.1 on the Macintosh Quadra 840AV">
</p>
<p align="center">
  <em>HappyMac running Mac OS 8.1 on an emulated Macintosh Quadra 840AV.</em>
</p>

## Introduction
> [!WARNING]
> HappyMac in its current state is not perfect and therefore, the emulator has a small chance to be unstable, and some machines could be slow on lower-end computers. For the development status of each machine, you may check [here](https://github.com/niighth4wk/happymac/blob/main/status.md).

### What is HappyMac?
HappyMac is a **hardware-accurate** Macintosh emulator capable of emulating various Motorola 68k and PowerPC Macintosh systems, aiming to run classic Macintosh software exactly as the original hardware did.
### Compatibility
HappyMac supports computers utilizing the **x64** architecture running **Windows 10, version 1809** or later. A Linux release also exists, though it has undergone less testing than the Windows one. To run it, a Linux distribution with **glibc 2.34 or later with support for Qt 6.2 and above** is required.

## Installation
HappyMac comes with precompiled binaries that you can download [here](https://github.com/niighth4wk/happymac/releases/tag/stable). Simply download the release of your choice, extract it, and run the `happymac` executable. Keep in mind this project does not provide any ROMs, firmware, installation media or any other software to avoid copyright issues. You must provide them yourself.

To try out the absolute latest features that haven't been implemented into a stable release yet, you may check out the development builds [here](https://github.com/niighth4wk/happymac/releases/tag/dev). Be warned that these builds may have undiscovered bugs that are yet to be fixed!

*(On Linux, you may have to install Qt 6.2 or higher and ALSA for sound support using your package manager of choice before launching the application. You may also have to run `chmod` to make the application executable.)*

## Usage
### Emulator
Running `happymac` opens the **Machine Manager**. Creating a machine is straightforward. Simply navigate to **File > New Machine**, adjust and tweak the machine's preferences to your liking, then start it with **Machine > Start**.

By default, created machines land inside of `Documents/HappyMac` (unless you choose another location, this setting can be adjusted via the Machine Manager preferences). This folder holds its settings, parameter RAM, and screenshots. 
### Disk Browser
HappyMac ships with a neat little thing called the **Disk Browser**. As the name says, it allows you to browse HFS, HFS+, System V, and other Macintosh disks via a Finder-like interface, allowing you to modify writable disks to your liking without starting up the machine. You may access it by navigating to **File > Open Disk Image...** inside the Machine Manager, or by clicking **Browse...** in the Hard Disks, Floppy, or CD-ROM tabs in machine settings, as long as a valid disk image is selected.

## Building
Building requires CMake 3.21 or later, Ninja, a C++20 compiler, such as GCC 11 or later, and Qt 6.2 (use the MinGW build for Windows!) and above. While optional, Qt Svg is recommended to be installed for images and the such to display properly. The build commands listed below assume Qt 6.8.3 is installed, with the `Qt` directory stored inside of the C:\ drive on Windows.

**Windows:**

Compiling on Windows requires the MSYS2 **MINGW64** shell, with the MinGW versions of the compiler, CMake and Ninja. MSYS2's plain `cmake` and `ninja` packages cannot read Windows paths, so install these instead, remove the plain ones if you have them, and run `hash -r` (or open a new shell) to clear cache.
```
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja
pacman -R cmake ninja
hash -r
```
Qt itself comes from [Qt's online installer](https://www.qt.io/download-qt-installer-oss) (choose *Qt 6.8.3 > MinGW 64-bit*). Place the source code somewhere you are comfortable with and navigate to it. Run the following commands inside that folder:
```
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/mingw_64
cmake --build build
cmake --build build --target portable
```
If done correctly, the compiled binaries, alongside its dependencies, should appear in `build/HappyMac`.

**Linux:**

Compiling on Linux requires you to open your favorite terminal of choice, navigate to the source code directory, and run the following commands inside that directory. These build commands were tested inside of **Ubuntu 22.04**, but you may adjust package names and package installation accordingly.
```
sudo apt install build-essential cmake ninja-build qt6-base-dev libqt6svg6-dev libgl-dev
cmake -S . -B build -G Ninja
cmake --build build
```
If you use Qt's own installer instead, add `-DCMAKE_PREFIX_PATH=$HOME/Qt/6.8.3/gcc_64` to the first `cmake` command. If done correctly, the compiled binary should appear in `build`.

Sound on Linux goes through ALSA, which PulseAudio and PipeWire desktops route to their own output. Without ALSA, the machine runs silent. HappyMac prefers X11 as mouse capture may not work as intended on a Wayland system (although XWayland works fine). Set `QT_QPA_PLATFORM` to choose otherwise.

Adding `-DHAPPYMAC_RUNNER=ON` to the first `cmake` command also builds `happymac-run`, an optional, headless diagnostic runner for development and debugging.

**Building a profile-guided build:**

A profile-guided build allows you to build a faster version of the emulator by training the compiler on which parts of the code run the most for the best optimizations. If you want the best results when it comes to performance, you can follow a guide on how to do a profile-guided build [here](https://github.com/niighth4wk/happymac/blob/main/docs/pgo-build.md).

## Transparency and usage of AI

Especially with today's generation, telling apart whether the code you see here is human-made or AI-generated could be quite difficult. Therefore it would make sense to mention that most of the code related to this project was co-developed with **Claude Opus 5.5**.

Due to this, I recommend you do not use this as reference for any other projects, despite a real human reviewing the code afterwards and guiding it with proper references, implementations, and concepts to work on, AI-generated code should never be trusted, and if anyone is willing to help rewrite the code with authentic human code, then that would be a good help.

If you refuse to use this application due to the sole factor that AI was used during development, then I won't blame you, I respect your opinion, and I reckon you search for another emulator for your needs. This is simply just a passion project of mine that I never thought would get this large, and at first, never thought of releasing it in the first place.

## License
Copyright © 2026 The HappyMac authors

HappyMac is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

HappyMac is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with HappyMac, in the file `LICENSE`. If not, see <https://www.gnu.org/licenses/>.

Apple, Macintosh, PowerBook, Mac OS and the names of Apple's products are trademarks of Apple Inc., registered in the U.S. and other countries. HappyMac is not affiliated with, authorized or endorsed by Apple Inc.

## Third-party software
The program uses Qt, under the GNU Lesser General Public License version 3, and on Windows ships with the GCC runtime libraries. Some of its tables are derived from the Unicode Character Database and Apple's Mac OS encoding mapping tables. See `THIRD-PARTY-NOTICES.txt` and the `licenses` folder.
