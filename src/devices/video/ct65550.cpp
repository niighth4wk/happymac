// ct65550.cpp - the 65550's pci side, vga registers, palette and picture
// references: Chips 65550 Data Sheet rev 1.5 ("DS"); Apple's chips65550 FCode and driver in the PowerBook 3400 rom

#include "happymac/devices/video/ct65550.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace happymac {

namespace {
constexpr uint32_t kStatusBits = 0x0280'0000;  // medium DEVSEL*, fast back to back (DS 11-4)
constexpr uint32_t kAddressStepping = 1u << 7;
constexpr uint32_t kCommandWritable = 0x0163, kStatusByOnes = 0xC800'0000;
constexpr uint8_t kPanelOff = 1u << 3;     // FR05
constexpr uint8_t kEightBitDac = 1u << 7, kCursorOn = 1u << 4, kExtraPalette = 1u << 0;  // XR80

uint8_t swappedLane(unsigned mode) { return mode == 1 ? 1 : mode == 2 ? 3 : 0; }
uint32_t swapLong(uint32_t v) { return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24; }
}  // namespace

Ct65550::Ct65550(std::string name, size_t vramBytes, uint32_t identity)
    : name_(std::move(name)), identity_(identity), vram_(vramBytes, 0) {
    configuration_.set(0x00, identity_);
    configuration_.set(0x08, kClass | revision());
    reset();
}

void Ct65550::attachClock(Machine& machine) {
    scheduler_ = &machine.scheduler();
    rate_ = double(machine.clock().masterRate());
}

void Ct65550::reset() {
    framesBefore_ = frames();
    configuration_.set(kCommandStatus, kStatusBits | kAddressStepping, kCommandWritable, kStatusByOnes);
    configuration_.set(kMemoryBase, 0, ~(kApertureBytes - 1));
    for (auto* file : {&sr_, &gr_, &cr_, &ar_, &xr_, &fr_, &mr_}) file->fill(0);
    srIndex_ = grIndex_ = crIndex_ = arIndex_ = xrIndex_ = frIndex_ = mrIndex_ = 0;
    misc_ = feature_ = 0;
    attributeData_ = false;
    xr_[0xD0] = 0x3F;  // every module on (DS 13-49)
    fr_[0x01] = 1;     // the crt (DS 15-2)
    fr_[0x05] = 1;
    blit_.fill(0);
    host_.clear();
    waiting_ = false;
    busyUntil_ = 0;
    writing_ = reading_ = 0;
    framePeriod_ = linePeriod_ = 0;
    shownStart_ = nextStart_ = 0;
    startMoves_ = 0;
}

// --- the bus ---

bool Ct65550::pciAccess(PciCycle& c) {
    if (c.space == PciCycle::Space::Configuration) {
        configuration_.access(c);
        return true;
    }
    const uint32_t command = configuration_.get(kCommandStatus);
    if (c.space == PciCycle::Space::Io) {
        // the vga's ports, where a resistor lets it decode them (XR70 bit 1)
        if (!(command & kIoEnable) || !(straps_[0] & 2) || c.address < 0x3C0 || c.address + c.size > 0x3E0) return false;
        if (!c.write) c.data = 0;
        for (unsigned i = 0; i < c.size; ++i) {
            if (c.write) writePort(c.address + i, uint8_t(c.data >> (8 * i)));
            else c.data |= uint32_t(readPort(c.address + i)) << (8 * i);
        }
        return true;
    }
    if (!(command & kMemoryEnable) || (c.address ^ configuration_.get(kMemoryBase)) & ~(kApertureBytes - 1)) return false;
    const bool big = c.address & kBigEndian;
    const uint32_t offset = c.address & (kBigEndian - 1);
    if (offset < (identity_ == k65554 ? k65554FrameBytes : kFrameBytes)) {
        memoryCycle(c, offset, big ? bigEndianLane() : 0);
        return true;
    }
    if (offset < kBlitRegisters) return false;
    if (offset - kPorts < kPortsEnd - kPorts) {
        if (!c.write) c.data = 0;
        for (unsigned i = 0; i < c.size; ++i) {
            const uint32_t a = offset - kBlitRegisters + i;
            const unsigned port = (a >> 1 & ~1u) | (a & 1);
            if (c.write) writePort(port, uint8_t(c.data >> (8 * i)));
            else c.data |= uint32_t(readPort(port)) << (8 * i);
        }
        return true;
    }
    if (offset < kBlitRegisters + 0x40 || offset - kBlitPort < kBlitPortBytes) {
        blitCycle(c, offset, big);
        return true;
    }
    if (!c.write) c.data = 0;
    return true;
}

// a megabyte's chips leave address bit 20 out, so it repeats
// the big-endian half swaps by XR0A, or by the pixel's size at its default
unsigned Ct65550::bigEndianLane() const {
    if (const unsigned mode = xr_[0x0A] >> 4 & 3) return swappedLane(mode);
    const unsigned bits = bitsPerPixel();
    return bits == 16 ? 1 : bits == 32 ? 3 : 0;
}

void Ct65550::memoryCycle(PciCycle& c, uint32_t offset, unsigned swap) {
    const size_t mask = vram_.size() - 1;
    if (c.write) {
        for (unsigned i = 0; i < c.size; ++i) vram_[((offset + i) ^ swap) & mask] = uint8_t(c.data >> (8 * i));
        return;
    }
    c.data = 0;
    for (unsigned i = 0; i < c.size; ++i) c.data |= uint32_t(vram_[((offset + i) ^ swap) & mask]) << (8 * i);
    c.steady = true;
}

void Ct65550::blitCycle(PciCycle& c, uint32_t offset, bool swapped) {
    const unsigned shift = 8 * (offset & 3);
    uint32_t lanes = (c.size >= 4 ? ~0u : (1u << (8 * c.size)) - 1) << shift;
    uint32_t data = c.data << shift;
    if (offset >= kBlitPort) {
        if (c.write) hostData(swapped ? swapLong(data) : data, 4);
        else c.data = 0;  // nothing is stored there (DS E-14)
        return;
    }
    const unsigned r = offset >> 2 & 15;
    if (!c.write) {
        uint32_t v = r < kBlitCount ? blit_[r] : 0;
        if (r == kControl) v = (v & ~kBusy) | (busy() ? kBusy : 0);
        c.data = (swapped ? swapLong(v) : v) >> shift;
        if (c.size < 4) c.data &= (1u << (8 * c.size)) - 1;
        c.steady = !busy();
        return;
    }
    if (r >= kBlitCount) return;
    if (swapped) data = swapLong(data), lanes = swapLong(lanes);
    static constexpr uint32_t kWritable[kBlitCount] = {0x1FFF1FFF, ~0u, ~0u, 0x0F3F3F3F, 0x007FF7FF, 0x007FFFF8,
                                                       0x007FFFFF, 0x007FFFFF, 0x1FFF1FFF, ~0u, ~0u};
    blit_[r] = ((blit_[r] & ~lanes) | (data & lanes)) & kWritable[r];
    // a height that is not zero starts it (DS E-22)
    if (r == kSize && (lanes >> 16) && (blit_[r] >> 16)) startBlit();
}

uint8_t Ct65550::readPort(unsigned port) {
    switch (port) {
        case 0x3C0: return arIndex_;
        case 0x3C1: return ar_[arIndex_ & 0x1F];
        case 0x3C2: return 0;
        case 0x3C4: return srIndex_;
        case 0x3C5: return sr_[srIndex_ & 7];
        case 0x3C6: return mask_;
        case 0x3C7: return lastRead_ ? 3 : 0;
        case 0x3C8: return dacAddress_;
        case 0x3C9: return readPalette();
        case 0x3CA: return feature_;
        case 0x3CC: return misc_;
        case 0x3CE: return grIndex_;
        case 0x3CF: return gr_[grIndex_ & 15];
        case 0x3D0: return frIndex_;
        case 0x3D1: return frIndex_ == 0 ? 1 : fr_[frIndex_];  // a flat panel module, no pop-up
        case 0x3D2: return mrIndex_;
        case 0x3D3: return mr_[mrIndex_];
        case 0x3D4: return crIndex_;
        case 0x3D5:
            // the update bit falls once the new start is shown (DS 10-35)
            if (crIndex_ == 0x40 && now() >= startMoves_) return cr_[0x40] & 0x7F;
            return cr_[crIndex_];
        case 0x3D6: return xrIndex_;
        case 0x3D7: return readData(port);
        case 0x3DA: attributeData_ = false; return status();
        default: return 0;
    }
}

uint8_t Ct65550::readData(unsigned) {
    switch (xrIndex_) {
        case 0x00: return 0x2C;
        case 0x01: return 0x10;
        case 0x02: return uint8_t(identity_ >> 16);
        case 0x03: return 0x00;
        case 0x04: return revision();
        case 0x05: return uint8_t(configuration_.get(kMemoryBase) >> 16 & 0x80);
        case 0x06: return uint8_t(configuration_.get(kMemoryBase) >> 24);
        case 0x08: return uint8_t(1 | (straps_[0] & 2));
        case 0x20: return uint8_t((xr_[0x20] & 0x32) | (busy() ? 1 : 0));
        case 0x63: {
            const uint8_t drives = xr_[0x62];
            return pins_ ? pins_(xr_[0x63] & drives, drives) : uint8_t((xr_[0x63] & drives) | uint8_t(~drives));
        }
        case 0x70: return straps_[0];
        case 0x71: return straps_[1];
        case 0xCF: return 0x06;  // both clocks from inside
        default: return xr_[xrIndex_];
    }
}

void Ct65550::writePort(unsigned port, uint8_t v) {
    switch (port) {
        case 0x3C0:
            if ((xr_[0x09] & 2) || !attributeData_) arIndex_ = v;
            else ar_[arIndex_ & 0x1F] = v;
            attributeData_ = !attributeData_;
            return;
        case 0x3C1:
            if (xr_[0x09] & 2) ar_[arIndex_ & 0x1F] = v;
            return;
        case 0x3C2:
            misc_ = v;
            startFrames();
            return;
        case 0x3C4: srIndex_ = v; return;
        case 0x3C5: sr_[srIndex_ & 7] = v; return;
        case 0x3C6: mask_ = v; return;
        case 0x3C7: dacAddress_ = v; reading_ = writing_ = 0; lastRead_ = true; fetchPalette(); return;
        case 0x3C8: dacAddress_ = v; reading_ = writing_ = 0; lastRead_ = false; return;
        case 0x3C9: writePalette(v); return;
        case 0x3CE: grIndex_ = v; return;
        case 0x3CF: gr_[grIndex_ & 15] = v; return;
        case 0x3D0: frIndex_ = v; return;
        case 0x3D1: {
            const uint8_t before = std::exchange(fr_[frIndex_], v);
            if (before != v && (frIndex_ < 4 || (frIndex_ >= 0x20 && frIndex_ < 0x38))) startFrames();
            return;
        }
        case 0x3D2: mrIndex_ = v; return;
        case 0x3D3: mr_[mrIndex_] = v; return;
        case 0x3D4: crIndex_ = v; return;
        case 0x3D5: {
            // the first eight are locked by CR11's top bit, but for the overflow's line compare
            if (crIndex_ < 8 && (cr_[0x11] & 0x80)) {
                if (crIndex_ == 7) cr_[7] = uint8_t((cr_[7] & ~0x10) | (v & 0x10));
                return;
            }
            const uint8_t before = std::exchange(cr_[crIndex_], v);
            if (crIndex_ == 0x0C || crIndex_ == 0x0D || crIndex_ == 0x40) {
                if (extended() && !(crIndex_ == 0x40 && (v & 0x80))) return;
                shownStart_ = startAddress();
                nextStart_ = cr_[0x0D] | cr_[0x0C] << 8 | (extended() ? (cr_[0x40] & 15u) << 16 : 0u);
                const double into = framePeriod_ > 0 ? std::fmod(double(now() - frameStart_), framePeriod_) : 0;
                startMoves_ = framePeriod_ > 0 ? now() + Tick(framePeriod_ - into) : 0;
                return;
            }
            if (before != v && (crIndex_ < 0x34)) startFrames();
            return;
        }
        case 0x3D6: xrIndex_ = v; return;
        case 0x3D7: writeExtension(v); return;
        case 0x3DA: feature_ = v; return;
        default: return;
    }
}

void Ct65550::writeExtension(uint8_t v) {
    const uint8_t before = xr_[xrIndex_];
    // the identity, straps and counters are read only
    if (xrIndex_ < 9 || xrIndex_ == 0x70 || xrIndex_ == 0x71 || xrIndex_ == 0xCF || xrIndex_ == 0xD2) return;
    xr_[xrIndex_] = v;
    if (xrIndex_ == 0x20 && (v & 2)) {
        host_.clear();
        waiting_ = false;
        busyUntil_ = 0;
    }
    // the clocks take their numbers at the divisor's write
    const bool clock = xrIndex_ == 0xC3 || xrIndex_ == 0xC7 || xrIndex_ == 0xCB || xrIndex_ == 0xCE;
    if (clock || (before != v && (xrIndex_ == 0x09 || xrIndex_ == 0xD0))) startFrames();
}

// --- the crtc ---

double Ct65550::pixelClockHz() const {
    if (!(xr_[0xD0] & 4)) return 0;
    const unsigned pick = panelDrives() ? fr_[0x03] >> 2 & 3 : misc_ >> 2 & 3;
    if (panelDrives() && (fr_[0x03] & 0x10)) {
        // the memory clock's, seven bits each and no high ones
        const unsigned m = (xr_[0xCC] & 0x7F) + 2u, n = (xr_[0xCD] & 0x7F) + 2u;
        return kReferenceHz / (xr_[0xCE] & 1 ? 1 : 4) * 4 * m / n / (1u << std::min(xr_[0xCE] >> 4 & 7, 5));
    }
    // M and N are two over what is written (DS A-2)
    const uint8_t* c = &xr_[0xC0 + 4 * std::min(pick, 2u)];
    const unsigned m = (c[0] | (c[2] & 3u) << 8) + 2, n = (c[1] | (c[2] >> 4 & 3u) << 8) + 2;
    double f = kReferenceHz / (c[3] & 1 ? 1 : 4) / (c[3] & 2 ? 5 : 1);
    f = f * (c[3] & 4 ? 16 : 4) * m / n;
    return f / (1u << std::min(c[3] >> 4 & 7, 5));
}

unsigned Ct65550::imageHeight() const {
    const unsigned high = extended() ? (cr_[0x31] & 15u) << 8 : (cr_[7] >> 1 & 1u) << 8 | (cr_[7] >> 6 & 1u) << 9;
    return (cr_[0x12] | high) + 1;
}
unsigned Ct65550::width() const { return panelDrives() ? ((fr_[0x20] | (fr_[0x25] & 15u) << 8) + 1) * 8 : imageWidth(); }
unsigned Ct65550::height() const { return panelDrives() ? (fr_[0x30] | (fr_[0x35] & 15u) << 8) + 1 : imageHeight(); }

void Ct65550::startFrames() {
    unsigned across, lines;
    if (panelDrives()) {
        across = (fr_[0x23] | (fr_[0x26] & 15u) << 8) + 5;
        lines = (fr_[0x33] | (fr_[0x36] & 15u) << 8) + 2;
    } else {
        across = cr_[0] + 5u;
        lines = (cr_[6] | (extended() ? (cr_[0x30] & 15u) << 8 : (cr_[7] & 1u) << 8 | (cr_[7] >> 5 & 1u) << 9)) + 2;
    }
    const double hz = fr_[0x01] & 3 ? pixelClockHz() : 0;
    const double each = hz > 1e6 && rate_ > 0 ? across * 8 / hz * rate_ : 0;
    if (each == linePeriod_ && each * lines == framePeriod_) return;
    framesBefore_ = frames();
    linePeriod_ = each;
    framePeriod_ = each * lines;
    frameStart_ = now();
}

unsigned long long Ct65550::frames() const {
    return framesBefore_ + (framePeriod_ > 0 ? static_cast<unsigned long long>(double(now() - frameStart_) / framePeriod_) : 0);
}
double Ct65550::line() const {
    return framePeriod_ > 0 ? std::fmod(double(now() - frameStart_), framePeriod_) / linePeriod_ : 0;
}
// low while idle for a positive pulse, high for a negative one; a stopped crtc holds the idle level
bool Ct65550::verticalSync() const {
    const bool negative = misc_ & 0x80;
    if (framePeriod_ <= 0) return negative;
    const unsigned high = extended() ? (cr_[0x32] & 15u) << 8 : (cr_[7] >> 2 & 1u) << 8 | (cr_[7] >> 7 & 1u) << 9;
    const unsigned first = cr_[0x10] | high, lines = (cr_[0x11] - first) & 15;
    const double at = line();
    return negative != (at >= first && at < first + lines);
}
uint32_t Ct65550::startAddress() const { return now() >= startMoves_ ? nextStart_ : shownStart_; }

// ST01: bit 0 in either blanking, bit 3 through the vertical one, bit 7 the sync (DS 5-7)
uint8_t Ct65550::status() const {
    if (framePeriod_ <= 0) return 0;
    const double at = line(), shown = height() / (interlaced() ? 2 : 1);
    const double across = panelDrives() ? (fr_[0x23] | (fr_[0x26] & 15u) << 8) + 5.0 : cr_[0] + 5.0;
    const bool vertical = at >= shown, horizontal = (at - std::floor(at)) * across * 8 >= width();
    return uint8_t((vertical || horizontal ? 1 : 0) | (vertical ? 0x88 : 0));
}

// --- the palette ---

// one address counts for reads and writes, past an entry once prefetched
void Ct65550::fetchPalette() {
    fetched_ = xr_[0x80] & kExtraPalette ? extraPalette_[dacAddress_ & 7] : palette_[dacAddress_];
    ++dacAddress_;
}

uint8_t Ct65550::readPalette() {
    const uint8_t v = uint8_t(fetched_ >> (16 - 8 * reading_));
    if (++reading_ == 3) {
        reading_ = 0;
        fetchPalette();
    }
    return xr_[0x80] & kEightBitDac ? v : uint8_t(v >> 2);
}

// an entry is stored whole, at its third byte
void Ct65550::writePalette(uint8_t v) {
    held_[writing_] = xr_[0x80] & kEightBitDac ? v : uint8_t(v << 2 | (v >> 4 & 3));
    if (++writing_ < 3) return;
    writing_ = 0;
    const uint32_t entry = uint32_t(held_[0]) << 16 | uint32_t(held_[1]) << 8 | held_[2];
    if (xr_[0x80] & kExtraPalette) extraPalette_[dacAddress_ & 7] = entry;
    else palette_[dacAddress_] = entry;
    ++dacAddress_;
}

// XR82 bit 3 sends true colour through the palette
uint32_t Ct65550::direct(uint32_t r, uint32_t g, uint32_t b) const {
    if (!(xr_[0x82] & 8)) return r << 16 | g << 8 | b;
    return (palette_[r] & 0xFF0000) | (palette_[g] & 0x00FF00) | (palette_[b] & 0x0000FF);
}

// --- the picture ---

unsigned Ct65550::bitsPerPixel() const {
    static constexpr uint8_t kBits[8] = {4, 0, 8, 0, 16, 16, 24, 32};
    const unsigned mode = xr_[0x81] & 15;
    if (mode) return mode < 8 ? kBits[mode] : 0;
    // the vga's: a long for each load of its shift registers, two nibbles a pixel in mode $13
    return ar_[0x10] & 0x40 ? 8 : 4 / charactersPerLoad();
}

// SR01's shift load and shift 4
unsigned Ct65550::charactersPerLoad() const { return sr_[0x01] & 0x10 ? 4 : sr_[0x01] & 4 ? 2 : 1; }

// the four shift registers, chained so that a longer load goes on into the next plane (DS GR05),
// then the attribute controller's 16 registers (DS AR00 to AR14)
uint8_t Ct65550::serialPixel(const uint8_t* load, unsigned t) const {
    const unsigned shift = gr_[0x05] >> 5 & 3;
    const auto plane = [&](unsigned p) -> unsigned { return p < 4 ? load[p] : 0; };
    unsigned v = 0;
    if (shift >= 2) {
        v = plane(t / 2) >> (t & 1 ? 0 : 4) & 15;
    } else if (shift == 1) {
        const unsigned down = 6 - 2 * (t & 3);
        v = (plane(t / 4) >> down & 3) | (plane(2 + t / 4) >> down & 3) << 2;
    } else {
        for (unsigned s = 0; s < 4; ++s) v |= (plane(s + t / 8) >> (7 - (t & 7)) & 1) << s;
    }
    const uint8_t colour = ar_[v & ar_[0x12] & 15] & 0x3F, select = ar_[0x14];
    if (ar_[0x10] & 0x80) return uint8_t((colour & 15) | (select & 15) << 4);
    return uint8_t(colour | (select & 0xC) << 4);
}

bool Ct65550::dark() const {
    if (sr_[0x01] & kScreenOff) return true;
    if (panelDrives()) return fr_[0x05] & kPanelOff;
    return !(xr_[0xD0] & 1);
}

void Ct65550::drawLine(const uint8_t* row, size_t left, unsigned w, uint32_t* out) const {
    const unsigned mode = xr_[0x81] & 15, bits = bitsPerPixel();
    const auto at = [&](size_t i) -> uint32_t { return i < left ? row[i] : 0; };
    if (mode == 0 && bits < 8) {
        const unsigned pixels = 8 * charactersPerLoad();
        uint8_t load[4] = {};
        for (unsigned x = 0; x < w; ++x) {
            const unsigned t = x % pixels;
            if (t == 0)
                for (unsigned i = 0; i < 4; ++i) load[i] = uint8_t(at(size_t(x) / pixels * 4 + i));
            out[x] = palette_[serialPixel(load, t) & mask_];
        }
        return;
    }
    for (unsigned x = 0; x < w; ++x) {
        if (bits == 8) {
            out[x] = palette_[at(x) & mask_];
        } else if (bits == 16) {
            const uint32_t v = at(2 * size_t(x)) | at(2 * size_t(x) + 1) << 8;
            const uint32_t r = mode == 4 ? v >> 7 & 0xF8 : v >> 8 & 0xF8, b = v << 3 & 0xF8;
            const uint32_t g = mode == 4 ? v >> 2 & 0xF8 : v >> 3 & 0xFC;
            // the palette's index has zeros below the pixel's bits: apple's driver loads gamma at every eighth entry
            const bool gamma = xr_[0x82] & 8;
            out[x] = gamma ? direct(r, g, b) : direct(r | r >> 5, g | g >> (mode == 4 ? 5 : 6), b | b >> 5);
        } else {
            const size_t i = size_t(x) * bits / 8;
            out[x] = direct(at(i + 2), at(i + 1), at(i));
        }
    }
}

bool Ct65550::picture(std::vector<uint32_t>& rgb, unsigned& w, unsigned& h, bool blank) const {
    w = width();
    h = height();
    if (framePeriod_ <= 0 || w > 1600 || h > 1200) return false;
    rgb.assign(size_t(w) * h, 0);
    const unsigned bits = bitsPerPixel(), iw = std::min(imageWidth(), 1600u), ih = std::min(imageHeight(), 1200u);
    if (blank || !bits) return true;
    std::vector<uint32_t> image(size_t(iw) * ih);
    const size_t start = size_t(startAddress()) * 4, step = rowBytes(), bytes = (size_t(iw) * bits + 7) / 8;
    std::vector<uint8_t> row(bytes);
    for (unsigned y = 0; y < ih; ++y) {
        const size_t from = (start + step * y) & (vram_.size() - 1);
        const uint8_t* p = vram_.data() + from;
        if (from + bytes > vram_.size()) {
            for (size_t i = 0; i < bytes; ++i) row[i] = vram_[(from + i) & (vram_.size() - 1)];
            p = row.data();
        }
        drawLine(p, bytes, iw, &image[size_t(y) * iw]);
    }
    drawCursor(2, image, iw, ih);
    if (xr_[0x80] & kCursorOn) drawCursor(1, image, iw, ih);
    if (!panelDrives() || (iw == w && ih == h)) {
        rgb = std::move(image);
        return true;
    }
    // --- a smaller picture on the panel: stretched, centred or in the corner (DS 15-30 to 15-33) ---
    const uint8_t across = fr_[0x40], down = fr_[0x48];
    const unsigned size = iw >= 1024 || iw == 512 ? 2 : iw >= 800 || iw == 400 ? 1 : 0;
    const bool wide = (across & 1) && (across & 0x20) && (fr_[0x41] >> size & 1) && iw < w;
    const bool tall = (down & 1) && (down & 4) && ih < h;
    const unsigned left = !wide && (across & 3) == 3 && iw < w ? (w - iw) / 2 : 0;
    const unsigned top = !tall && (down & 3) == 3 && ih < h ? (h - ih) / 2 : 0;
    for (unsigned y = 0; y < h; ++y) {
        const unsigned sy = tall ? unsigned(uint64_t(y) * ih / h) : y - top;
        if (sy >= ih) continue;
        for (unsigned x = 0; x < w; ++x) {
            const unsigned sx = wide ? unsigned(uint64_t(x) * iw / w) : x - left;
            if (sx < iw) rgb[size_t(y) * w + x] = image[size_t(sy) * iw + sx];
        }
    }
    return true;
}

// a cursor's data lies in the frame buffer; the leftmost pixel is a byte's top bit (DS app. D)
void Ct65550::drawCursor(unsigned number, std::vector<uint32_t>& rgb, unsigned w, unsigned h) const {
    const uint8_t* r = &xr_[number == 1 ? 0xA0 : 0xA8];
    const uint32_t* colours = &extraPalette_[number == 1 ? 4 : 0];
    const unsigned mode = r[0] & 7;
    if (mode == 0 || mode == 7) return;
    const auto place = [](uint8_t low, uint8_t high) {
        const int v = low | (high & 7) << 8;
        return high & 0x80 ? -v : v;
    };
    const int left = place(r[4], r[5]), top = place(r[6], r[7]);
    const unsigned across = mode == 1 ? 32 : mode < 4 ? 128 : 64;
    const unsigned down = r[0] & 8 ? (r[1] + 1u) * 4 : across;
    const size_t data = size_t(r[3] & 0x3F) << 16 | size_t(r[2] & 0xF0) << 8 | size_t(r[2] & 15) << 8;
    const auto bit = [&](size_t from, unsigned x) {
        return vram_[(data + from + x / 8) & (vram_.size() - 1)] >> (7 - x % 8) & 1u;
    };
    for (unsigned y = 0; y < down; ++y) {
        const int sy = top + int(y);
        if (sy < 0 || sy >= int(h)) continue;
        for (unsigned x = 0; x < across; ++x) {
            const int sx = left + int(x);
            if (sx < 0 || sx >= int(w)) continue;
            uint32_t& p = rgb[size_t(sy) * w + size_t(sx)];
            if (mode == 2 || mode == 3) {
                const unsigned v = bit(size_t(y) * 16, x);
                if (mode == 2) p = colours[2 + v];
                else if (v) p = colours[2];
                continue;
            }
            // two lines of each plane by turns at 32 pixels, a line of each at 64
            const size_t first = mode == 1 ? size_t(y / 2) * 16 + (y & 1) * 4 : size_t(y) * 16;
            const unsigned v = bit(first, x) << 1 | bit(first + 8, x);
            if (mode == 6) p = colours[v];
            else if (mode == 4) p = v == 2 ? p : colours[v];
            else if (v < 2) p = colours[v];
            else if (v == 3) p = ~p & 0xFFFFFF;
        }
    }
}

std::string Ct65550::describe() const {
    char text[400];
    std::snprintf(text, sizeof text,
                  "%s: %zu KB; %s %u x %u, picture %u x %u, %u bits, row %u, start $%X, clock %.3f MHz, %.2f Hz, "
                  "%llu frames; XR0A $%02X XR80 $%02X XR81 $%02X XRA0 $%02X FR01 $%02X FR05 $%02X SR01 $%02X, blitter %s",
                  name_.c_str(), vram_.size() >> 10, panelDrives() ? "panel" : "crt", width(), height(), imageWidth(),
                  imageHeight(), bitsPerPixel(), rowBytes(), unsigned(startAddress()) * 4, pixelClockHz() / 1e6,
                  frameRate(), frames(), xr_[0x0A], xr_[0x80], xr_[0x81], xr_[0xA0], fr_[1], fr_[5], sr_[1],
                  waiting_ ? "waiting for host data" : busy() ? "busy" : "idle");
    return text;
}

}  // namespace happymac
