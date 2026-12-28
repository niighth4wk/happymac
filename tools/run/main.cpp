// main.cpp - happymac-run, the headless diagnostic runner
// references: Inside Macintosh Vol I-IV (low memory, traps, the sound generator)

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "happymac/devices/system/real_time_clock.hpp"
#include "happymac/media/gcr_disk.hpp"
#include "happymac/media/mfm_disk.hpp"
#include "happymac/machines/floppy_bays.hpp"
#include "happymac/devices/floppy/swim.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
#include "arena.hpp"
#include "cdrom_attach.hpp"
#include <chrono>
#include <unordered_map>

#include "happymac/cpu/m68k/m68000_disasm.hpp"
#include "happymac/cpu/m6805/m68hc05.hpp"
#include "happymac/core/log.hpp"
#include "happymac/devices/sound/analog_signal_generator.hpp"
#include "happymac/machines/compact/macintosh_plus.hpp"
#include "happymac/machines/experimental.hpp"
#include "happymac/machines/compact/macintosh_128k.hpp"
#include "happymac/machines/other/macintosh_twiggy.hpp"
#include "happymac/machines/compact/macintosh_512k.hpp"
#include "happymac/machines/compact/macintosh_512ke.hpp"
#include "happymac/machines/compact/macintosh_se.hpp"
#include "happymac/machines/compact/macintosh_se_fdhd.hpp"
#include "happymac/machines/compact/macintosh_classic.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/core/version.hpp"

using namespace happymac;

namespace {

// roms/ beside the executable if there, else the build's
std::string romDirectory(const char* argv0) {
    std::string path = argv0 ? argv0 : "";
    const size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos) {
        const std::string beside = path.substr(0, slash) + "/roms";
        if (FILE* probe = std::fopen((beside + "/.").c_str(), "r")) {
            std::fclose(probe);
            return beside;
        }
        // a directory may not open as a file; try a member
        if (FILE* probe = std::fopen(
                (beside + "/4D1F8172 - MacPlus v3.ROM").c_str(), "rb")) {
            std::fclose(probe);
            return beside;
        }
    }
    return std::string(HAPPYMAC_ROM_DIR);
}

// the speaker's own format: 8-bit unsigned, a byte a scan line;
// two channels interleaved, left first
bool writeWave(const std::string& path, const std::vector<uint8_t>& samples,
               unsigned rate, unsigned channels = 1) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto put32 = [&](uint32_t v) {
        const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16),
                              uint8_t(v >> 24)};
        std::fwrite(b, 1, 4, f);
    };
    auto put16 = [&](uint16_t v) {
        const uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)};
        std::fwrite(b, 1, 2, f);
    };
    const uint32_t data = static_cast<uint32_t>(samples.size());
    std::fwrite("RIFF", 1, 4, f);
    put32(36 + data);
    std::fwrite("WAVEfmt ", 1, 8, f);
    put32(16);
    put16(1);  // pcm
    put16(uint16_t(channels));
    put32(rate);
    put32(rate * channels);  // byte rate: one byte a sample
    put16(uint16_t(channels));  // block align
    put16(8);  // bits per sample
    std::fwrite("data", 1, 4, f);
    put32(data);
    if (data) std::fwrite(samples.data(), 1, data, f);
    std::fclose(f);
    return true;
}

// a 16-bit pcm wave's first channel, full scale 1.0; empty if it is not one
std::vector<double> readWave16(const std::string& path) {
    std::vector<double> out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    std::vector<uint8_t> b;
    uint8_t chunk[4096];
    for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) b.insert(b.end(), chunk, chunk + n);
    std::fclose(f);
    auto at32 = [&](size_t i) { return uint32_t(b[i]) | uint32_t(b[i + 1]) << 8 | uint32_t(b[i + 2]) << 16 | uint32_t(b[i + 3]) << 24; };
    auto at16 = [&](size_t i) { return uint16_t(b[i] | b[i + 1] << 8); };
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) return out;
    unsigned channels = 0, bits = 0;
    for (size_t i = 12; i + 8 <= b.size();) {
        const uint32_t size = at32(i + 4);
        const size_t body = i + 8;
        if (body + size > b.size()) break;
        if (!std::memcmp(b.data() + i, "fmt ", 4) && size >= 16 && at16(body) == 1) {
            channels = at16(body + 2);
            bits = at16(body + 14);
        } else if (!std::memcmp(b.data() + i, "data", 4) && channels && bits == 16) {
            for (size_t s = body; s + 2 * channels <= body + size; s += 2 * channels)
                out.push_back(int16_t(at16(s)) / 32768.0);
        }
        i = body + size + (size & 1);
    }
    return out;
}

// 16 bits: cd audio mixed after the sound chip
bool writeWave16(const std::string& path, const std::vector<int16_t>& samples,
                 unsigned rate) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto put32 = [&](uint32_t v) {
        const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16),
                              uint8_t(v >> 24)};
        std::fwrite(b, 1, 4, f);
    };
    auto put16 = [&](uint16_t v) {
        const uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)};
        std::fwrite(b, 1, 2, f);
    };
    const uint32_t data = static_cast<uint32_t>(samples.size() * 2);
    std::fwrite("RIFF", 1, 4, f);
    put32(36 + data);
    std::fwrite("WAVEfmt ", 1, 8, f);
    put32(16);
    put16(1);  // pcm
    put16(1);  // mono
    put32(rate);
    put32(rate * 2);  // byte rate
    put16(2);  // block align
    put16(16);  // bits per sample
    std::fwrite("data", 1, 4, f);
    put32(data);
    for (int16_t s : samples) put16(uint16_t(s));
    std::fclose(f);
    return true;
}

bool writeBitmap(const std::string& path, const uint8_t* frame) {
    const int w = static_cast<int>(ClassicVideo::kVisiblePixelsPerLine);
    const int h = static_cast<int>(ClassicVideo::kVisibleLines);
    const int rowBytes = (w * 3 + 3) & ~3;
    const uint32_t pixelBytes = static_cast<uint32_t>(rowBytes) * h;
    const uint32_t fileSize = 54 + pixelBytes;

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto put32 = [&](uint32_t v) {
        const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16),
                              uint8_t(v >> 24)};
        std::fwrite(b, 1, 4, f);
    };
    auto put16 = [&](uint16_t v) {
        const uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)};
        std::fwrite(b, 1, 2, f);
    };
    std::fwrite("BM", 1, 2, f);
    put32(fileSize); put32(0); put32(54);
    put32(40); put32(static_cast<uint32_t>(w)); put32(static_cast<uint32_t>(h));
    put16(1); put16(24); put32(0); put32(pixelBytes);
    put32(2835); put32(2835); put32(0); put32(0);

    std::vector<uint8_t> row(static_cast<size_t>(rowBytes), 0);
    for (int y = h - 1; y >= 0; --y) {  // bmp rows run bottom up
        const uint8_t* line = frame + static_cast<size_t>(y) *
                                          ClassicVideo::kBytesPerLine;
        for (int x = 0; x < w; ++x) {
            const bool black = (line[x / 8] >> (7 - (x % 8))) & 1u;
            const uint8_t v = black ? 0x00 : 0xFF;
            row[static_cast<size_t>(x) * 3 + 0] = v;
            row[static_cast<size_t>(x) * 3 + 1] = v;
            row[static_cast<size_t>(x) * 3 + 2] = v;
        }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    return true;
}

// an os trap's name ($A000-$A01F, IM IV), or nullptr
// toolbox traps stay numbers: a wrong name is believed
inline const char* osTrapName(uint16_t word) {
    if ((word & 0xF8FFu) != (0xA000u | (word & 0x00FFu))) return nullptr;
    if ((word & 0x00FFu) > 0x32u) return nullptr;
    switch (word & 0x00FFu) {
        case 0x00: return "Open";       case 0x01: return "Close";
        case 0x02: return "Read";       case 0x03: return "Write";
        case 0x04: return "Control";    case 0x05: return "Status";
        case 0x06: return "KillIO";     case 0x07: return "GetVolInfo";
        case 0x08: return "Create";     case 0x09: return "Delete";
        case 0x0A: return "OpenRF";     case 0x0B: return "Rename";
        case 0x0C: return "GetFileInfo"; case 0x0D: return "SetFileInfo";
        case 0x0E: return "UnmountVol"; case 0x0F: return "MountVol";
        case 0x10: return "Allocate";   case 0x11: return "GetEOF";
        case 0x12: return "SetEOF";     case 0x13: return "FlushVol";
        case 0x14: return "GetVol";     case 0x15: return "SetVol";
        case 0x16: return "FInitQueue"; case 0x17: return "Eject";
        case 0x18: return "GetFPos";    case 0x19: return "InitZone";
        case 0x1B: return "SetZone";    case 0x1C: return "FreeMem";
        case 0x1E: return "NewPtr";     case 0x1F: return "DisposPtr";
        case 0x22: return "NewHandle";  case 0x23: return "DisposHandle";
        case 0x24: return "GetHandleSize"; case 0x25: return "SetHandleSize";
        case 0x29: return "HLock";      case 0x2A: return "HUnlock";
        case 0x2E: return "BlockMove";
        case 0x2F: return "PostEvent";  case 0x30: return "OSEventAvail";
        case 0x31: return "GetOSEvent"; case 0x32: return "FlushEvents";
        default: return nullptr;
    }
}

// whether `device` is in a --watch-device list; empty is none; NAME* is a prefix
bool watchedDevice(const std::string& list, const std::string& device) {
    size_t at = 0;
    while (at < list.size()) {
        const size_t comma = list.find(',', at);
        const size_t end = comma == std::string::npos ? list.size() : comma;
        if (list.compare(at, end - at, device) == 0) return true;
        if (end > at && list[end - 1] == '*' && device.compare(0, end - at - 1, list, at, end - at - 1) == 0)
            return true;
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return false;
}

struct Options {
    std::string rom;
    size_t ram = 1024 * 1024;
    // without --ram, the profile's default
    bool ramGiven = false;
    // --power-adapter, and --brightness HEX ($FF the top)
    bool powerAdapter = false;
    // --headphones: a plug in the sound out jack
    bool headphones = false;
    int brightness = -1;
    // --no-battery, and --battery-charge PCT
    bool noBattery = false;
    double batteryCharge = -1.0;
    // --scsi-disk-adapter: a powerbook 160/180 in scsi disk mode
    bool scsiDiskAdapter = false;
    unsigned long long steps = 2'000'000;
    unsigned long long trace = 0;
    Address from = 0;
    bool haveFrom = false;
    std::string screenshot;
    Address watchFrom = 0;
    bool watching = false;
    std::string disk;
    unsigned diskId = 0;
    // --disk-extra ID:FILE: another disk on --disk's bus
    std::vector<std::pair<unsigned, std::string>> extraDisks;
    // --cdrom ID:[FILE]: a cd-rom drive, with or without a disc
    std::vector<std::pair<unsigned, std::string>> cdroms;
    // --cdrom-vendor, --cdrom-product: every drive's INQUIRY strings
    std::string cdromVendor = ScsiCdRom::kDefaultCdVendor;
    std::string cdromProduct = ScsiCdRom::kDefaultCdProduct;
    bool diskExternal = false;  // --disk-bus external: the quadra 900's second bus
    std::string watchDevice;
    unsigned long long watchDeviceLimit = 60;
    // where the device log starts; the limit trims from the front
    unsigned long long watchDeviceAfter = 0;
    // the pc trail for the eject report; costs a compare an instruction
    unsigned ejectHistory = 0;
    // the latest line-a traps, for the eject report
    unsigned trapHistory = 0;
    // what calls this address, through the application's jump table
    Address callersOf = 0;
    // disassemble from here at the end: code the machine loaded
    Address disasmEnd = 0;
    unsigned disasmEndCount = 24;
    Experimental experimental;
    unsigned trapErrors = 0;
    bool watchOverlay = false;
    Address dumpFrom = 0;
    unsigned dumpWords = 64;
    unsigned long long findLong = 0;
    bool findLongGiven = false;
    Address watchWrite = 0;
    unsigned watchWriteSpan = 4;
    unsigned watchWriteTimes = 20;
    Address reportAt = 0;
    unsigned reportAtTimes = 3;
    std::vector<Address> reportMem;  // --report-mem: 32 words at each --report-at
    long long reportAtLong = -1;  // --report-at-long: only when the long at A7+8 matches
    unsigned long long traceBack = 0;  // --trace-back N: the last N instructions at --report-at
    // --watch-exception V,...: those vectors' exceptions (hosted only)
    std::vector<unsigned> watchException;
    unsigned watchExceptionTimes = 40;
    unsigned msrLog = 0;  // a powerpc machine: the last N msr changes, at the report
    bool nubHost = false;     // --nub-host: a debugger host on the modem port
    bool nubPackets = false;  // --nub-packets: and print each packet
    // --watch-syscall: only TRAP #0 calls with these D0 numbers
    std::vector<unsigned> watchSyscall;
    // disassemble from here when the drive ejects
    Address ejectDisasm = 0;
    unsigned ejectDisasmCount = 32;
    bool logSpeed = false;
    bool bench = false;
    bool debug = false;
    unsigned long long disassemble = 0;
    Address disassembleFrom = 0;
    // the machine; the plus by default
    std::string machine = "plus";
    std::string floppy;
    // a floppy with its write-protect tab open
    bool floppyReadOnly = false;
    // --floppy-bay N:KIND[:FILE]: fit an extra drive position
    struct BaySpec { unsigned index = 0; std::string kind; std::string file; };
    std::vector<BaySpec> floppyBays;
    // --floppy-write-back: decode and save the written floppy
    bool floppyWriteBack = false;
    // --run-while-off: keep running after the supply goes off
    bool runWhileOff = false;
    // --no-idle-skip: run every pass of an idle loop
    bool noIdleSkip = false;
    // --estimated-timing: the experimental mode of a 603, 604 or 750
    bool estimatedTiming = false;
    // --no-bursts: the host's loop around every instruction
    bool bursts = true;
    unsigned long long mouseAfter = 0;
    unsigned mouseRate = 0;
    int mousePending = 0;
    int mouseSupply = 3;
    std::string script;
    unsigned afterCommand = 0;
    // the clock's start, in seconds since 1904; default reproducible
    unsigned long long rtcSeconds = 0;
    bool haveRtcSeconds = false;
    // --pram FILE: the clock chip's battery
    std::string pram;
    // --pram-out FILE: the parameter ram at the end (hosted)
    std::string pramOut;
    // --disk-log FILE: each block the hard disk moves, a line each (hosted)
    std::string diskLog;
    // --serve DIR: run DIR/cmd.txt scripts, answering DIR/ack.N
    std::string serve;
    // --disk-out FILE: the hard disk at the end (hosted)
    std::string diskOut;
    // --bay-disk FILE: the powerbook 190 bay ide module's disk
    std::string bayDisk;
    std::string bayDiskOut;
    // --pc-card N:[sram:]FILE: a compactflash or an sram card in pc card socket N, 0 or 1, from power-on
    std::vector<std::pair<unsigned, std::string>> pcCards;
    // --bay-cd FILE|empty: the powerbook 1400's cd-rom module in the bay from power-on
    std::string bayCd;
    // --pram-set OFF:VAL,...: bytes over --pram
    std::vector<std::pair<unsigned, uint8_t>> pramSet;
    // --card FILE: declaration rom, egret or power manager firmware
    std::string card;
    // --nubus-card SLOT:FILE: a card's declaration rom in a slot
    std::vector<std::pair<unsigned, std::string>> nubusCards;
    // --card-monitor N, --card-vram-simms: the hpv card's (slot E of a 7100 or 8100),
    // or a 9500's pci graphics card's (slots A to F)
    unsigned cardMonitor = 0;
    bool cardVramSimms = false;
    std::string videoIn;  // bars, pal-bars, or a movie file (pal:FILE)
    bool television = false;  // a television on the video output, `shotslot 0`
    // --display-card SLOT:WxH: the experimental display card
    struct DisplayCardFit { unsigned slot, width, height; };
    std::vector<DisplayCardFit> displayCards;
    // --display-card-screen: that card as the only screen
    bool displayCardScreen = false;
    // --pds-card FILE: the lc ethernet card's declaration rom
    // --ethernet-address HEX: its station address; 00:05:02:00:00:01 by default
    // built-in ethernet is programmed only when given
    std::string pdsCard;
    // --panel-rom FILE: the colour panel's declaration rom
    std::string panelRom;
    // --dock FILE: a duo dock; --dock-vram-simm, --dock-fpu
    std::string dock;
    bool dockVramSimm = false;
    bool dockFpu = false;
    // --fpu: the optional 68882
    bool fpu = false;
    // the parity option, where offered
    bool parity = false;
    // --cache-simm / --no-cache-simm: the l2 cache simm; unsaid, as the model shipped
    std::optional<bool> cacheSimm;
    // --pmmu: an MC68851 in a macintosh ii's amu socket
    bool pmmu = false;
    // --processor-speed N: the experimental faster processor (hosted)
    unsigned processorSpeed = 1;
    // --lc040: an MC68LC040 in place of the MC68040
    bool lc040 = false;
    // --no-ethernet: the board without its optional ethernet
    bool noEthernet = false;
    // --instant-disk: scsi disks ready at power-on, no spin-up
    bool instantDisk = false;
    // --video-card: the powerbook 190's external video card
    bool videoCard = false;
    bool avCard = false;  // --av-card: a power macintosh g3's audio/video personality card
    // --comm-slot-ethernet: an ethernet card in the comm slot
    bool commSlotEthernet = false;
    // --modem-ethernet: the powerbook 3400's ethernet and modem card there
    bool modemEthernet = false;
    std::array<uint8_t, 6> ethernetAddress{0x00, 0x05, 0x02, 0x00, 0x00, 0x01};
    bool ethernetAddressGiven = false;
    // --cable N: ethernet on loopback cable N (1-8)
    unsigned cable = 0;
    // --host-network NET: route the cable to this computer's network, NET a /24 (10.0.2.0)
    std::string hostNetwork;
    // --serial-cable N, --printer-cable N: the modem and the printer port on serial cable N (1-8)
    unsigned serialCable = 0, printerCable = 0;
    // --scsi-cable N: the scsi bus on cable N (1-8)
    unsigned scsiCable = 0;
    // --vram KB, and --monitor N from the profile's list
    unsigned vramKb = 0;
    int monitor = -1;
    // --audio FILE.wav: what the speaker was driven with
    std::string audio;
    // --sound-input FILE.wav: a 16-bit wave in a codec's sound input jack, one sample a frame, looped
    std::string soundInput;
    // trace once the clock's top seconds byte was read N times
    unsigned afterRtcReads = 0;
};

// one line of a --script: the hand on the mouse and keyboard
struct Step {
    enum Kind { Run, RunMs, Goto, Move, Button, Shot, Say, Trace, Key, Peek, Report, Iic,
                Disasm, Find, Power, Panel, Insert, Eject, CdInsert, CdRelease, Attach,
                Snapshot, Restore, SaveSnap, LoadSnap, SaveDisk, Hash, Quit, Watch, Adapter, Battery, Bay, PcCard, Monitor, Debug,
                Poke, At, Go, Speed } kind = Run;
    long long a = 0, b = 0;
    std::string text;
};

// run N, runms N (milliseconds, a powerpc machine), goto X Y, move DX DY, down, up, shot FILE, shotslot SLOT FILE
// say TEXT, key C, keydown C, keyup C, disasm N ADDR, report
// find VALUE, peek ADDR N, insert N FILE, eject N, trace N
std::vector<Step> readScript(const std::string& path, bool& ok) {
    std::vector<Step> steps;
    ok = false;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return steps;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        std::string text(line);
        const size_t hash = text.find('#');
        if (hash != std::string::npos) text.resize(hash);
        char word[64] = "";
        long long a = 0, b = 0;
        char rest[400] = "";
        if (std::sscanf(text.c_str(), "%63s", word) != 1) continue;
        Step step;
        const std::string w(word);
        if (w == "run") {
            std::sscanf(text.c_str(), "%*s %lld", &a);
            step.kind = Step::Run;
            step.a = a;
        } else if (w == "runms") {
            std::sscanf(text.c_str(), "%*s %lld", &a);
            step.kind = Step::RunMs;
            step.a = a;
        } else if (w == "goto") {
            std::sscanf(text.c_str(), "%*s %lld %lld", &a, &b);
            step.kind = Step::Goto;
            step.a = a;
            step.b = b;
        } else if (w == "move") {
            std::sscanf(text.c_str(), "%*s %lld %lld", &a, &b);
            step.kind = Step::Move;
            step.a = a;
            step.b = b;
        } else if (w == "down" || w == "up") {
            step.kind = Step::Button;
            step.a = (w == "down") ? 1 : 0;
        } else if (w == "shot") {
            std::sscanf(text.c_str(), "%*s %399s", rest);
            step.kind = Step::Shot;
            step.text = rest;
        } else if (w == "shotslot") {
            // `shotslot SLOT FILE`: the card in a nubus slot
            std::sscanf(text.c_str(), "%*s %lli %399s", &a, rest);
            step.kind = Step::Shot;
            step.a = a;
            step.b = 1;
            step.text = rest;
        } else if (w == "key" || w == "keydown" || w == "keyup") {
            std::sscanf(text.c_str(), "%*s %lli", &a);
            step.kind = Step::Key;
            step.a = a;
            step.b = (w == "key") ? 2 : (w == "keydown" ? 1 : 0);
        } else if (w == "insert") {
            // the rest of the line, so a path may hold spaces
            std::sscanf(text.c_str(), "%*s %lld %399[^\r\n]", &a, rest);
            step.kind = Step::Insert;
            step.a = a;
            step.text = rest;
        } else if (w == "cdinsert") {
            // `cdinsert ID|ide FILE`: a disc in a running drive
            if (std::sscanf(text.c_str(), "%*s ide %399[^\r\n]", rest) == 1) a = kIdeCdRom;
            else std::sscanf(text.c_str(), "%*s %lld %399[^\r\n]", &a, rest);
            step.kind = Step::CdInsert;
            step.a = a;
            step.text = rest;
        } else if (w == "cdrelease") {
            // `cdrelease ID|ide`: the disc out by the release hole, locked or not
            if (std::string(text).find("ide") != std::string::npos) a = kIdeCdRom;
            else std::sscanf(text.c_str(), "%*s %lld", &a);
            step.kind = Step::CdRelease;
            step.a = a;
        } else if (w == "attach") {
            // `attach ID FILE`: a hard disk switched on while the machine runs
            std::sscanf(text.c_str(), "%*s %lld %399[^\r\n]", &a, rest);
            step.kind = Step::Attach;
            step.a = a;
            step.text = rest;
        } else if (w == "eject") {
            std::sscanf(text.c_str(), "%*s %lld", &a);
            step.kind = Step::Eject;
            step.a = a;
        } else if (w == "panel") {
            // `panel N down|up`: front-panel button N
            std::sscanf(text.c_str(), "%*s %lli %399s", &a, rest);
            step.kind = Step::Panel;
            step.a = a;
            step.b = std::string(rest) == "down" ? 1 : 0;
        } else if (w == "power") {
            // `power down|up`: the power key or button
            std::sscanf(text.c_str(), "%*s %399s", rest);
            step.kind = Step::Power;
            step.a = std::string(rest) == "down" ? 1 : 0;
        } else if (w == "disasm" || w == "disasmp") {
            std::sscanf(text.c_str(), "%*s %lli %lli", &a, &b);
            step.kind = Step::Disasm;
            step.a = a;
            step.b = b;
            if (w == "disasmp") step.text = "physical";
        } else if (w == "snapshot" || w == "restore") {
            // `snapshot NAME`, `restore NAME` (--serve only)
            std::sscanf(text.c_str(), "%*s %399s", rest);
            step.kind = (w == "snapshot") ? Step::Snapshot : Step::Restore;
            step.text = rest;
        } else if (w == "savesnap" || w == "loadsnap") {
            // `savesnap FILE`, `loadsnap FILE`: the whole machine in a file (--serve only)
            std::sscanf(text.c_str(), "%*s %399[^\r\n]", rest);
            step.kind = (w == "savesnap") ? Step::SaveSnap : Step::LoadSnap;
            step.text = rest;
        } else if (w == "savedisk") {
            // `savedisk FILE`: the hard disk as it is now; `savedisk ID FILE`: one attached at that ID
            std::sscanf(text.c_str(), "%*s %399[^\r\n]", rest);
            step.kind = Step::SaveDisk;
            step.text = rest;
        } else if (w == "watch") {
            // `watch vector|syscall|after|times ...`: change the exception watch
            std::sscanf(text.c_str(), "%*s %399[^\r\n]", rest);
            step.kind = Step::Watch;
            step.text = rest;
        } else if (w == "adapter") {
            // `adapter in|out`: a powerbook's power adapter
            std::sscanf(text.c_str(), "%*s %399s", rest);
            step.kind = Step::Adapter;
            step.a = std::string(rest) == "in" ? 1 : 0;
        } else if (w == "battery") {
            // `battery [PCT|in|out]`: the pack's state or charge
            rest[0] = 0;
            std::sscanf(text.c_str(), "%*s %399s", rest);
            step.kind = Step::Battery;
            step.text = rest;
        } else if (w == "bay") {
            // `bay [out|floppy|ide|cd [FILE]]`: the expansion bay's module, or a disc for its cd-rom drive
            rest[0] = 0;
            std::sscanf(text.c_str(), "%*s %399[^\r\n]", rest);
            step.kind = Step::Bay;
            step.text = rest;
        } else if (w == "pccard") {
            // `pccard N in [sram:]FILE|out|save FILE`: a compactflash or an sram card in socket N, or its contents to a file
            rest[0] = 0;
            std::sscanf(text.c_str(), "%*s %lli %399[^\r\n]", &a, rest);
            step.kind = Step::PcCard;
            step.a = a;
            step.text = rest;
        } else if (w == "monitor") {
            // `monitor N`: plug in the profile's monitor N on a machine whose second screen has a connector
            step.kind = Step::Monitor;
            std::sscanf(text.c_str(), "%*s %lld", &step.a);
        } else if (w == "hash") {
            step.kind = Step::Hash;
        } else if (w == "speed") {
            // `speed N`: the experimental faster processor's multiplier from here, 1 its own speed
            step.kind = Step::Speed;
            step.a = 1;
            std::sscanf(text.c_str(), "%*s %lld", &step.a);
        } else if (w == "debug") {
            // `debug on|off`: the --debug log for part of a run
            rest[0] = 0;
            std::sscanf(text.c_str(), "%*s %399s", rest);
            step.kind = Step::Debug;
            step.a = std::string(rest) == "on" ? 1 : 0;
        } else if (w == "quit") {
            step.kind = Step::Quit;
        } else if (w == "go") {
            // `go`: the debugger host resumes a stopped nub
            step.kind = Step::Go;
        } else if (w == "report") {
            step.kind = Step::Report;
        } else if (w == "iic") {
            // `iic [N]`: the dfac ii's iic transfers
            a = -1;
            std::sscanf(text.c_str(), "%*s %lli", &a);
            step.kind = Step::Iic;
            step.a = a;
        } else if (w == "at") {
            // `at ADDR N [rR BYTES]`: the registers the next N times a powerpc reaches
            // ADDR (0 clears), and BYTES of memory at register R's address
            b = 1;
            unsigned reg = 0, bytes = 0;
            std::sscanf(text.c_str(), "%*s %lli %lli r%u %u", &a, &b, &reg, &bytes);
            step.kind = Step::At;
            step.a = a;
            step.b = b;
            if (bytes) step.text = std::to_string(reg & 31) + " " + std::to_string(bytes);
            // `at ADDR N trace M`: also trace M instructions from the nth time
            long long traceCount = 0;
            if (std::sscanf(text.c_str(), "%*s %*s %*s trace %lli", &traceCount) == 1)
                step.text = std::to_string(reg & 31) + " " + std::to_string(bytes) + " " + std::to_string(traceCount);
            // `... when rR VALUE`: count only the times register R holds VALUE
            const size_t when = text.find(" when r");
            unsigned whenReg = 0;
            unsigned long long whenValue = 0;
            if (when != std::string::npos && std::sscanf(text.c_str() + when, " when r%u %lli", &whenReg, &whenValue) == 2) {
                if (step.text.empty()) step.text = std::to_string(reg & 31) + " " + std::to_string(bytes);
                if (std::count(step.text.begin(), step.text.end(), ' ') < 2) step.text += " 0";
                step.text += " " + std::to_string(whenReg & 31) + " " + std::to_string(whenValue);
            }
        } else if (w == "find") {
            // `find VALUE [BYTES]`: BYTES bounds the search (64 MB)
            b = 0;
            std::sscanf(text.c_str(), "%*s %lli %lli", &a, &b);
            step.kind = Step::Find;
            step.a = a;
            step.b = b;
        } else if (w == "xlate" || w == "xlateu") {
            // `xlate`, `xlateu`: a logical address's physical one
            std::sscanf(text.c_str(), "%*s %lli", &a);
            step.kind = Step::Peek;
            step.text = w;
            step.a = a;
            step.b = 1;
        } else if (w == "events") {
            // `events`: the board's events by name since the last `events`, which began the count
            step.kind = Step::Peek;
            step.text = w;
            step.b = 1;
        } else if (w == "htab") {
            // `htab`: the 601's page table summed up
            step.kind = Step::Peek;
            step.text = w;
            step.b = 1;
        } else if (w == "poke") {
            // `poke ADDR WORD...`: words written to physical memory
            std::sscanf(text.c_str(), "%*s %lli", &a);
            step.kind = Step::Poke;
            step.a = a;
            const size_t at = text.find(' ', text.find_first_not_of(' ', text.find(' ')));
            step.text = at == std::string::npos ? std::string() : text.substr(at);
        } else if (w == "peek" || w == "peekp" || w == "peeku") {
            std::sscanf(text.c_str(), "%*s %lli %lli", &a, &b);
            step.kind = Step::Peek;
            // `peekp` physical, `peeku` as a user program, `peek` supervisor
            if (w == "peekp") step.text = "physical";
            if (w == "peeku") step.text = "user";
            step.a = a;
            step.b = b ? b : 16;
        } else if (w == "trace") {
            std::sscanf(text.c_str(), "%*s %lld", &a);
            step.kind = Step::Trace;
            step.a = a;
        } else if (w == "say") {
            const size_t at = text.find("say") + 3;
            step.kind = Step::Say;
            step.text = text.substr(at);
            while (!step.text.empty() &&
                   (step.text.back() == '\n' || step.text.back() == '\r'))
                step.text.pop_back();
        } else {
            std::fclose(f);
            std::printf("script: do not understand \"%s\"\n", word);
            return steps;
        }
        steps.push_back(step);
    }
    std::fclose(f);
    ok = true;
    return steps;
}

}  // namespace
// the extra floppy positions: as shipped, then --floppy-bay
// false, having said why, on a request the machine cannot meet
template <class DriveAt>
bool fitFloppyBays(const Options& o, MachineKind kind, const char* machineName, DriveAt drive) {
    const std::vector<FloppyBay>& bays = floppyBaysFor(kind);
    for (unsigned i = 0; i < bays.size(); ++i)
        if (FloppyDrive* d = drive(i)) fitFloppyDrive(*d, bays[i].asShipped);
    for (const Options::BaySpec& b : o.floppyBays) {
        if (b.index == 0 || b.index > bays.size()) {
            std::printf("a %s has %zu extra floppy position(s); --floppy-bay takes 1-%zu\n",
                        machineName, bays.size(), bays.size());
            return false;
        }
        const FloppyBay& bay = bays[b.index - 1];
        const FloppyKind k = floppyKindFromName(b.kind);
        if (k == FloppyKind::None && b.kind != "none") {
            std::printf("--floppy-bay: \"%s\" is not 400k, 800k, superdrive or none\n", b.kind.c_str());
            return false;
        }
        if (!bay.takes(k)) {
            std::printf("the %s's %s does not take a %s drive\n", machineName, bay.name, b.kind.c_str());
            return false;
        }
        FloppyDrive* d = drive(b.index - 1);
        if (!d) { std::printf("the %s has no drive object for %s\n", machineName, bay.name); return false; }
        fitFloppyDrive(*d, k);
        std::printf("FLOPPY BAY %u (%s): %s\n", b.index, bay.name, floppyKindName(k));
        if (b.file.empty()) continue;
        if (k == FloppyKind::None) { std::printf("nothing is fitted in %s to put %s in\n", bay.name, b.file.c_str()); return false; }
        if (auto mfm = MfmDisk::load("floppy", b.file)) d->insert(std::move(*mfm), false);
        else if (auto gcr = GcrDisk::load("floppy", b.file)) d->insert(std::move(*gcr), false);
        else { std::printf("could not insert %s\n", b.file.c_str()); return false; }
        std::printf("       with %s\n", b.file.c_str());
    }
    return true;
}

#include "hosted.hpp"
namespace {

Options parse(int argc, char** argv) {
    Options o;
    o.rom = romDirectory(argc > 0 ? argv[0] : nullptr) +
            "/4D1F8172 - MacPlus v3.ROM";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--rom" && more) o.rom = argv[++i];
        else if (a == "--ram" && more) { o.ram = std::strtoull(argv[++i], nullptr, 0); o.ramGiven = true; }
        else if (a == "--steps" && more) o.steps = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--trace" && more) o.trace = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--screenshot" && more) o.screenshot = argv[++i];
        else if (a == "--disk" && more) o.disk = argv[++i];
        else if (a == "--machine" && more) o.machine = argv[++i];
        else if (a == "--floppy" && more) o.floppy = argv[++i];
        else if (a == "--floppy-bay" && more) {
            // N:KIND[:FILE]; the file may hold a colon
            const std::string spec = argv[++i];
            const size_t c1 = spec.find(':');
            const size_t c2 = c1 == std::string::npos ? c1 : spec.find(':', c1 + 1);
            Options::BaySpec b;
            b.index = unsigned(std::strtoul(spec.c_str(), nullptr, 10));
            b.kind = c1 == std::string::npos ? std::string() : spec.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
            if (c2 != std::string::npos) b.file = spec.substr(c2 + 1);
            o.floppyBays.push_back(b);
        }
        else if (a == "--floppy-readonly") o.floppyReadOnly = true;
        else if (a == "--floppy-write-back") o.floppyWriteBack = true;
        else if (a == "--run-while-off") o.runWhileOff = true;
        else if (a == "--no-idle-skip") o.noIdleSkip = true;
        else if (a == "--estimated-timing") o.estimatedTiming = true;
        else if (a == "--no-bursts") o.bursts = false;
        else if (a == "--watch-device" && more) o.watchDevice = argv[++i];
            else if (a == "--disasm" && more) {
            o.disassemble = std::strtoull(argv[++i], nullptr, 0);
            if (i + 1 < argc)
                o.disassembleFrom =
                    static_cast<Address>(std::strtoull(argv[++i], nullptr, 0));
        }
        else if (a == "--log-speed") o.logSpeed = true;
        else if (a == "--bench") o.bench = true;
        else if (a == "--debug") o.debug = true;
        else if (a == "--watch-limit" && more)
            o.watchDeviceLimit = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--watch-after" && more)
            o.watchDeviceAfter = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--eject-history" && more)
            o.ejectHistory =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--trap-history" && more)
            o.trapHistory =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--callers-of" && more)
            o.callersOf =
                static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--disasm-end" && more)
            o.disasmEnd =
                static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--disasm-end-count" && more)
            o.disasmEndCount =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--trap-errors" && more)
            o.trapErrors =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--watch-overlay") o.watchOverlay = true;
        else if (a == "--dump" && more)
            o.dumpFrom =
                static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--dump-words" && more)
            o.dumpWords =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--find-long" && more) {
            o.findLong = std::strtoull(argv[++i], nullptr, 16);
            o.findLongGiven = true;
        }
        else if (a == "--watch-write" && more)
            o.watchWrite =
                static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--watch-write-span" && more)
            o.watchWriteSpan =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--watch-write-times" && more)
            o.watchWriteTimes =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--watch-exception" && more) {
            std::string list = argv[++i];
            for (size_t at = 0; at < list.size();) {
                size_t comma = list.find(',', at);
                if (comma == std::string::npos) comma = list.size();
                o.watchException.push_back(
                    static_cast<unsigned>(std::strtoul(list.substr(at, comma - at).c_str(), nullptr, 0)));
                at = comma + 1;
            }
        }
        else if (a == "--watch-syscall" && more) {
            std::string list = argv[++i];
            for (size_t at = 0; at < list.size();) {
                size_t comma = list.find(',', at);
                if (comma == std::string::npos) comma = list.size();
                o.watchSyscall.push_back(
                    static_cast<unsigned>(std::strtoul(list.substr(at, comma - at).c_str(), nullptr, 16)));
                at = comma + 1;
            }
        }
        else if (a == "--nub-host")
            o.nubHost = true;
        else if (a == "--nub-packets")
            o.nubHost = o.nubPackets = true;
        else if (a == "--msr-log" && more)
            o.msrLog = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--watch-exception-times" && more)
            o.watchExceptionTimes =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--report-at" && more)
            o.reportAt =
                static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--report-at-long" && more) o.reportAtLong = (long long)std::strtoull(argv[++i], nullptr, 16);
        else if (a == "--report-mem" && more) {
            const std::string list = argv[++i];
            size_t from = 0;
            while (from <= list.size()) {
                const size_t comma = list.find(',', from);
                const std::string item = list.substr(from, comma == std::string::npos ? comma : comma - from);
                if (!item.empty()) o.reportMem.push_back(static_cast<Address>(std::strtoul(item.c_str(), nullptr, 16)));
                if (comma == std::string::npos) break;
                from = comma + 1;
            }
        }
        else if (a == "--trace-back" && more) o.traceBack = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--report-at-times" && more)
            o.reportAtTimes =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--eject-disasm" && more)
            o.ejectDisasm =
                static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--eject-disasm-count" && more)
            o.ejectDisasmCount =
                static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--mouse-supply" && more)
            o.mouseSupply = int(std::strtol(argv[++i], nullptr, 0));
        else if (a == "--mouse-rate" && more)
            o.mouseRate = unsigned(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--mouse-pending" && more)
            o.mousePending = int(std::strtol(argv[++i], nullptr, 0));
        else if (a == "--mouse-after" && more)
            o.mouseAfter = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--disk-extra" && more) {
            const std::string spec = argv[++i];
            const size_t colon = spec.find(':');
            if (colon != 1 || spec[0] < '0' || spec[0] > '7') {  // not a drive letter
                std::printf("--disk-extra takes ID:FILE\n");
                std::exit(1);
            }
            o.extraDisks.emplace_back(
                static_cast<unsigned>(std::strtoul(spec.substr(0, colon).c_str(), nullptr, 10)),
                spec.substr(colon + 1));
        }
        else if (a == "--cdrom-vendor" && more) o.cdromVendor = argv[++i];
        else if (a == "--cdrom-product" && more) o.cdromProduct = argv[++i];
        else if (a == "--cdrom" && more) {
            const std::string spec = argv[++i];
            const size_t colon = spec.find(':');
            if (spec.rfind("ide:", 0) == 0) {
                o.cdroms.emplace_back(kIdeCdRom, spec.substr(4));
                continue;
            }
            if (colon != 1 || spec[0] < '0' || spec[0] > '7') {  // not a drive letter
                std::printf("--cdrom takes ID:FILE, or ide:FILE for a bay on the IDE cable\n");
                std::exit(1);
            }
            o.cdroms.emplace_back(
                static_cast<unsigned>(std::strtoul(spec.substr(0, colon).c_str(), nullptr, 10)),
                spec.substr(colon + 1));
        }
        else if (a == "--disk-id" && more)
            o.diskId = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--disk-bus" && more) {
            const std::string bus = argv[++i];
            if (bus != "internal" && bus != "external") {
                std::printf("--disk-bus takes internal or external\n");
                std::exit(1);
            }
            o.diskExternal = bus == "external";
        }
        else if (a == "--watch" && more) {
            o.watchFrom = static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
            o.watching = true;
        }
        else if (a == "--script" && more) o.script = argv[++i];
        else if (a == "--pram" && more) o.pram = argv[++i];
        else if (a == "--pram-out" && more) o.pramOut = argv[++i];
        else if (a == "--disk-log" && more) o.diskLog = argv[++i];
        else if (a == "--serve" && more) o.serve = argv[++i];
        else if (a == "--disk-out" && more) o.diskOut = argv[++i];
        else if (a == "--bay-disk" && more) o.bayDisk = argv[++i];
        else if (a == "--bay-cd" && more) o.bayCd = argv[++i];
        else if (a == "--pc-card" && more) {
            const std::string spec = argv[++i];
            const size_t colon = spec.find(':');
            if (colon != 1 || (spec[0] != '0' && spec[0] != '1')) {
                std::printf("--pc-card takes 0:FILE or 1:FILE\n");
                std::exit(1);
            }
            o.pcCards.push_back({unsigned(spec[0] - '0'), spec.substr(2)});
        }
        else if (a == "--bay-disk-out" && more) o.bayDiskOut = argv[++i];
        else if (a == "--pram-set" && more) {
            const std::string spec = argv[++i];
            size_t at = 0;
            while (at < spec.size()) {
                unsigned off = 0, val = 0;
                if (std::sscanf(spec.c_str() + at, "%x:%x", &off, &val) == 2)
                    o.pramSet.push_back({off, uint8_t(val)});
                const size_t comma = spec.find(',', at);
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        }
        else if (a == "--card" && more) o.card = argv[++i];
        else if (a == "--pds-card" && more) o.pdsCard = argv[++i];
        else if (a == "--panel-rom" && more) o.panelRom = argv[++i];
        else if (a == "--dock" && more) o.dock = argv[++i];
        else if (a == "--dock-vram-simm") o.dockVramSimm = true;
        else if (a == "--dock-fpu") o.dockFpu = true;
        else if (a == "--fpu") o.fpu = true;
        else if (a == "--parity") o.parity = true;
        else if (a == "--cache-simm") o.cacheSimm = true;
        else if (a == "--no-cache-simm") o.cacheSimm = false;
        else if (a == "--pmmu") o.pmmu = true;
        else if (a == "--processor-speed" && more) {
            o.processorSpeed = unsigned(std::strtoul(argv[++i], nullptr, 10));
            if (o.processorSpeed < 1 || o.processorSpeed > 16) {
                std::printf("--processor-speed takes 1 to 16\n");
                std::exit(1);
            }
        }
        else if (a == "--lc040") o.lc040 = true;
        else if (a == "--no-ethernet") o.noEthernet = true;
        else if (a == "--instant-disk") o.instantDisk = true;
        else if (a == "--video-card") o.videoCard = true;
        else if (a == "--av-card") o.avCard = true;
        else if (a == "--comm-slot-ethernet") o.commSlotEthernet = true;
        else if (a == "--modem-ethernet") o.modemEthernet = true;
        else if (a == "--ethernet-address" && more) {
            const std::string hex = argv[++i];
            if (hex.size() != 12 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
                std::printf("--ethernet-address takes twelve hex digits\n");
                std::exit(1);
            }
            for (unsigned k = 0; k < 6; ++k)
                o.ethernetAddress[k] = uint8_t(std::strtoul(hex.substr(k * 2, 2).c_str(), nullptr, 16));
            o.ethernetAddressGiven = true;
        }
        else if (a == "--cable" && more) o.cable = unsigned(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--host-network" && more) o.hostNetwork = argv[++i];
        else if (a == "--serial-cable" && more) o.serialCable = unsigned(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--printer-cable" && more) o.printerCable = unsigned(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--scsi-cable" && more) o.scsiCable = unsigned(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--card-monitor" && more) o.cardMonitor = unsigned(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--card-vram-simms") o.cardVramSimms = true;
        else if (a == "--video-in" && more) o.videoIn = argv[++i];
        else if (a == "--television") o.television = true;
        else if (a == "--nubus-card" && more) {
            const std::string spec = argv[++i];
            const size_t colon = spec.find(':');
            if (colon == std::string::npos) {
                std::printf("--nubus-card takes SLOT:FILE (slot in hex)\n");
                std::exit(1);
            }
            o.nubusCards.push_back({unsigned(std::strtoul(spec.c_str(), nullptr, 16)),
                                    spec.substr(colon + 1)});
        }
        else if (a == "--display-card-screen") o.displayCardScreen = true;
        else if (a == "--display-card" && more) {
            const std::string spec = argv[++i];
            const size_t colon = spec.find(':');
            const size_t by = spec.find('x', colon == std::string::npos ? 0 : colon);
            if (colon == std::string::npos || by == std::string::npos) {
                std::printf("--display-card takes SLOT:WxH (slot in hex)\n");
                std::exit(1);
            }
            o.displayCards.push_back({unsigned(std::strtoul(spec.c_str(), nullptr, 16)),
                                      unsigned(std::strtoul(spec.c_str() + colon + 1, nullptr, 10)),
                                      unsigned(std::strtoul(spec.c_str() + by + 1, nullptr, 10))});
        }
        else if (a == "--vram" && more) o.vramKb = unsigned(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--monitor" && more) o.monitor = std::atoi(argv[++i]);
        else if (a == "--power-adapter") o.powerAdapter = true;
        else if (a == "--headphones") o.headphones = true;
        else if (a == "--no-battery") o.noBattery = true;
        else if (a == "--battery-charge" && more) o.batteryCharge = std::atof(argv[++i]) / 100.0;
        else if (a == "--scsi-disk-adapter") o.scsiDiskAdapter = true;
        else if (a == "--brightness" && more) o.brightness = int(std::strtol(argv[++i], nullptr, 16));
        else if (a == "--audio" && more) o.audio = argv[++i];
        else if (a == "--sound-input" && more) o.soundInput = argv[++i];
        else if (a == "--after-rtc" && more)
            o.afterRtcReads = unsigned(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--rtc-seconds" && more) {
            o.rtcSeconds = std::strtoull(argv[++i], nullptr, 0);
            o.haveRtcSeconds = true;
        }
        else if (a == "--after-command" && more)
            o.afterCommand = unsigned(std::strtoul(argv[++i], nullptr, 0));
        else if (a == "--from" && more) {
            o.from = static_cast<Address>(std::strtoul(argv[++i], nullptr, 16));
            o.haveFrom = true;
        }
        // an unknown option stops the run rather than being ignored
        else {
            std::printf("unknown option %s%s\n", a.c_str(), more ? "" : " (or its value is missing)");
            std::exit(1);
        }
    }
    return o;
}

const char* mapModeName(MapMode m) {
    return (m == MapMode::Overlay) ? "overlay" : "normal";
}

}  // namespace

// the compact machines' run: a template over the machine type
// `if constexpr (requires ...)` compiles only parts it has
template <class Mac>
int runMachine(const Options& o, RomImage rom) {
    // only a machine with a fiction takes the switches
    auto build = [&]() -> Mac {
        if constexpr (requires { Mac(std::move(rom), o.ram, o.experimental); })
            return Mac(std::move(rom), o.ram, o.experimental);
        else
            return Mac(std::move(rom), o.ram);
    };
    Mac mac = build();
    if (o.experimental.any())
        std::printf("EXPERIMENTAL  %s\n"
                    "              not real hardware; readings taken with this"
                    " on are not evidence about a Macintosh\n",
                    experimentalSummary(o.experimental).c_str());

    // attach scsi before power-on: the rom probes the bus
    std::optional<ScsiDisk> disk;
    if (!o.disk.empty()) {
        // a machine without scsi is told so
        if (mac.scsiBusOrNull() == nullptr) {
            std::printf("%s has no SCSI bus, so --disk has nothing to attach"
                        " to\n", mac.profile().name);
            return 1;
        }
        if (o.diskExternal) {
            std::printf("%s has no external SCSI bus\n", mac.profile().name);
            return 1;
        }
        {
            disk = ScsiDisk::load("disk", o.diskId, o.disk);
            if (!disk) {
                std::printf("could not attach %s (missing, empty, or not a whole"
                            " number of %u-byte blocks)\n",
                            o.disk.c_str(), ScsiDisk::kBlockSize);
                return 1;
            }
            disk->setInstantReady(o.instantDisk);
            mac.scsiBusOrNull()->attach(&*disk);
            std::printf("DISK  %s\n      %zu blocks at SCSI ID %u\n",
                        o.disk.c_str(), disk->blockCount(), o.diskId);
        }
    }

    std::vector<std::unique_ptr<ScsiCdRom>> cdroms;
    for (const auto& cd : o.cdroms) {
        if (mac.scsiBusOrNull() == nullptr) {
            std::printf("%s has no SCSI bus, so --cdrom has nothing to attach"
                        " to\n", mac.profile().name);
            return 1;
        }
        if (!attachCdRom(*mac.scsiBusOrNull(), cdroms, cd.first, cd.second,
                         o.cdromVendor, o.cdromProduct)) return 1;
        cdroms.back()->attachClock(mac.machine().scheduler(),
                                   mac.machine().clock().masterRate());
    }

    if constexpr (requires { mac.extraFloppyDrive(0u); }) {
        if (!fitFloppyBays(o, mac.profile().kind, mac.profile().name,
                           [&](unsigned i) { return mac.extraFloppyDrive(i); }))
            return 1;
    } else if (!o.floppyBays.empty()) {
        std::printf("%s has no extra floppy position\n", mac.profile().name);
        return 1;
    }

    if (!o.floppy.empty() && mac.internalDrive().twiggy()) {
        // a twiggy disk: 1,702 sectors of 512 bytes
        auto twiggy = TwiggyDisk::load("floppy", o.floppy);
        if (!twiggy) {
            std::printf("could not insert %s (a Twiggy disk is 871424 bytes)\n",
                        o.floppy.c_str());
            return 1;
        }
        std::printf("FLOPPY %s\n       Twiggy, %u tracks, %u sectors a side%s\n",
                    o.floppy.c_str(), TwiggyDisk::kDataTracks,
                    TwiggyDisk::kSectorsPerSide, o.floppyReadOnly ? ", locked" : "");
        mac.internalDrive().insert(std::move(*twiggy), o.floppyReadOnly);
    } else if (!o.floppy.empty()) {
        // the medium follows from the file's size: mfm or gcr
        if (auto mfm = MfmDisk::load("floppy", o.floppy)) {
            std::printf("FLOPPY %s\n       MFM, %u sectors a side,"
                        " %zu blocks%s\n",
                        o.floppy.c_str(), mfm->sectorsPerSide(),
                        mfm->image().size() / MfmDisk::kSectorSize,
                        o.floppyReadOnly ? ", locked" : "");
            mac.internalDrive().insert(std::move(*mfm), o.floppyReadOnly);
        } else {
        auto floppy = GcrDisk::load("floppy", o.floppy);
        if (!floppy) {
            std::printf("could not insert %s (not 409600, 819200, 737280 or 1474560 bytes)\n",
                        o.floppy.c_str());
            return 1;
        }
        std::printf("FLOPPY %s\n       %u side(s), %u sectors%s\n", o.floppy.c_str(),
                    floppy->sides(), GcrDisk::sectorsPerSide() * floppy->sides(),
                    o.floppyReadOnly ? ", locked" : "");
        mac.internalDrive().insert(std::move(*floppy), o.floppyReadOnly);
        }
    }

    if (!o.pram.empty()) {
        FILE* f = std::fopen(o.pram.c_str(), "rb");
        if (f) {
            // the frontend's layout: 20 classic bytes, then 256 extended
            uint8_t kept[RealTimeClock::kBatteryFileBytes];
            const size_t got = std::fread(kept, 1, sizeof kept, f);
            mac.clockChip().loadBatteryFile(kept, got);
            std::fclose(f);
            std::printf("PRAM  %s\n", o.pram.c_str());
        } else {
            std::printf("PRAM  %s (new)\n", o.pram.c_str());
        }
    }
    if (o.haveRtcSeconds)
        mac.clockChip().setSeconds(static_cast<uint32_t>(o.rtcSeconds));
    std::vector<uint8_t> speaker;
    if (!o.audio.empty()) {
        speaker.reserve(4u * 1024 * 1024);
        mac.sound().onSpeaker([&speaker](uint8_t level) {
            speaker.push_back(level);
        });
    }
    if (o.debug) Log::debugEnabled() = true;
    // a quadrature mouse only on machines that have one
    if constexpr (requires { mac.mouse(); }) {
        if (o.mouseRate) mac.mouse().setCountsPerSecond(o.mouseRate);
        if (o.mousePending) mac.mouse().setMaxPending(o.mousePending);
    }
    mac.powerOn();
    auto& cpu = mac.cpu();
    auto& scheduler = mac.machine().scheduler();
    const Tick cpuTick = mac.machine().clock().ticksPerCycle(MacintoshPlus::kCpuClock);

    std::printf("RAM   %zu bytes\nreset SSP=$%08X PC=$%08X (%s map)\n\n",
                o.ram, cpu.state().a[7], cpu.state().pc,
                mapModeName(mac.machine().decoder().mode()));

    // whether `span` bytes at `a` lie in ram, without wrapping
    auto inRam = [&mac](Address a, unsigned span) {
        const size_t size = mac.ram().size();
        return a < size && size - a > span;
    };
    auto peekWord = [&mac](Address a) -> uint16_t {
        Ram& ram = mac.ram();
        const RomImage& image = mac.rom();
        if (a >= MacintoshPlus::kRomBase &&
            a + 1 < MacintoshPlus::kRomBase + image.bytes().size()) {
            const size_t at = a - MacintoshPlus::kRomBase;
            return static_cast<uint16_t>((image.bytes()[at] << 8) |
                                         image.bytes()[at + 1]);
        }
        if (a + 1 < ram.size())
            return static_cast<uint16_t>((ram.data()[a] << 8) | ram.data()[a + 1]);
        return 0;
    };

    // --disasm: a plain listing from an address
    if (o.disassemble != 0) {
        Address at = o.disassembleFrom;
        for (unsigned long long i = 0; i < o.disassemble; ++i) {
            const Disassembly d = disassemble(at, peekWord);
            std::printf("  $%06X  %04X  %s\n", at, peekWord(at), d.text.c_str());
            at += d.length;
        }
        return 0;
    }

    // --watch: bus cycles and the device each reached, bounded
    unsigned long long executed = 0, traced = 0;
    unsigned reportsLeft = o.reportAtTimes;

    // the file system's reads: more, or the same twice
    unsigned long long reads = 0, readBytes = 0, rereads = 0;
    unsigned long long firstRead = 0, lastRead = 0;
    // disk revolutions consumed by each read
    Tick spinAtRead = 0;
    std::vector<Tick> readSpin;
    std::map<uint64_t, unsigned> readAt;
    // the event record the last _GetNextEvent was given
    Address lastEvent = 0;
    // the last .Sony _Read's parameter block and result
    Address pendingRead = 0;
    unsigned long long readErrors = 0;
    std::map<int, unsigned> readErrorCodes;

    // a ring of the latest toolbox and os calls
    struct TrapCall { uint16_t word; Address at; };
    const size_t kTraps = o.trapHistory ? o.trapHistory : 1;
    std::vector<TrapCall> traps(kTraps);
    size_t trapAt = 0, trapCount = 0;

    // a trap's result in D0 at the word after it
    Address trapReturn = 0;
    uint16_t trapReturnWord = 0;
    Address trapReturnFrom = 0;
    unsigned trapErrorsLeft = o.trapErrors;
    if (o.trapErrors) {
        cpu.setTrapObserver([&](uint16_t word, Address at) {
            trapReturn = Address(at + 2);
            trapReturnWord = word;
            trapReturnFrom = at;
        });
    }
    if (o.trapHistory) {
        cpu.setTrapObserver([&](uint16_t word, Address at) {
            traps[trapAt] = {word, at};
            trapAt = (trapAt + 1) % kTraps;
            ++trapCount;
            // _GetNextEvent, _EventAvail, _WaitNextEvent: the record pointer on top
            if (word == 0xA970u || word == 0xA971u || word == 0xA860u) {
                const Address sp = cpu.state().a[7];
                if (inRam(sp, 4))
                    lastEvent =
                        (static_cast<uint32_t>(peekWord(sp)) << 16) |
                        peekWord(sp + 2);
            }
            // the last read has finished: read its result
            if (pendingRead && inRam(pendingRead, 0x12)) {
                const int16_t res = (int16_t)peekWord(pendingRead + 0x10);
                if (res < 0) { ++readErrors; ++readErrorCodes[res]; }
                pendingRead = 0;
            }
            if ((word & 0xF8FFu) == 0xA002u) {
                // IOParam: ioRefNum $18, ioReqCount $24, ioPosOffset $2E
                const Address pb = cpu.state().a[0];
                if (inRam(pb, 0x32)) {
                    const int16_t ref = (int16_t)peekWord(pb + 0x18);
                    const uint32_t len =
                        (static_cast<uint32_t>(peekWord(pb + 0x24)) << 16) |
                        peekWord(pb + 0x26);
                    const uint32_t pos =
                        (static_cast<uint32_t>(peekWord(pb + 0x2E)) << 16) |
                        peekWord(pb + 0x30);
                    if (ref == -5) {  // the .Sony driver
                        const Tick nowSpin =
                            mac.internalDrive().spinningTicks();
                        if (reads) readSpin.push_back(nowSpin - spinAtRead);
                        spinAtRead = nowSpin;
                        if (!reads) firstRead = executed;
                        lastRead = executed;
                        ++reads;
                        readBytes += len;
                        const uint64_t key =
                            (static_cast<uint64_t>(pos) << 32) | len;
                        if (++readAt[key] > 1) ++rereads;
                        pendingRead = pb;
                    }
                }
            }
            if ((word & 0xF8FFu) != 0xA017u) return;
            const auto& st = cpu.state();
            std::printf("EJECT asked for at instruction %llu: trap $%04X from"
                        " $%06X, A0=$%08X D0=$%08X" "\n", executed, word, at,
                        st.a[0], st.d[0]);
            std::printf("      ioVRefNum %d (the parameter block A0 points at)"
                        "\n", (int)(int16_t)peekWord(st.a[0] + 0x16));
            std::printf("      volumes:");
            Address v = (static_cast<uint32_t>(peekWord(0x358)) << 16) |
                        peekWord(0x35A);
            for (unsigned i = 0; i < 8 && v && inRam(v, 0x54); ++i) {
                std::printf(" [sig $%04X drive %d dRefNum %d vRefNum %d]",
                            peekWord(v + 0x08),
                            (int)(int16_t)peekWord(v + 0x48),
                            (int)(int16_t)peekWord(v + 0x4A),
                            (int)(int16_t)peekWord(v + 0x4E));
                const uint32_t next =
                    (static_cast<uint32_t>(peekWord(v)) << 16) | peekWord(v + 2);
                if (next == v) break;
                v = next;
            }
            std::printf("\n");
        });
    }

    // each address the first time it runs: what is new, not loops
    const size_t kTrail = o.ejectHistory ? o.ejectHistory : 1;
    std::vector<Address> trail(kTrail, 0);
    size_t trailAt = 0, trailCount = 0;
    std::vector<uint8_t> visited(o.ejectHistory ? (1u << 23) : 1u, 0);
    auto note = [&](Address pc) {
        const uint32_t bit = (pc & 0xFFFFFFu) >> 1;
        uint8_t& cell = visited[bit >> 3];
        const uint8_t mask = static_cast<uint8_t>(1u << (bit & 7));
        if (cell & mask) return;
        cell |= mask;
        trail[trailAt] = pc;
        trailAt = (trailAt + 1) % kTrail;
        ++trailCount;
    };

    std::map<std::string, unsigned long long> deviceAccesses;
    // cycles the board's watchdog ended (the se's 265 ms /BERR)
    std::map<std::string, unsigned long long> deviceBusErrors;
    unsigned long long deviceWatched = 0;
    unsigned writeWatchesLeft = o.watchWriteTimes;
    if (!o.bench) mac.machine().setAccessObserver([&](const BusCycle& c) {
        const DecodeRule* rule = mac.machine().ruleFor(c.address);
        const std::string device = rule ? rule->name : "(unclaimed)";
        ++deviceAccesses[device];
        if (c.termination == Termination::Berr) ++deviceBusErrors[device];
        // --watch-write: who wrote this address
        if (o.watchWrite && c.kind == AccessKind::Write &&
            writeWatchesLeft &&
            c.address + c.size > o.watchWrite &&
            c.address < o.watchWrite + o.watchWriteSpan) {
            --writeWatchesLeft;
            const auto& st = cpu.state();
            std::printf("WROTE $%0*llX to $%06X (%ub) at instruction %llu"
                        " from $%06X, SR=$%04X%c",
                        int(c.size) * 2,
                        static_cast<unsigned long long>(c.data), c.address,
                        c.size, executed, st.pc, st.sr, 10);
            std::printf("      stack at A7=$%08X:", st.a[7]);
            for (unsigned w = 0; w < 10; ++w) {
                const Address at = Address(st.a[7] + w * 2u);
                if (!inRam(at, 2)) break;
                std::printf(" %04X", peekWord(at));
            }
            std::printf("%c", 10);
        }
        // --watch-device takes a list
        if (!watchedDevice(o.watchDevice, device)) return;
        if (executed < o.watchDeviceAfter) return;
        if (deviceWatched++ >= o.watchDeviceLimit) return;
        char value[32] = "undriven";
        if (!c.undriven || c.kind == AccessKind::Write)
            std::snprintf(value, sizeof value, "$%0*llX", int(c.size) * 2,
                          static_cast<unsigned long long>(c.data));
        // with the pc that made the access
        std::printf("  bus  %-5s $%06X  %-14s %-9s from $%06X\n",
                    c.kind == AccessKind::Write ? "write" : "read", c.address,
                    device.c_str(), value, cpu.state().pc);
    });

    bool watching = false;
    unsigned long long watched = 0;
    constexpr unsigned long long kWatchLimit = 40;
    if (o.watching) {
        mac.machine().setAccessObserver([&](const BusCycle& c) {
            const DecodeRule* tally = mac.machine().ruleFor(c.address);
            ++deviceAccesses[tally ? tally->name : "(unclaimed)"];
            if (!watching || watched >= kWatchLimit) return;
            const DecodeRule* rule = mac.machine().ruleFor(c.address);
            char value[32] = "undriven";
            if (!c.undriven || c.kind == AccessKind::Write)
                std::snprintf(value, sizeof value, "$%0*llX", int(c.size) * 2,
                              static_cast<unsigned long long>(c.data));
            std::printf("  bus  %-5s $%06X %ub  %-14s %s\n",
                        c.kind == AccessKind::Write ? "write" : "read",
                        c.address, c.size,
                        rule ? rule->name.c_str() : "(unclaimed)", value);
            ++watched;
        });
    }

    // where time is spent, for a loop the machine cannot leave
    std::unordered_map<Address, unsigned long long> visits;

    // at the eject strobe: the pc and the stack's return addresses
    auto watchEject = [&](FloppyDrive& drive) {
      drive.setEjectObserver([&] {
        const auto& st = cpu.state();
        std::printf("EJECT of the %s at instruction %llu: PC=$%06X SR=$%04X A7=$%08X\n",
                    drive.name().c_str(), executed, st.pc, st.sr, st.a[7]);
        // the drive queue (DrvQHdr $0308)
        std::printf("      drive queue:");
        Address e = (static_cast<uint32_t>(peekWord(0x30A)) << 16) |
                    peekWord(0x30C);
        for (unsigned i = 0; i < 8 && e && inRam(e, 16) && e >= 4; ++i) {
            // the flag bytes before qLink: byte 1 disk in place, byte 2 installed
            const uint16_t f0 = peekWord(e - 4), f1 = peekWord(e - 2);
            std::printf(" [drive %u refNum %d flags %02X %02X %02X %02X]",
                        peekWord(e + 6), (int)(int16_t)peekWord(e + 8),
                        f0 >> 8, f0 & 0xFF, f1 >> 8, f1 & 0xFF);
            const uint32_t next =
                (static_cast<uint32_t>(peekWord(e)) << 16) | peekWord(e + 2);
            if (next == e) break;
            e = next;
        }
        std::printf("\n");
        std::printf("      stack:");
        for (unsigned i = 0; i < 8; ++i) {
            const Address at = st.a[7] + i * 4;
            const uint32_t v = (static_cast<uint32_t>(peekWord(at)) << 16) |
                               peekWord(at + 2);
            std::printf(" $%08X", v);
        }
        std::printf("\n");
        // the a6 frame chain, then the drive's recent senses
        std::printf("      senses:%s\n",
                    mac.internalDrive().recentSenses().c_str());
        if (o.ejectHistory) {
            std::printf("      trail (oldest first, each address the first time it ran):\n");
            const size_t n = trailCount < kTrail ? trailCount : kTrail;
            for (size_t i = 0; i < n; ++i) {
                if (i % 10 == 0) std::printf("       ");
                std::printf(" $%06X",
                            trail[(trailAt + kTrail - n + i) % kTrail]);
                if (i % 10 == 9) std::printf("\n");
            }
            std::printf("\n");
        }
        if (o.ejectDisasm) {
            std::printf("      listing from $%06X:\n", o.ejectDisasm);
            Address at = o.ejectDisasm;
            for (unsigned i = 0; i < o.ejectDisasmCount; ++i) {
                const Disassembly d = disassemble(at, peekWord);
                std::printf("        $%06X  %04X  %s\n", at,
                            peekWord(at), d.text.c_str());
                at += d.length;
            }
        }
        // the mounted volumes (VCBQHdr $0358)
        std::printf("      volumes:");
        Address v = (static_cast<uint32_t>(peekWord(0x358)) << 16) |
                    peekWord(0x35A);
        for (unsigned i = 0; i < 8 && v && inRam(v, 0x54); ++i) {
            std::printf(" [sig $%04X drive %d dRefNum %d vRefNum %d]",
                        peekWord(v + 0x08), (int)(int16_t)peekWord(v + 0x48),
                        (int)(int16_t)peekWord(v + 0x4A),
                        (int)(int16_t)peekWord(v + 0x4E));
            const uint32_t next =
                (static_cast<uint32_t>(peekWord(v)) << 16) | peekWord(v + 2);
            if (next == v) break;
            v = next;
        }
        std::printf("\n");
        if (o.trapHistory) {
            std::printf("      traps (oldest first, %zu made in all):\n",
                        trapCount);
            const size_t n = trapCount < kTraps ? trapCount : kTraps;
            for (size_t i = 0; i < n; ++i) {
                const TrapCall& t = traps[(trapAt + kTraps - n + i) % kTraps];
                const char* nm = osTrapName(t.word);
                if (i % 4 == 0) std::printf("       ");
                if (nm) std::printf("  $%04X _%-12s from $%06X",
                                    t.word, nm, t.at);
                else std::printf("  $%04X %-13s from $%06X",
                                 t.word, "", t.at);
                if (i % 4 == 3) std::printf("\n");
            }
            std::printf("\n");
        }
        if (o.callersOf) {
            const uint32_t a5 = (static_cast<uint32_t>(peekWord(0x904)) << 16) |
                                peekWord(0x906);
            std::printf("      jump table (A5=$%06X) entries near $%06X:\n",
                        a5, o.callersOf);
            std::vector<uint16_t> offsets;
            for (unsigned off = 0x20; off < 0x8000; off += 8) {
                const Address e = a5 + off;
                if (!inRam(e, 8)) break;
                if (peekWord(e + 2) != 0x4EF9u) continue;
                const uint32_t target =
                    (static_cast<uint32_t>(peekWord(e + 4)) << 16) |
                    peekWord(e + 6);
                if (target + 0x400 < o.callersOf ||
                    target > o.callersOf + 0x400) continue;
                std::printf("        A5+$%04X -> $%06X\n", off, target);
                offsets.push_back(static_cast<uint16_t>(off));
            }
            for (uint16_t off : offsets) {
                std::printf("        calls of A5+$%04X:", off);
                unsigned found = 0;
                for (Address a = 0; inRam(a, 4) && found < 16; a += 2) {
                    const uint16_t op = peekWord(a);
                    if (op != 0x4EADu && op != 0x4EEDu) continue;
                    if (peekWord(a + 2) != off) continue;
                    std::printf(" $%06X%s", a, op == 0x4EADu ? "" : "(jmp)");
                    ++found;
                }
                std::printf("\n");
            }
        }
        std::printf("      frames:");
        Address frame = st.a[6];
        for (unsigned i = 0; i < 8 && frame && inRam(frame, 8); ++i) {
            const uint32_t ret =
                (static_cast<uint32_t>(peekWord(frame + 4)) << 16) |
                peekWord(frame + 6);
            std::printf(" $%06X", ret);
            const uint32_t next =
                (static_cast<uint32_t>(peekWord(frame)) << 16) |
                peekWord(frame + 2);
            // a chain that does not climb is not a chain
            if (next <= frame) break;
            frame = next;
        }
        std::printf("\n");
      });
    };
    // each recalibration: a read the driver could not finish
    mac.internalDrive().setRecalibrateObserver([&](unsigned from) {
        std::printf("RECALIBRATE from track %u at instruction %llu\n",
                    from, executed);
        std::printf("      senses:%s\n",
                    mac.internalDrive().recentSenses().c_str());
        if (o.trapHistory) {
            std::printf("      traps:");
            const size_t n = trapCount < kTraps ? trapCount : kTraps;
            for (size_t i = 0; i < n; ++i) {
                const TrapCall& t = traps[(trapAt + kTraps - n + i) % kTraps];
                const char* nm = osTrapName(t.word);
                std::printf("  $%04X %s", t.word, nm ? nm : "");
            }
            std::printf("\n");
        }
    });
    watchEject(mac.internalDrive());
    if constexpr (requires { mac.upperDrive(); }) watchEject(mac.upperDrive());
    if constexpr (requires { mac.externalDrive(); })
        watchEject(mac.externalDrive());

    bool tracing = o.trace > 0 && !o.haveFrom && !o.afterCommand &&
                   !o.afterRtcReads;
    unsigned long long traceLimit = o.trace;
    Address lastPc = cpu.state().pc;

    // --log-speed: the disk speed controller's levels over time
    unsigned lastSpeedLevel = 0xFFFF;
    unsigned long long speedLines = 0;

    std::vector<Step> steps;
    size_t stepIndex = 0;
    bool stepStarted = false;
    unsigned long long stepDeadline = 0;
    // a step that never finishes: cap it at about a minute
    constexpr unsigned long long kStepInstructionLimit = 40000000;
    if (!o.script.empty()) {
        bool ok = false;
        steps = readScript(o.script, ok);
        if (!ok) return 1;
        std::printf("SCRIPT %s\n       %zu step(s)\n", o.script.c_str(),
                    steps.size());
    }

    const auto startedAt = std::chrono::steady_clock::now();

    // the overlay follows from via resets: note each change
    MapMode lastMode = mac.machine().decoder().mode();

    for (; executed < o.steps; ++executed) {
        if (trapErrorsLeft && trapReturn && cpu.state().pc == trapReturn) {
            const int16_t result = int16_t(cpu.state().d[0] & 0xFFFFu);
            const bool osTrap = (trapReturnWord & 0x0800u) == 0;
            trapReturn = 0;
            // only os traps answer in D0 (bit 11 clear)
            if (osTrap && result < 0) {
                --trapErrorsLeft;
                const char* nm = osTrapName(trapReturnWord);
                std::printf("TRAP $%04X %s called from $%06X returned %d"
                            " at instruction %llu\n",
                            trapReturnWord, nm ? nm : "", trapReturnFrom,
                            int(result), executed);
            }
        }
        if (o.watchOverlay) {
            const MapMode now = mac.machine().decoder().mode();
            if (now != lastMode) {
                std::printf("MAP -> %s at instruction %llu, PC=$%06X SR=$%04X\n",
                            now == MapMode::Overlay ? "overlay" : "normal",
                            executed, cpu.state().pc, cpu.state().sr);
                lastMode = now;
            }
        }
        if (o.ejectHistory) note(cpu.state().pc);
        if (o.reportAt && cpu.state().pc == o.reportAt && reportsLeft) {
            --reportsLeft;
            const auto& st = cpu.state();
            std::printf("AT $%06X at instruction %llu, SR=$%04X%c",
                        o.reportAt, executed, st.sr, 10);
            for (int r = 0; r < 8; ++r)
                std::printf("       D%d=$%08X%s", r, st.d[r],
                            r % 4 == 3 ? "\n" : "");
            for (int r = 0; r < 8; ++r)
                std::printf("       A%d=$%08X%s", r, st.a[r],
                            r % 4 == 3 ? "\n" : "");
            // the top of the stack, raw
            std::printf("      stack at A7:");
            for (unsigned w = 0; w < 12; ++w) {
                const Address at = Address(st.a[7] + w * 2u);
                if (!inRam(at, 2)) break;
                std::printf(" %04X", peekWord(at));
            }
            std::printf("%c", 10);
            if (o.trapHistory) {
                std::printf("      traps just before (oldest first):%c", 10);
                const size_t n = trapCount < kTraps ? trapCount : kTraps;
                for (size_t i = 0; i < n; ++i) {
                    const TrapCall& t = traps[(trapAt + kTraps - n + i) % kTraps];
                    const char* nm = osTrapName(t.word);
                    if (i % 4 == 0) std::printf("       ");
                    std::printf("  $%04X %-14s from $%06X", t.word,
                                nm ? nm : "", t.at);
                    if (i % 4 == 3) std::printf("%c", 10);
                }
                std::printf("%c", 10);
            }
            if (lastEvent && inRam(lastEvent, 16)) {
                static const char* kWhat[] = {
                    "null", "mouseDown", "mouseUp", "keyDown", "keyUp",
                    "autoKey", "update", "disk", "activate"};
                const uint16_t what = peekWord(lastEvent);
                const uint32_t msg =
                    (static_cast<uint32_t>(peekWord(lastEvent + 2)) << 16) |
                    peekWord(lastEvent + 4);
                const uint16_t mods = peekWord(lastEvent + 14);
                std::printf("      last event: what %u (%s) message $%08X"
                            " modifiers $%04X%s%s%s%s%c",
                            what, what < 9 ? kWhat[what] : "?", msg, mods,
                            (mods & 0x0100) ? " cmd" : "",
                            (mods & 0x0200) ? " shift" : "",
                            (mods & 0x0800) ? " option" : "",
                            (mods & 0x1000) ? " control" : "", 10);
                if (what == 3 || what == 4 || what == 5)
                    std::printf("      key code $%02X, character $%02X%c",
                                (msg >> 8) & 0xFF, msg & 0xFF, 10);
            }
            // every drive's recent register reads
            std::printf("      lower:%s%c",
                        mac.internalDrive().recentSenses().c_str(), 10);
            if constexpr (requires { mac.upperDrive(); })
                std::printf("      upper:%s%c",
                            mac.upperDrive().recentSenses().c_str(), 10);
            if constexpr (requires { mac.externalDrive(); })
                std::printf("      extern:%s%c",
                            mac.externalDrive().recentSenses().c_str(), 10);
            std::printf("      stack:");
            for (unsigned k = 0; k < 10; ++k) {
                const Address at = st.a[7] + k * 4;
                if (!inRam(at, 4)) break;
                std::printf(" $%08X",
                            (static_cast<uint32_t>(peekWord(at)) << 16) |
                                peekWord(at + 2));
            }
            std::printf("\n");
        }
        const Address pc = cpu.state().pc;
        if (o.logSpeed && speedLines < 40) {
            const unsigned level = mac.internalDrive().speedControl();
            if (level != lastSpeedLevel) {
                lastSpeedLevel = level;
                std::printf("  speed: ASG width %3u -> %u.%02u rpm  at %llu\n",
                            level, mac.internalDrive().centiRpm() / 100,
                            mac.internalDrive().centiRpm() % 100, executed);
                ++speedLines;
            }
        }
        if (o.haveFrom && !tracing && pc == o.from) tracing = true;
        // --after-command: trace once the disk answered N commands
        if (o.afterRtcReads && !tracing &&
            mac.clockChip().secondsReads()[3] >= o.afterRtcReads)
            tracing = true;
        if (o.afterCommand && !tracing && disk &&
            disk->commandCount() >= o.afterCommand)
            tracing = true;
        if (o.watching && !watching && pc == o.watchFrom) watching = true;
        if (!o.bench) ++visits[pc];

        if (tracing && traced < traceLimit) {
            const Disassembly text = disassemble(pc, peekWord);
            std::printf("%6llu  $%06X  %-26s SR=%04X  "
                        "D0=%08X D1=%08X D2=%08X D3=%08X D4=%08X D5=%08X D6=%08X  A0=%08X A1=%08X A2=%08X  A5=%08X A6=%08X A7=%08X\n",
                        traced, pc, text.text.c_str(), cpu.state().sr,
                        cpu.state().d[0], cpu.state().d[1], cpu.state().d[2],
                        cpu.state().d[3], cpu.state().d[4], cpu.state().d[5],
                        cpu.state().d[6],
                        cpu.state().a[0], cpu.state().a[1], cpu.state().a[2],
                       cpu.state().a[5], cpu.state().a[6], cpu.state().a[7]);
            ++traced;
        }

        // --script: steps between instructions, as real input arrives
        while (!steps.empty() && stepIndex < steps.size()) {
            Step& step = steps[stepIndex];
            const bool starting = !stepStarted;
            if (starting) {
                stepStarted = true;
                stepDeadline = executed + kStepInstructionLimit;
                if (step.kind == Step::Run) stepDeadline = executed + step.a;
            }
            if (step.kind == Step::Run) {
                if (executed < stepDeadline) break;
            } else if (step.kind == Step::Goto) {
                // the pointer from low memory: RawMouse, where the cursor
                // is drawn (Mouse lags it while a menu tracks), vertical first
                const int v = int(int16_t(peekWord(0x82C)));
                const int h = int(int16_t(peekWord(0x82E)));
                const int wantH = int(step.a), wantV = int(step.b);
                // within a pixel is there: one count can move two
                if (std::abs(v - wantV) <= 1 && std::abs(h - wantH) <= 1) {
                    // arrived
                } else if (executed >= stepDeadline) {
                    std::printf("script: gave up steering to %d,%d - the "
                                "pointer is at %d,%d\n", wantH, wantV, h, v);
                } else {
                    if ((executed % 4000) == 0) {
                        // four counts a move, one within eight: a count is
                        // more than a pixel once the system accelerates
                        auto toward = [](int delta) {
                            const int most = (delta > 8 || delta < -8) ? 4 : 1;
                            if (delta > most) return most;
                            if (delta < -most) return -most;
                            return delta;
                        };
                        mac.moveMouse(toward(wantH - h), toward(wantV - v));
                    }
                    break;
                }
            } else if (step.kind == Step::Move) {
                mac.moveMouse(int(step.a), int(step.b));
            } else if (step.kind == Step::Button) {
                mac.setMouseButton(step.a != 0);
            } else if (step.kind == Step::Shot) {
                if (!writeBitmap(step.text, mac.video().frame()))
                    std::printf("script: could not write %s\n",
                                step.text.c_str());
                else
                    std::printf("script: wrote %s at instruction %llu\n",
                                step.text.c_str(), executed);
            } else if (step.kind == Step::Key) {
                const uint8_t code = static_cast<uint8_t>(step.a);
                if (step.b != 0) mac.key(code, true);
                if (step.b != 1) mac.key(code, false);
            } else if (step.kind == Step::Insert || step.kind == Step::Eject) {
                // the internal drive only, as `--floppy`: write back, eject, insert
                FloppyDrive& drive = mac.internalDrive();
                if (step.a != 0) {
                    std::printf("script: only drive 0, the internal one, here\n");
                } else {
                    if (drive.diskInserted()) {
                        drive.flush();
                        drive.eject();
                        std::printf("script: ejected the disk at instruction %llu\n", executed);
                    }
                    if (step.kind == Step::Insert) {
                        bool in = true;
                        if (auto mfm = MfmDisk::load("floppy", step.text))
                            drive.insert(std::move(*mfm), o.floppyReadOnly);
                        else if (auto gcr = GcrDisk::load("floppy", step.text))
                            drive.insert(std::move(*gcr), o.floppyReadOnly);
                        else in = false;
                        std::printf(in ? "script: inserted %s at instruction %llu\n"
                                       : "script: could not insert %s\n",
                                    step.text.c_str(), executed);
                    }
                }
            } else if (step.kind == Step::Disasm) {
                Address at = static_cast<Address>(step.b);
                for (long long i = 0; i < step.a; ++i) {
                    const Disassembly d = disassemble(at, peekWord);
                    std::printf("  $%06X  %04X  %s\n", at, peekWord(at),
                                d.text.c_str());
                    at += d.length;
                }
            } else if (step.kind == Step::Report) {
                const uint8_t* ram = mac.ram().data();
                const Address vector =
                    (Address(ram[0x1A6]) << 24) | (Address(ram[0x1A7]) << 16) |
                    (Address(ram[0x1A8]) << 8) | ram[0x1A9];
                std::printf("report PC=$%06X SR=$%04X  IFR=$%02X IER=$%02X"
                            "  T2 fired %u  $1A6=$%08X  disk %s  at %llu\n",
                            cpu.state().pc, cpu.state().sr,
                            mac.via().interruptFlags(),
                            mac.via().interruptEnable(),
                            mac.via().timer2Timeouts(), vector,
                            mac.internalDrive().diskInserted() ? "in" : "out",
                            executed);
            } else if (step.kind == Step::Find) {
                const uint32_t want = static_cast<uint32_t>(step.a);
                const uint8_t* ram = mac.ram().data();
                unsigned found = 0;
                std::printf("find $%08X:", want);
                for (size_t at = 0; at + 4 <= mac.ram().size(); at += 2) {
                    const uint32_t here =
                        (uint32_t(ram[at]) << 24) | (uint32_t(ram[at + 1]) << 16) |
                        (uint32_t(ram[at + 2]) << 8) | ram[at + 3];
                    if (here != want) continue;
                    if (found < 12) std::printf(" $%06X", unsigned(at));
                    ++found;
                }
                std::printf("  (%u)\n", found);
            } else if (step.kind == Step::Peek) {
                std::printf("peek $%06llX:", (unsigned long long)step.a);
                for (long long i = 0; i < step.b; ++i) {
                    const Address at = static_cast<Address>(step.a + i);
                    const uint8_t byte =
                        at < mac.ram().size() ? mac.ram().data()[at] : 0;
                    std::printf(" %02X", byte);
                }
                std::printf("\n");
            } else if (step.kind == Step::Trace) {
                traced = 0;
                traceLimit = static_cast<unsigned long long>(step.a);
                tracing = true;
                std::printf("script: tracing %lld instruction(s) from here\n",
                            step.a);
            } else if (step.kind == Step::Say) {
                std::printf("script:%s (instruction %llu)\n", step.text.c_str(),
                            executed);
            }
            ++stepIndex;
            stepStarted = false;
        }

        // --mouse-after: steady travel once the machine has settled
        if (o.mouseAfter && executed >= o.mouseAfter &&
            (executed % 20000) == 0)
            mac.moveMouse(o.mouseSupply, o.mouseSupply);

        const unsigned cycles = cpu.step();
        // the scheduler is the clock; the cpu is one participant
        scheduler.runUntil(scheduler.now() + cycles * cpuTick);

        if (cpu.state().halted) {
            std::printf("\nHALTED after %llu instructions at $%06X\n", executed, pc);
            break;
        }
        if (cpu.stopped() && cpu.interruptLevel() == 0) {
            std::printf("\nSTOPPED with no interrupt pending, after %llu "
                        "instructions at $%06X\n", executed, pc);
            break;
        }
        lastPc = pc;
    }

    const double machineSeconds =
        static_cast<double>(scheduler.now()) /
        static_cast<double>(mac.machine().clock().masterRate());
    const double wallSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                      startedAt).count();

    std::printf("\nran %llu instructions, %.0f master ticks (%.3f ms of machine time)\n",
                executed, static_cast<double>(scheduler.now()),
                1000.0 * machineSeconds);
    // emulated over real time: the number worth watching
    if (wallSeconds > 0.0)
        std::printf("speed: %.3f s of wall time, %.0f instructions/s, "
                    "%.2fx real time\n",
                    wallSeconds, static_cast<double>(executed) / wallSeconds,
                    machineSeconds / wallSeconds);
    std::printf("PC=$%06X  SR=$%04X  map=%s  video frame %u line %u\n",
                cpu.state().pc, cpu.state().sr,
                mapModeName(mac.machine().decoder().mode()),
                mac.video().frameCount(), mac.video().line());
    std::printf("last PC before the end: $%06X\n", lastPc);
    // where the video generator is pointed
    const uint8_t* ram = mac.ram().data();
    auto bufferSummary = [&](Address base) {
        unsigned set = 0;
        for (size_t i = 0; i < ClassicVideo::kFrameBytes; ++i)
            set += __builtin_popcount(ram[base + i]);
        return set;
    };
    if (disk) {
        // the whole command block
        std::string cdb;
        for (uint8_t byte : disk->lastCommandBlock()) {
            char hex[8];
            std::snprintf(hex, sizeof hex, " %02X", byte);
            cdb += hex;
        }
        std::printf("disk:  %u command%s executed, last was%s\n",
                    disk->commandCount(), disk->commandCount() == 1 ? "" : "s",
                    cdb.empty() ? " none" : cdb.c_str());
        std::printf("disk:  %llu overrun(s); %llu seek(s), %llu cache hit(s), %llu ring stall(s), cylinder %u\n",
                    disk->overruns(), disk->mechanism().seeks(), disk->mechanism().hits(),
                    disk->mechanism().stalls(), disk->mechanism().cylinder());
        if (disk->refusalCount()) {
            std::string bad;
            for (uint8_t byte : disk->refusedCommand()) {
                char hex[8];
                std::snprintf(hex, sizeof hex, " %02X", byte);
                bad += hex;
            }
            std::printf("disk:  %u refused, last was%s - sense key $%02X\n",
                        disk->refusalCount(), bad.c_str(),
                        disk->refusedSenseKey());
        }
    }
    // the keyboard and adb exchanges, counted
    if constexpr (requires { mac.adb(); })
        std::printf("adb:   state %u, %u command(s), last $%02X, %u byte(s) to "
                    "the host, %u from it\n",
                    static_cast<unsigned>(mac.adb().state()),
                    mac.adb().commands(), mac.adb().lastCommand(),
                    mac.adb().bytesToHost(), mac.adb().bytesFromHost());
    if constexpr (requires { mac.adb(); }) {
        // the adb device table (ADBBase $0CF8): 12 bytes a device
        const Address base =
            (static_cast<uint32_t>(peekWord(0x0CF8)) << 16) | peekWord(0x0CFA);
        if (base && inRam(base, 16 * 12)) {
            std::printf("adbt:  device table at $%06X:", base);
            unsigned seen[16] = {};
            unsigned devices = 0, duplicated = 0;
            for (unsigned i = 0; i < 16; ++i) {
                const Address at = Address(base + i * 12u);
                const uint16_t head = peekWord(at);
                const unsigned present = head >> 8;
                const unsigned address = head & 0xFFu;
                const unsigned origin = peekWord(at + 2) >> 8;
                if (!present) continue;
                ++devices;
                if (address < 16 && seen[address]++) ++duplicated;
                std::printf("%c         at %2u (found at %2u) service $%06X"
                            " data $%06X", 10, address, origin,
                            (static_cast<uint32_t>(peekWord(at + 4)) << 16) |
                                peekWord(at + 6),
                            (static_cast<uint32_t>(peekWord(at + 8)) << 16) |
                                peekWord(at + 10));
            }
            if (!devices) std::printf(" empty");
            std::printf("%c       %u device(s), %u of them a second entry for"
                        " an address already claimed%c",
                        10, devices, duplicated, 10);
        }
    }
    if constexpr (requires { mac.adb(); }) {
        // the pointer: MTemp, RawMouse, Mouse
        std::printf("mouse: MTemp %d,%d  RawMouse %d,%d  Mouse %d,%d\n",
                    (int)(int16_t)peekWord(0x82A), (int)(int16_t)peekWord(0x828),
                    (int)(int16_t)peekWord(0x82E), (int)(int16_t)peekWord(0x82C),
                    (int)(int16_t)peekWord(0x832), (int)(int16_t)peekWord(0x830));
        // whether the drive still holds its disk
        std::printf("       floppy %s the drive, motor %s\n",
                    mac.internalDrive().diskInserted() ? "still in"
                                                       : "GONE from",
                    mac.internalDrive().motorRunning() ? "on" : "off");
        std::printf("       transceiver %s, %u half cycle(s) done, edge %s, running %s\n",
                    mac.adb().phaseName(), mac.adb().halfCyclesDone(),
                    mac.adb().edgePending() ? "pending" : "NONE",
                    mac.adb().started() ? "yes" : "no");
        std::printf("       last commands:%s\n",
                    mac.adb().recentCommands().c_str());
        std::printf("       commands issued:");
        const unsigned* h = mac.adb().commandHistogram();
        for (unsigned c = 0; c < 256; ++c)
            if (h[c]) std::printf(" $%02X x%u", c, h[c]);
        std::printf("\n");
    }
    // KeyMap ($0174) and KeyLast ($018A); then the mounted volumes
    {
        std::printf("vols: ");
        Address v = (static_cast<uint32_t>(peekWord(0x358)) << 16) |
                    peekWord(0x35A);
        if (!v) std::printf(" none");
        for (unsigned i = 0; i < 8 && v && inRam(v, 0x54); ++i) {
            std::printf(" [sig $%04X drive %d vRefNum %d]", peekWord(v + 0x08),
                        (int)(int16_t)peekWord(v + 0x48),
                        (int)(int16_t)peekWord(v + 0x4E));
            const uint32_t next =
                (static_cast<uint32_t>(peekWord(v)) << 16) | peekWord(v + 2);
            if (next == v) break;
            v = next;
        }
        std::printf("\n");
    }
    // the trap ring at the end
    if (o.trapHistory) {
        std::printf("traps: (oldest first, %zu made in all)\n", trapCount);
        const size_t n = trapCount < kTraps ? trapCount : kTraps;
        for (size_t i = 0; i < n; ++i) {
            const TrapCall& t = traps[(trapAt + kTraps - n + i) % kTraps];
            const char* nm = osTrapName(t.word);
            if (i % 4 == 0) std::printf("      ");
            std::printf("  $%04X %-14s from $%06X", t.word, nm ? nm : "", t.at);
            if (i % 4 == 3) std::printf("\n");
        }
        std::printf("\n");
    }
    // the dbra calibrations, then BootDrive and the finder's startup volume
    {
        const uint32_t a5 = (static_cast<uint32_t>(peekWord(0x904)) << 16) |
                            peekWord(0x906);
        std::printf("boot:  BootDrive %d, CurrentA5 $%06X", 
                    (int)(int16_t)peekWord(0x210), a5);
        if (inRam(a5 - 0xEC, 2))
            std::printf(", Finder startup vRefNum %d",
                        (int)(int16_t)peekWord(a5 - 0xEC));
        std::printf("\n");
    }
    if (readErrors) {
        std::printf("       %llu read(s) came back with an error:", readErrors);
        for (const auto& e : readErrorCodes)
            std::printf(" %d x%u", e.first, e.second);
        std::printf("\n");
    }
    if (!readSpin.empty()) {
        std::vector<Tick> v = readSpin;
        std::sort(v.begin(), v.end());
        // gaps in revolutions at a nominal 472 rpm
        const double perRev = double(mac.machine().clock().masterRate()) * 60.0 / 472.0;
        std::printf("       disk rotation per read, in revolutions:"
                    " min %.2f  median %.2f  p90 %.2f  max %.2f\n",
                    double(v.front()) / perRev,
                    double(v[v.size() / 2]) / perRev,
                    double(v[v.size() * 9 / 10]) / perRev,
                    double(v.back()) / perRev);
    }
    if (reads)
        std::printf("       first .Sony read at instruction %llu, last at %llu\n",
                    firstRead, lastRead);
    if (reads)
        std::printf("disk io: %llu _Read(s) of the .Sony driver, %llu byte(s), %zu distinct offset(s), %llu repeat(s)\n",
                    reads, readBytes, readAt.size(), rereads);
    // $0D00 is TimeDBRA, $0D02 TimeSCCDB
    std::printf("time:  TimeDBRA %u, TimeSCCDB %u, TimeSCSIDB %u\n",
                peekWord(0xD00), peekWord(0xD02), peekWord(0xB24));
    if constexpr (requires { mac.adbMouse(); })
        std::printf("adbm:  %d,%d of travel still unreported, asking: %s\n",
                    mac.adbMouse().pendingX(), mac.adbMouse().pendingY(),
                    mac.adbMouse().serviceRequested() ? "yes" : "no");
    if constexpr (requires { mac.adbKeyboard(); })
        std::printf("kbd:   %zu transition(s) waiting at the keyboard, asking: %s\n",
                    mac.adbKeyboard().pendingTransitions(),
                    mac.adbKeyboard().serviceRequested() ? "yes" : "no");
    unsigned keysDown = 0;
    std::printf("keys:  KeyMap");
    for (Address a = 0x174; a < 0x184; a += 2) {
        const uint16_t w = peekWord(a);
        std::printf(" %04X", w);
        for (unsigned b = 0; b < 16; ++b)
            if (w & (1u << b)) ++keysDown;
    }
    std::printf("  (%u key(s) down)  KeyLast $%04X\n",
                keysDown, peekWord(0x18A));
    if constexpr (requires { mac.keyboard(); })
        std::printf("kbd:   %u exchange(s), last command $%02X\n",
                    mac.keyboard().exchanges(), mac.keyboard().lastCommand());
    // which sound buffer the generator fetches
    std::printf("sound: fetching $%06X, the %s buffer\n",
                mac.sound().currentSoundBase(),
                mac.sound().currentSoundBase() == mac.sound().mainSoundBase()
                    ? "main" : "ALTERNATE");
    std::printf("disk:  ASG level %u, internal drive %u.%02u rpm"
                " (medium implies %u.%02u)\n",
                AnalogSignalGenerator::level(mac.sound().diskSpeed(),
                                             uint8_t(mac.internalDrive().twiggy()
                                                         ? AnalogSignalGenerator::kTwiggySeed
                                                         : AnalogSignalGenerator::kSeed)),
                mac.internalDrive().centiRpm() / 100,
                mac.internalDrive().centiRpm() % 100,
                mac.internalDrive().nominalCentiRpm() / 100,
                mac.internalDrive().nominalCentiRpm() % 100);
    {
        unsigned lo = 255, hi = 0, nonzero = 0;
        for (uint8_t v : mac.sound().diskSpeed()) {
            if (v < lo) lo = v;
            if (v > hi) hi = v;
            if (v) ++nonzero;
        }
        std::printf("       speed buffer: %u entries, %u non-zero, low %u high %u\n",
                    unsigned(mac.sound().diskSpeed().size()), nonzero, lo, hi);
    }
    // the driver's last register reads
    if constexpr (requires { mac.driveSelectChanges(); })
        std::printf("       vDriveSel moved %llu time(s), %llu with a disk turning\n",
                    mac.driveSelectChanges(),
                    mac.driveSelectChangesWhileSpinning());
    std::printf("       medium turning for %llu of %llu master ticks (%.1f%%)\n",
                (unsigned long long)mac.internalDrive().spinningTicks(),
                (unsigned long long)mac.machine().scheduler().now(),
                mac.machine().scheduler().now()
                    ? 100.0 * double(mac.internalDrive().spinningTicks()) /
                          double(mac.machine().scheduler().now())
                    : 0.0);
    std::printf("       head changed side with the disk turning %llu time(s)\n",
                mac.internalDrive().sideFlipsWhileSpinning());
    std::printf("       disk-switched %s, acknowledged %llu time(s), %llu unknown write(s)\n",
                mac.internalDrive().switchedStanding() ? "STANDING" : "quiet",
                mac.internalDrive().switchedClears(),
                mac.internalDrive().unknownWrites());
    std::printf("       tracks:%s\n",
                mac.internalDrive().recentTracks().c_str());
    std::printf("       senses:%s\n",
                mac.internalDrive().recentSenses().c_str());
    std::printf("       head at track %u, %llu nibbles delivered, %llu head step(s)\n",
                mac.internalDrive().track(),
                (unsigned long long)mac.internalDrive().nibbleSerial(),
                mac.internalDrive().steps());
    if (const TwiggyDrive* tw = mac.internalDrive().twiggy()) {
        std::printf("twiggy: carriage %d half-steps (optical %s), phases %d%d%d%d, "
                    "head select %u, %s\n",
                    tw->carriage(),
                    tw->opticalSensed() ? "high" : "low", tw->phase(0), tw->phase(1),
                    tw->phase(2), tw->phase(3), tw->headSelect() ? 1u : 0u,
                    tw->spinning() ? "spinning" : "not spinning");
        int off = 0;
        const int under = tw->trackUnderHead(&off);
        std::printf("        under the head: track %d (%+d half-steps), readable %s; "
                    "%llu stepper move(s), %llu stall(s), %llu unknown sense(s), "
                    "%llu eject(s)\n",
                    under, off, tw->readable() ? "yes" : "no", tw->phaseChanges(),
                    tw->stalls(), tw->unknownSenses(), tw->ejects());
    }
    if constexpr (requires { mac.mouse(); }) {
        if (o.mouseAfter) {
            std::printf("mouse: wheel %u counts/s, queue %d, %llu counts of "
                        "travel discarded; SCC missed %u transitions on A, "
                        "%u on B\n",
                        mac.mouse().countsPerSecond(), mac.mouse().maxPending(),
                        mac.mouse().discarded(),
                        mac.scc().missedExternalStatus(Scc::kChannelA),
                        mac.scc().missedExternalStatus(Scc::kChannelB));
        }
    }
    if (!o.pram.empty()) {
        FILE* f = std::fopen(o.pram.c_str(), "wb");
        if (f) {
            uint8_t kept[RealTimeClock::kBatteryFileBytes];
            mac.clockChip().saveBatteryFile(kept);
            std::fwrite(kept, 1, sizeof kept, f);
            std::fclose(f);
        }
    }
    std::printf("rtc:   %u serial byte%s, seconds counter %u\n",
                mac.clockChip().bytesTransferred(),
                mac.clockChip().bytesTransferred() == 1 ? "" : "s",
                mac.clockChip().seconds());
    std::printf("       seconds registers read %u/%u/%u/%u times\n",
                mac.clockChip().secondsReads()[0],
                mac.clockChip().secondsReads()[1],
                mac.clockChip().secondsReads()[2],
                mac.clockChip().secondsReads()[3]);
    if (!deviceBusErrors.empty()) {
        std::printf("bus errors (the watchdog ended the cycle):\n");
        for (const auto& e : deviceBusErrors)
            std::printf("  %-16s %llu\n", e.first.c_str(), e.second);
    }
    // --dump: every place holding this long
    if (o.dumpFrom) {
        std::printf("dump from $%06X:%c", o.dumpFrom, 10);
        for (unsigned w = 0; w < o.dumpWords; w += 8) {
            const Address row = Address(o.dumpFrom + w * 2u);
            if (!inRam(row, 16)) break;
            std::printf("  $%06X ", row);
            for (unsigned i = 0; i < 8; ++i)
                std::printf(" %04X", peekWord(Address(row + i * 2u)));
            std::printf("%c", 10);
        }
    }
    if (o.findLongGiven) {
        const uint32_t want = static_cast<uint32_t>(o.findLong);
        std::printf("longword $%08X in RAM:%c", want, 10);
        unsigned found = 0;
        for (Address at = 0; inRam(at, 4) && found < 64; at += 2) {
            const uint32_t here =
                (static_cast<uint32_t>(peekWord(at)) << 16) | peekWord(at + 2);
            if (here != want) continue;
            ++found;
            std::printf("  at $%06X, around it:", at);
            for (int w = -6; w < 8; ++w) {
                const long a = long(at) + w * 2;
                if (a < 0 || !inRam(Address(a), 2)) continue;
                std::printf("%s%04X", w == 0 ? " [" : (w == 2 ? "] " : " "),
                            peekWord(Address(a)));
            }
            std::printf("%c", 10);
        }
        if (!found) std::printf("  nowhere%c", 10);
    }
    if (o.disasmEnd) {
        std::printf("listing from $%06X:\n", o.disasmEnd);
        Address at = o.disasmEnd;
        for (unsigned i = 0; i < o.disasmEndCount; ++i) {
            const Disassembly d = disassemble(at, peekWord);
            std::printf("  $%06X  %04X  %s\n", at, peekWord(at),
                        d.text.c_str());
            at += d.length;
        }
    }
    std::printf("device accesses:\n");
    for (const auto& [device, count] : deviceAccesses)
        std::printf("  %-16s %llu\n", device.c_str(), count);
    reportCdRoms(cdroms);
    std::printf("video: vPage2=%s  main $%06X (%u bits set)  alt $%06X (%u bits set)\n",
                mac.video().screenPage().level() ? "main" : "ALTERNATE",
                mac.video().mainScreenBase(),
                bufferSummary(mac.video().mainScreenBase()),
                mac.video().alternateScreenBase(),
                bufferSummary(mac.video().alternateScreenBase()));

    // the ten hottest addresses
    std::printf("\nhottest addresses:\n");
    std::multimap<unsigned long long, Address> byCount;
    for (const auto& [addr, count] : visits) byCount.emplace(count, addr);
    unsigned shown = 0;
    for (auto it = byCount.rbegin(); it != byCount.rend() && shown < 10; ++it, ++shown)
        std::printf("  $%06X  %llu\n", it->second, it->first);
    // how much ran outside rom
    size_t outsideRom = 0;
    for (const auto& visit : visits) {
        const Address at = visit.first & 0xFFFFFFu;
        if (at < MacintoshPlus::kRomBase ||
            at >= MacintoshPlus::kRomBase + 0x100000)
            ++outsideRom;
    }
    std::printf("  (%zu distinct addresses executed, %zu of them outside ROM)\n",
                visits.size(), outsideRom);

    if (!o.audio.empty()) {
        // the sample rate is the horizontal scan rate
        const unsigned rate = static_cast<unsigned>(
            MacintoshPlus::kDotClock / ClassicVideo::kPixelsPerLine);
        if (writeWave(o.audio, speaker, rate))
            std::printf("wrote %s (%zu sample%s at %u Hz, %.2f s)\n",
                        o.audio.c_str(), speaker.size(),
                        speaker.size() == 1 ? "" : "s", rate,
                        rate ? double(speaker.size()) / rate : 0.0);
        else
            std::printf("could not write %s\n", o.audio.c_str());
        // silence is a constant: did anything move
        uint8_t low = 255, high = 0;
        for (uint8_t v : speaker) {
            if (v < low) low = v;
            if (v > high) high = v;
        }
        if (!speaker.empty())
            std::printf("sound: levels %u to %u, swing %u\n",
                        low, high, unsigned(high - low));
    }

    // whether software switched the swim to its ism
    if constexpr (requires { mac.swim(); }) {
        if (Swim* swim = mac.swim()) {
            std::printf("swim:  %s, %llu unlock(s), %u byte(s) into the next "
                        "attempt\n", swim->ismSelected() ? "ISM" : "IWM",
                        swim->unlocks(), swim->unlockProgress());
            std::printf("       mode $%02X setup $%02X phase $%02X error $%02X, "
                        "%llu byte(s) delivered, %llu missed\n",
                        swim->modeRegister(), swim->setupRegister(),
                        swim->phaseRegister(), swim->errorRegister(),
                        swim->bytesDelivered(), swim->bytesMissed());
        }
    }

    // the floppy write path's use
    if (mac.iwm().writeStateEntries() != 0)
        std::printf("\nfloppy write path: %llu entr%s to the write state, "
                    "%llu nibble%s accepted, %llu bit cell%s laid down, "
                    "%llu underrun%s\n",
                    mac.iwm().writeStateEntries(),
                    mac.iwm().writeStateEntries() == 1 ? "y" : "ies",
                    mac.iwm().nibblesAccepted(),
                    mac.iwm().nibblesAccepted() == 1 ? "" : "s",
                    mac.iwm().cellsWritten(),
                    mac.iwm().cellsWritten() == 1 ? "" : "s",
                    mac.iwm().underruns(),
                    mac.iwm().underruns() == 1 ? "" : "s");
    // a written floppy goes back to its file
    if (mac.internalDrive().mediumDirty()) {
        const auto wrote = mac.internalDrive().flush();
        if (wrote)
            std::printf("\nfloppy: %u track%s written; %u of %u sector%s on them "
                        "still decode, %u changed. Written back to %s\n",
                        wrote->tracks, wrote->tracks == 1 ? "" : "s",
                        wrote->decoded, wrote->expected,
                        wrote->expected == 1 ? "" : "s", wrote->changed,
                        o.floppy.c_str());
        else
            std::printf("\nfloppy: could not write back to %s\n",
                        o.floppy.c_str());
    }

    if (!o.screenshot.empty()) {
        if (writeBitmap(o.screenshot, mac.video().frame()))
            std::printf("\nwrote %s (%u x %u, what the beam last laid down)\n",
                        o.screenshot.c_str(), ClassicVideo::kVisiblePixelsPerLine,
                        ClassicVideo::kVisibleLines);
        else
            std::printf("\ncould not write %s\n", o.screenshot.c_str());
    }
    return 0;
}

int main(int argc, char** argv) {
    // --serve: allocate from the arena from the first object on
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--serve" && !arena::enable())
            std::printf("could not reserve the snapshot memory\n");
    // --disasm-file FILE OFFSET COUNT: 68000 code in a file
    for (int i = 1; i + 3 < argc; ++i)
        if (std::string(argv[i]) == "--disasm-file") {
            std::vector<uint8_t> bytes;
            if (std::FILE* f = std::fopen(argv[i + 1], "rb")) {
                int ch;
                while ((ch = std::fgetc(f)) != EOF) bytes.push_back(uint8_t(ch));
                std::fclose(f);
            }
            if (bytes.empty()) { std::printf("could not read %s\n", argv[i + 1]); return 1; }
            auto word = [&bytes](Address at) -> uint16_t {
                const size_t n = bytes.size();
                return uint16_t((bytes[at % n] << 8) | bytes[(at + 1) % n]);
            };
            Address at = Address(std::strtoull(argv[i + 2], nullptr, 0));
            const unsigned long long count = std::strtoull(argv[i + 3], nullptr, 0);
            for (unsigned long long k = 0; k < count && at + 1 < bytes.size(); ++k) {
                const Disassembly d = disassemble(at, word);
                std::printf("  $%06X  ", at);
                for (unsigned w = 0; w < 5; ++w)
                    std::printf(w * 2 < d.length ? "%04X " : "     ", word(at + w * 2));
                std::printf(" %s\n", d.text.c_str());
                at += d.length;
            }
            return 0;
        }
    // --disasm-ppc-file FILE OFFSET COUNT: powerpc code in a file, addresses as offsets
    for (int i = 1; i + 3 < argc; ++i)
        if (std::string(argv[i]) == "--disasm-ppc-file") {
            std::vector<uint8_t> bytes;
            if (std::FILE* f = std::fopen(argv[i + 1], "rb")) {
                int ch;
                while ((ch = std::fgetc(f)) != EOF) bytes.push_back(uint8_t(ch));
                std::fclose(f);
            }
            if (bytes.empty()) { std::printf("could not read %s\n", argv[i + 1]); return 1; }
            uint32_t at = uint32_t(std::strtoull(argv[i + 2], nullptr, 0)) & ~3u;
            const unsigned long long count = std::strtoull(argv[i + 3], nullptr, 0);
            for (unsigned long long k = 0; k < count && at + 3 < bytes.size(); ++k, at += 4) {
                const uint32_t w = uint32_t(bytes[at]) << 24 | uint32_t(bytes[at + 1]) << 16 |
                                   uint32_t(bytes[at + 2]) << 8 | bytes[at + 3];
                std::printf("  $%06X  %08X  %s\n", unsigned(at), unsigned(w), Ppc601::disassemble(w, at).c_str());
            }
            return 0;
        }
    // --disasm-hc05-file FILE OFFSET ORIGIN COUNT: 68HC05 code
    for (int i = 1; i + 4 < argc; ++i)
        if (std::string(argv[i]) == "--disasm-hc05-file") {
            std::vector<uint8_t> bytes;
            if (std::FILE* f = std::fopen(argv[i + 1], "rb")) {
                int ch;
                while ((ch = std::fgetc(f)) != EOF) bytes.push_back(uint8_t(ch));
                std::fclose(f);
            }
            if (bytes.empty()) { std::printf("could not read %s\n", argv[i + 1]); return 1; }
            const size_t offset = size_t(std::strtoull(argv[i + 2], nullptr, 0));
            const unsigned origin = unsigned(std::strtoul(argv[i + 3], nullptr, 0));
            const unsigned long long count = std::strtoull(argv[i + 4], nullptr, 0);
            auto byteAt = [&](uint16_t a) -> uint8_t {
                const size_t at = offset + uint16_t(a - origin);
                return at < bytes.size() ? bytes[at] : 0xFF;
            };
            uint16_t at = uint16_t(origin);
            for (unsigned long long k = 0; k < count; ++k) {
                const M68hc05::Disassembly d = M68hc05::disassemble(at, byteAt);
                std::printf("  $%04X  ", at);
                for (unsigned b = 0; b < 3; ++b)
                    std::printf(b < d.length ? "%02X " : "   ", byteAt(uint16_t(at + b)));
                std::printf(" %s\n", d.text.c_str());
                at = uint16_t(at + d.length);
            }
            return 0;
        }
    Options o = parse(argc, argv);
    std::printf("%s\n", versionString());

    const MachineProfile* profile = profileForId(o.machine);
    if (!profile) {
        std::printf("unknown machine \"%s\". Known machines:\n", o.machine.c_str());
        for (const MachineProfile& p : kMachineProfiles)
            std::printf("  %-6s %s (%s, %zu KB ROM)\n", p.id, p.name,
                        p.processor, p.romSize / 1024);
        return 1;
    }

    auto rom = RomImage::load(o.rom);
    if (!rom) {
        std::printf("could not load ROM: %s\n", o.rom.c_str());
        return 1;
    }
    std::printf("MACHINE %s (%s)\n", profile->name, profile->processor);
    std::printf("ROM   %s\n      %zu bytes, checksum $%08X\n",
                o.rom.c_str(), rom->bytes().size(), rom->storedChecksum());
    if (rom->bytes().size() != profile->romSize)
        std::printf("      note: a %s takes a %zu KB ROM and this one is %zu KB\n",
                    profile->name, profile->romSize / 1024,
                    rom->bytes().size() / 1024);

    // refuse what the machine cannot honour
    if (!o.floppy.empty() && profile->internalFloppyDrives == 0) {
        std::printf("a %s has no floppy drive\n", profile->name);
        return 1;
    }
    // no scsi controller, no hard disk
    if (!o.disk.empty() && !profile->hasScsi) {
        std::printf("a %s has no SCSI bus\n", profile->name);
        return 1;
    }
    // --mouse-rate and --mouse-pending need a quadrature mouse
    if ((o.mouseRate || o.mousePending) && !profile->hasQuadratureMouse) {
        std::printf("a %s has no quadrature mouse - it reports over Apple "
                    "Desktop Bus, so --mouse-rate and --mouse-pending do not "
                    "apply (--mouse-after still does)\n", profile->name);
        return 1;
    }
    if (!o.ramGiven) o.ram = profile->defaultRam;
    if (o.ram && !profile->supportsRamSize(o.ram)) {
        std::printf("a %s was never built with %zu KB of RAM. It takes:",
                    profile->name, o.ram / 1024);
        for (unsigned i = 0; i < profile->ramSizeCount; ++i)
            std::printf(" %zu KB", profile->ramSizes[i] / 1024);
        std::printf("\n");
        return 1;
    }

    switch (profile->kind) {
        case MachineKind::MacintoshSE:
            return runMachine<MacintoshSE>(o, std::move(*rom));
        case MachineKind::MacintoshSeFdhd:
            return runMachine<MacintoshSeFdhd>(o, std::move(*rom));
        case MachineKind::MacintoshClassic:
            return runMachine<MacintoshClassic>(o, std::move(*rom));
        case MachineKind::Macintosh128K:
            return runMachine<Macintosh128K>(o, std::move(*rom));
        case MachineKind::MacintoshTwiggy:
            return runMachine<MacintoshTwiggy>(o, std::move(*rom));
        case MachineKind::Macintosh512K:
            return runMachine<Macintosh512K>(o, std::move(*rom));
        case MachineKind::Macintosh512Ke:
            return runMachine<Macintosh512Ke>(o, std::move(*rom));
        case MachineKind::MacintoshII:
        case MachineKind::MacintoshIIFdhd:
        case MachineKind::MacintoshIIx:
        case MachineKind::MacintoshIIcx:
        case MachineKind::MacintoshSE30:
        case MachineKind::MacintoshPortable:
        case MachineKind::MacintoshPowerBook100:
        case MachineKind::MacintoshIIci:
        case MachineKind::MacintoshLC:
        case MachineKind::MacintoshIIsi:
        case MachineKind::MacintoshClassicII:
        case MachineKind::MacintoshLCII:
        case MachineKind::MacintoshIIvx:
        case MachineKind::MacintoshIIvi:
        case MachineKind::MacintoshIIfx:
        case MachineKind::MacintoshQuadra700:
        case MachineKind::MacintoshQuadra900:
        case MachineKind::MacintoshQuadra950:
        case MachineKind::MacintoshPowerBook140:
        case MachineKind::MacintoshPowerBook170:
        case MachineKind::MacintoshPowerBook145:
        case MachineKind::MacintoshPowerBook145B:
        case MachineKind::MacintoshPowerBook160:
        case MachineKind::MacintoshPowerBook180:
        case MachineKind::MacintoshPowerBook165:
        case MachineKind::MacintoshPowerBook165c:
        case MachineKind::MacintoshPowerBook180c:
        case MachineKind::MacintoshPowerBookDuo210:
        case MachineKind::MacintoshPowerBookDuo230:
        case MachineKind::MacintoshPowerBookDuo250:
        case MachineKind::MacintoshPowerBookDuo270c:
        case MachineKind::MacintoshPowerBookDuo280:
        case MachineKind::MacintoshPowerBookDuo280c:
        case MachineKind::MacintoshPowerBook150:
        case MachineKind::MacintoshColorClassic:
        case MachineKind::MacintoshLCIII:
        case MachineKind::MacintoshCentris610:
        case MachineKind::MacintoshCentris650:
        case MachineKind::MacintoshQuadra610:
        case MachineKind::MacintoshQuadra650:
        case MachineKind::MacintoshQuadra800:
        case MachineKind::MacintoshLC475:
        case MachineKind::MacintoshQuadra605:
        case MachineKind::MacintoshLC575:
        case MachineKind::MacintoshLC550:
        case MachineKind::MacintoshLC520:
        case MachineKind::MacintoshColorClassicII:
        case MachineKind::MacintoshTV:
        case MachineKind::MacintoshLC630:
        case MachineKind::MacintoshQuadra630:
        case MachineKind::MacintoshLC580:
        case MachineKind::MacintoshQuadra840AV:
        case MachineKind::MacintoshCentris660AV:
        case MachineKind::MacintoshPowerBook520:
        case MachineKind::MacintoshPowerBook520c:
        case MachineKind::MacintoshPowerBook540:
        case MachineKind::MacintoshPowerBook540c:
        case MachineKind::MacintoshPowerBook190:
        case MachineKind::MacintoshPowerBook190cs:
        case MachineKind::MacintoshPowerBook5300:
        case MachineKind::MacintoshPowerBook5300cs:
        case MachineKind::MacintoshPowerBook5300c:
        case MachineKind::MacintoshPowerBook5300ce:
        case MachineKind::MacintoshPowerBookDuo2300c:
        case MachineKind::MacintoshPowerBook1400cs_117:
        case MachineKind::MacintoshPowerBook1400c_117:
        case MachineKind::MacintoshPowerBook1400cs_133:
        case MachineKind::MacintoshPowerBook1400c_133:
        case MachineKind::MacintoshPowerBook1400cs_166:
        case MachineKind::MacintoshPowerBook1400c_166:
        case MachineKind::MacintoshPowerBook3400c_180:
        case MachineKind::MacintoshPowerBook3400c_200:
        case MachineKind::MacintoshPowerBook3400c_240:
        case MachineKind::MacintoshPowerBookG3:
        case MachineKind::MacintoshPerforma600:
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
        case MachineKind::PowerMacintoshG3_233:
        case MachineKind::PowerMacintoshG3_266:
        case MachineKind::PowerMacintoshG3_300:
        case MachineKind::PowerMacintoshG3_333:
        case MachineKind::PowerMacintoshG3AllInOne_233:
        case MachineKind::PowerMacintoshG3AllInOne_266:
            // every machine but the compact ones goes through MachineHost
            return runHosted(o, std::move(*rom), *profile);
        case MachineKind::MacintoshPlus:
            break;
    }
    return runMachine<MacintoshPlus>(o, std::move(*rom));
}
