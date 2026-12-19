// wd90c26.cpp - the western digital wd90c26a vga lcd controller
// references: WD90C26A Low Power VGA LCD Controller (WD 7131192, July 1992)

#include "happymac/devices/video/wd90c26.hpp"

#include <algorithm>

namespace happymac {

namespace {

// --- the i/o map (table 13-1) ---
constexpr uint16_t kAttribute = 0x3C0, kAttributeRead = 0x3C1;
constexpr uint16_t kMiscWriteStatus0 = 0x3C2, kVideoSubsystemEnable = 0x3C3;
constexpr uint16_t kSeqIndex = 0x3C4, kSeqData = 0x3C5;
constexpr uint16_t kDacMask = 0x3C6, kDacReadIndex = 0x3C7, kDacWriteIndex = 0x3C8, kDacData = 0x3C9;
constexpr uint16_t kFeatureRead = 0x3CA, kMiscRead = 0x3CC;
constexpr uint16_t kGrIndex = 0x3CE, kGrData = 0x3CF;
constexpr uint16_t kCrtcIndexMono = 0x3B4, kCrtcDataMono = 0x3B5, kStatus1Mono = 0x3BA;
constexpr uint16_t kCrtcIndexColour = 0x3D4, kCrtcDataColour = 0x3D5, kStatus1Colour = 0x3DA;
// setup port 46E8h and its aliases (5.10.1)
constexpr bool isSetupPort(uint16_t p) {
    return p == 0x46E8 || p == 0x56E8 || p == 0x66E8 || p == 0x76E8;
}
// wake-up port 102h: low three bits (5.10.2)
constexpr bool isWakeupPort(uint16_t p) { return (p & 7u) == 2u; }

// --- registers by index ---
// graphics controller; paradise registers at 09h-15h
constexpr unsigned kGrSetReset = 0x00, kGrEnableSetReset = 0x01, kGrColourCompare = 0x02,
                   kGrDataRotate = 0x03, kGrReadMap = 0x04, kGrMode = 0x05, kGrMisc = 0x06,
                   kGrColourDontCare = 0x07, kGrBitMask = 0x08;
constexpr unsigned kPr0A = 0x09, kPr0B = 0x0A, kPr1 = 0x0B, kPr2 = 0x0C, kPr3 = 0x0D, kPr4 = 0x0E,
                   kPr5 = 0x0F, kPr57 = 0x10, kPr58 = 0x11, kPr59 = 0x12, kPr62 = 0x15;
// sequencer
constexpr unsigned kSeqClocking = 0x01, kSeqMapMask = 0x02, kSeqMemoryMode = 0x04,
                   kPr20 = 0x06, kPr21 = 0x07, kPr34a = 0x14;
// crt controller
constexpr unsigned kCrHTotal = 0x00, kCrHDisplayEnd = 0x01, kCrVTotal = 0x06, kCrOverflow = 0x07,
                   kCrMaxScanLine = 0x09, kCrStartHigh = 0x0C, kCrStartLow = 0x0D,
                   kCrVRetraceStart = 0x10, kCrVRetraceEnd = 0x11, kCrVDisplayEnd = 0x12,
                   kCrOffset = 0x13, kCrUnderline = 0x14, kCrMode = 0x17, kCrLineCompare = 0x18;
constexpr unsigned kPr10 = 0x29, kPr11 = 0x2A, kPr15 = 0x2E, kPr16 = 0x2F, kPr17 = 0x30,
                   kPr18 = 0x31, kPr1A = 0x33, kPr1B = 0x34, kPr30 = 0x35, kPr41 = 0x37,
                   kPr33 = 0x38, kPr35 = 0x3A, kPr36 = 0x3B, kPr39 = 0x3E, kPr44 = 0x3F;
// attribute controller
constexpr unsigned kAttrMode = 0x10;

// an unlock value is xxxxx101 (5.1.8)
constexpr bool unlocks(uint8_t v) { return (v & 7u) == 5u; }

}  // namespace

Wd90c26::Wd90c26(Machine& machine, uint16_t cnf, Hertz vclk0, Hertz vclk1)
    : machine_(machine), cnfPins_(cnf), vclk0_(vclk0), vclk1_(vclk1),
      vram_(kVideoRamBytes, 0) {
    resetRegisters();
}

void Wd90c26::setReset(bool asserted) {
    if (asserted == reset_) return;
    reset_ = asserted;
    rendered_ = false;
    if (asserted) {
        resetRegisters();
        return;
    }
    // configuration pulls latch as reset ends (6.4.1.2)
    cnf_ = cnfPins_;
    resetRegisters();
    epoch_ = machine_.scheduler().now();
}

// reset clears the PRs except noted bits; asleep after
void Wd90c26::resetRegisters() {
    seq_.fill(0);
    crtc_.fill(0);
    gr_.fill(0);
    attr_.fill(0);
    misc_ = featureControl_ = 0;
    seqIndex_ = crtcIndex_ = grIndex_ = attrIndex_ = 0;
    attrFlipFlop_ = false;
    awake_ = setupMode_ = ioEnabled_ = false;
    dacMask_ = 0xFF;
    dacWriteIndex_ = dacReadIndex_ = dacComponent_ = 0;
    dacReading_ = false;
    latch_.fill(0);
    gr_[kPr1] = uint8_t(cnf_ & 0x03u);
    crtc_[kPr11] = uint8_t((cnf_ >> 8) & 0xF0u);
    gr_[kPr57] = 0x01;
    // PR59 bit 7 reflects CNF(10)
    gr_[kPr59] = uint8_t((cnf_ & (1u << 10)) ? 0x80u : 0u);
}

// --- i/o ---

uint8_t Wd90c26::readPort(uint16_t port) {
    if (reset_) return 0xFF;
    if (setupMode_) return isWakeupPort(port) ? uint8_t(awake_ ? 1u : 0u) : 0xFF;
    if (!responding()) return 0xFF;
    const bool colour = colourEmulation();
    switch (port) {
        case kAttribute: return uint8_t(attrIndex_);
        case kAttributeRead: return attr_[attrIndex_ & 0x1Fu];
        case kMiscWriteStatus0: return 0x00;  // input status 0: no interrupt pending
        case kSeqIndex: {
            // locked sequencer index reads three bits
            const bool extended = (seq_[kPr20] & 0x48u) == 0x48u;
            return uint8_t(seqIndex_ & (extended ? 0x3Fu : 0x07u));
        }
        case kSeqData: return readSequencer(seqIndex_);
        case kDacMask: return dacMask_;
        // dac state: 00h read, 03h write
        case kDacReadIndex: return dacReading_ ? 0x00 : 0x03;
        case kDacWriteIndex: return dacWriteIndex_;
        case kDacData: {
            const uint8_t v = dac_[dacReadIndex_][dacComponent_];
            if (++dacComponent_ == 3) { dacComponent_ = 0; ++dacReadIndex_; }
            return v;
        }
        case kFeatureRead: return featureControl_;
        case kMiscRead: return misc_;
        case kGrIndex: return grIndex_;
        case kGrData: return readGraphics(grIndex_);
        default: break;
    }
    if (port == (colour ? kCrtcIndexColour : kCrtcIndexMono)) return crtcIndex_;
    if (port == (colour ? kCrtcDataColour : kCrtcDataMono)) return readCrtc(crtcIndex_);
    if (port == (colour ? kStatus1Colour : kStatus1Mono)) return inputStatus1();
    return 0xFF;
}

void Wd90c26::writePort(uint16_t port, uint8_t value) {
    if (reset_) return;
    // setup mode, isa bus only (5.10.1)
    if (isSetupPort(port) && (cnf_ & (1u << 2))) {
        setupMode_ = (value & 0x10u) != 0;
        ioEnabled_ = (value & 0x08u) != 0;
        return;
    }
    if (setupMode_) {
        // wake-up bit 0 (5.10.2)
        if (isWakeupPort(port)) awake_ = (value & 1u) != 0;
        return;
    }
    if (!responding()) return;
    // PR16 bit 0 locks the ramdac writes
    if (port >= kDacMask && port <= kDacData && (crtc_[kPr16] & 0x01u)) return;
    const bool colour = colourEmulation();
    switch (port) {
        case kAttribute:
            // attribute index/data flip-flop
            if (!attrFlipFlop_) attrIndex_ = uint8_t(value & 0x3Fu);
            else attr_[attrIndex_ & 0x1Fu] = value;
            attrFlipFlop_ = !attrFlipFlop_;
            return;
        case kMiscWriteStatus0: {
            // PR11 bit 2 locks the clock select
            uint8_t v = value;
            if (crtc_[kPr11] & 0x04u) v = uint8_t((v & ~0x0Cu) | (misc_ & 0x0Cu));
            misc_ = v;
            return;
        }
        case kVideoSubsystemEnable: return;  // microchannel only (5.10.3)
        case kSeqIndex: seqIndex_ = value; return;
        case kSeqData: writeSequencer(seqIndex_, value); return;
        case kDacMask: dacMask_ = value; return;
        case kDacReadIndex:
            dacReadIndex_ = value; dacComponent_ = 0; dacReading_ = true; return;
        case kDacWriteIndex:
            dacWriteIndex_ = value; dacComponent_ = 0; dacReading_ = false; return;
        case kDacData:
            // three accesses, six bits each (5.7.4)
            dac_[dacWriteIndex_][dacComponent_] = uint8_t(value & 0x3Fu);
            if (++dacComponent_ == 3) { dacComponent_ = 0; ++dacWriteIndex_; }
            return;
        case kGrIndex: grIndex_ = value; return;
        case kGrData: writeGraphics(grIndex_, value); return;
        default: break;
    }
    if (port == (colour ? kCrtcIndexColour : kCrtcIndexMono)) { crtcIndex_ = value; return; }
    if (port == (colour ? kCrtcDataColour : kCrtcDataMono)) { writeCrtc(crtcIndex_, value); return; }
    if (port == (colour ? kStatus1Colour : kStatus1Mono)) { featureControl_ = value; return; }
}

// --- register groups and their locks ---

uint8_t Wd90c26::readSequencer(unsigned index) const {
    index &= 0x1Fu;  // "20-FF - repeats of previous decodes"
    if (index == kPr20) return 0xFF;  // "write only" (5.9.19)
    // PR20 48h unlocks the sequencer extensions
    if (index >= kPr21 && (seq_[kPr20] & 0x48u) != 0x48u) return 0xFF;
    return seq_[index];
}

void Wd90c26::writeSequencer(unsigned index, uint8_t value) {
    index &= 0x1Fu;
    if (index >= kPr21 && index != kPr20 && (seq_[kPr20] & 0x48u) != 0x48u) return;
    // PR11 locks sequencer clocking and memory bits
    if (index == kSeqClocking) {
        uint8_t keep = 0;
        if (crtc_[kPr11] & 0x02u) keep |= 0x3Cu;
        if (crtc_[kPr11] & 0x01u) keep |= 0x01u;
        value = uint8_t((value & ~keep) | (seq_[index] & keep));
    }
    if (index == 0x03 && (crtc_[kPr11] & 0x02u)) return;
    seq_[index] = value;
}

uint8_t Wd90c26::readGraphics(unsigned index) const {
    index &= 0x1Fu;
    // PR0-PR5 readable only with PR4 bit 1 clear
    if (index >= kPr0A && index <= kPr5 && (gr_[kPr4] & 0x02u)) return 0xFF;
    if (index == kPr5) {
        // PR status bits 7:3 reflect the cnf pulls
        uint8_t status = uint8_t((cnf_ & 0xF0u));
        if (!(cnf_ & (1u << 8))) status |= 0x08u;
        return uint8_t(status | (gr_[kPr5] & 0x07u));
    }
    return gr_[index];
}

void Wd90c26::writeGraphics(unsigned index, uint8_t value) {
    index &= 0x1Fu;
    if (index == kPr5) { gr_[kPr5] = uint8_t(value & 0x07u); return; }
    // PR0-PR4 and PR57-PR61 unlock through PR5
    const bool paradise = (index >= kPr0A && index <= kPr4) || (index >= kPr57 && index <= kPr62);
    if (paradise && !unlocks(gr_[kPr5])) return;
    if (index == kPr1) value = uint8_t((value & ~0x02u) | (gr_[kPr1] & 0x02u));  // bit 1 read-only
    if (index == kPr59) value = uint8_t((value & 0x7Fu) | (gr_[kPr59] & 0x80u));  // bit 7 read-only
    // PR11 bit 1 locks GR05 bits 6:5
    if (index == kGrMode && (crtc_[kPr11] & 0x02u))
        value = uint8_t((value & ~0x60u) | (gr_[kGrMode] & 0x60u));
    gr_[index] = value;
}

uint8_t Wd90c26::readCrtc(unsigned index) const {
    index &= 0x3Fu;  // "40-FF - repeats of previous index decodes"
    // PR10-PR17 read only if PR10 is 1XXX0XXX
    if (index >= kPr10 && index <= kPr17) {
        const uint8_t pr10 = crtc_[kPr10];
        if (!((pr10 & 0x80u) && !(pr10 & 0x08u))) return 0xFF;
    }
    // PR1B guards the panel registers
    if (index == kPr1B) return 0xFF;
    const bool panel = (index >= kPr18 && index <= kPr1A) || index == kPr36 || index == 0x3C ||
                       index == kPr39 || index == kPr41 || index == kPr44;
    if (panel && (crtc_[kPr1B] & 0xE0u) != 0xA0u) return 0xFF;
    // PR30 30h unlocks the mapping ram
    if ((index == kPr33 || index == 0x39 || index == kPr35) && crtc_[kPr30] != 0x30u) return 0xFF;
    return crtc_[index];
}

void Wd90c26::writeCrtc(unsigned index, uint8_t value) {
    index &= 0x3Fu;
    if (index == kPr10) { crtc_[kPr10] = value; return; }
    // PR11-PR17 load only if PR10 is XXXXX101
    if (index >= kPr11 && index <= kPr17 && !unlocks(crtc_[kPr10])) return;
    const bool panel = (index >= kPr18 && index <= kPr1A) || index == kPr36 || index == 0x3C ||
                       index == kPr39 || index == kPr41 || index == kPr44;
    if (panel && (crtc_[kPr1B] & 0xE0u) != 0xA0u) return;
    if ((index == kPr33 || index == 0x39 || index == kPr35) && crtc_[kPr30] != 0x30u) return;
    // CR11 bit 7 and PR3 protect CR0-CR7 groups
    const uint8_t pr3 = gr_[kPr3];
    const bool cr11Lock = (crtc_[kCrVRetraceEnd] & 0x80u) != 0;
    if (index <= 0x05 && (cr11Lock || (pr3 & 0x20u))) return;
    if (index == kCrVTotal && (cr11Lock || (pr3 & 0x01u))) return;
    if (index == kCrOverflow) {
        uint8_t keep = 0;
        if (cr11Lock && !(pr3 & 0x02u)) keep |= 0x42u;  // group 1
        if (cr11Lock || (pr3 & 0x01u)) keep |= 0xADu;  // group 2
        value = uint8_t((value & ~keep) | (crtc_[index] & keep));
    }
    if ((index == kCrVRetraceStart || index == 0x15 || index == 0x16) && (pr3 & 0x01u)) return;
    if (index == kCrVRetraceEnd && (pr3 & 0x01u))
        value = uint8_t((value & 0xF0u) | (crtc_[index] & 0x0Fu));
    if (index == kCrMode && (pr3 & 0x20u))
        value = uint8_t((value & ~0x04u) | (crtc_[index] & 0x04u));
    crtc_[index] = value;
}

// --- memory ---

// PR1 bits 7:6 memory organisation; PR16 bit 1 forces ibm
unsigned Wd90c26::organisation() const {
    if (crtc_[kPr16] & 0x02u) return 0;
    const unsigned code = gr_[kPr1] >> 6;
    return code == 3 ? 0u : code;
}

// double word, word or byte addressing
unsigned Wd90c26::addressing() const {
    if (crtc_[kCrUnderline] & 0x40u) return 4;
    return (crtc_[kCrMode] & 0x40u) ? 1u : 2u;
}

namespace {
uint32_t bit(uint32_t v, unsigned n) { return (v >> n) & 1u; }
}

// system address to plane address (tables 5-15 to 5-17)
uint32_t Wd90c26::memoryAddress(uint32_t sa) const {
    const unsigned org = organisation(), mode = addressing();
    uint32_t ma = 0;
    if (mode == 1) {
        ma = sa & 0xFFFFu;
        if (org == 2) ma |= bit(sa, 16) << 16;
    } else if (mode == 2) {
        ma = sa & 0xFFFEu;
        // standard: SA16 or misc bit 5
        ma |= org == 0 ? ((misc_ & 0x20u) ? 1u : 0u) | bit(sa, 16) : bit(sa, 16);
        if (org == 2) ma |= bit(sa, 17) << 16;
    } else {
        ma = sa & 0xFFFCu;
        if (org == 0) ma |= bit(sa, 15) << 1 | bit(sa, 14);
        else ma |= bit(sa, 17) << 1 | bit(sa, 16);
        if (org == 2) ma |= bit(sa, 18) << 16;
    }
    return ma;
}

// crt character address to plane address
uint32_t Wd90c26::displayAddress(uint32_t ca) const {
    const unsigned org = organisation(), mode = addressing();
    uint32_t ma = 0;
    if (mode == 1) {
        ma = ca & 0xFFFFu;
    } else if (mode == 2) {
        ma = (ca & 0x7FFFu) << 1;
        // CR17 bit 5 picks A13 or A15
        ma |= (crtc_[kCrMode] & 0x20u) ? bit(ca, 15) : bit(ca, 13);
    } else {
        ma = (ca & 0x3FFFu) << 2;
        if (org == 0) ma |= bit(ca, 13) << 1 | bit(ca, 12);
        else ma |= bit(ca, 15) << 1 | bit(ca, 14);
    }
    if (org == 2) ma |= bit(ca, 16) << 16;
    return ma;
}

// host address decode: GR06 window or PR1 linear ranges
bool Wd90c26::decode(uint32_t host, uint32_t& sa) const {
    if (!(misc_ & 0x02u)) return false;
    const uint32_t page = (host >> 20) & 0xFu;
    const uint32_t within = host & 0xFFFFFu;
    if (page != (seq_[kPr34a] & 0x0Fu) || (host >> 24) != 0) return false;
    const unsigned map = (gr_[kPr1] >> 4) & 3u;
    if (map == 2) {
        if (within >= kVideoRamBytes) return false;
        sa = within;
        return true;
    }
    if (map == 1 && within < kVideoRamBytes / 2) { sa = within; return true; }
    static constexpr uint32_t kBase[4] = {0xA0000, 0xA0000, 0xB0000, 0xB8000};
    static constexpr uint32_t kSize[4] = {0x20000, 0x10000, 0x08000, 0x08000};
    const unsigned window = (gr_[kGrMisc] >> 2) & 3u;
    if (within < kBase[window] || within >= kBase[window] + kSize[window]) return false;
    uint32_t offset = within - kBase[window];
    if (map == 1) { sa = kVideoRamBytes / 2 + offset; return true; }
    offset += uint32_t(gr_[kPr0A] & 0x7Fu) << 12;
    sa = offset & 0xFFFFFu;
    return true;
}

bool Wd90c26::readMemory(uint32_t host, uint8_t& value) {
    if (!responding()) return false;
    uint32_t sa = 0;
    if (!decode(host, sa)) return false;
    const uint32_t ma = memoryAddress(sa) % kPlaneBytes;
    for (unsigned p = 0; p < 4; ++p) latch_[p] = vram_[p * kPlaneBytes + ma];
    const uint8_t memoryMode = seq_[kSeqMemoryMode];
    // read mode 0 a map, 1 the colour compare
    if (gr_[kGrMode] & 0x08u) {
        uint8_t result = 0xFF;
        for (unsigned p = 0; p < 4; ++p) {
            if (!(gr_[kGrColourDontCare] & (1u << p))) continue;
            const uint8_t want = (gr_[kGrColourCompare] & (1u << p)) ? 0xFF : 0x00;
            result = uint8_t(result & ~(latch_[p] ^ want));
        }
        value = result;
        return true;
    }
    unsigned plane = gr_[kGrReadMap] & 3u;
    if (memoryMode & 0x08u) plane = sa & 3u;
    else if (!(memoryMode & 0x04u)) plane = (plane & 2u) | (sa & 1u);  // odd/even
    value = latch_[plane];
    return true;
}

bool Wd90c26::writeMemory(uint32_t host, uint8_t value) {
    if (!responding()) return false;
    uint32_t sa = 0;
    if (!decode(host, sa)) return false;
    const uint32_t ma = memoryAddress(sa) % kPlaneBytes;
    const uint8_t memoryMode = seq_[kSeqMemoryMode];
    // map mask, narrowed by chain 4 or odd/even
    unsigned maps = seq_[kSeqMapMask] & 0x0Fu;
    if (memoryMode & 0x08u) maps &= 1u << (sa & 3u);
    else if (!(memoryMode & 0x04u)) maps &= (sa & 1u) ? 0x0Au : 0x05u;

    const unsigned writeMode = gr_[kGrMode] & 3u;
    const unsigned rotate = gr_[kGrDataRotate] & 7u;
    const unsigned function = (gr_[kGrDataRotate] >> 3) & 3u;
    const uint8_t rotated = uint8_t((value >> rotate) | (value << (8u - rotate)));
    uint8_t mask = gr_[kGrBitMask];
    if (writeMode == 3) mask = uint8_t(mask & rotated);
    for (unsigned p = 0; p < 4; ++p) {
        if (!(maps & (1u << p))) continue;
        uint8_t data = 0;
        const uint8_t setReset = (gr_[kGrSetReset] & (1u << p)) ? 0xFF : 0x00;
        switch (writeMode) {
            case 0: data = (gr_[kGrEnableSetReset] & (1u << p)) ? setReset : rotated; break;
            case 1: vram_[p * kPlaneBytes + ma] = latch_[p]; continue;
            case 2: data = (value & (1u << p)) ? 0xFF : 0x00; break;
            default: data = setReset; break;
        }
        // GR03 function, then the bit mask
        switch (function) {
            case 1: data &= latch_[p]; break;
            case 2: data |= latch_[p]; break;
            case 3: data ^= latch_[p]; break;
            default: break;
        }
        vram_[p * kPlaneBytes + ma] = uint8_t((data & mask) | (latch_[p] & ~mask));
    }
    return true;
}

// --- timing ---

// dot clock from misc bits 3:2, halved by clocking bit 3
Hertz Wd90c26::dotClock() const {
    if (crtc_[kPr15] & 0x10u) return 0;
    const unsigned select = (misc_ >> 2) & 3u;
    Hertz clock = select == 0 ? vclk0_ : select == 1 ? vclk1_ : 0;
    if (seq_[kSeqClocking] & 0x08u) clock /= 2;
    return clock;
}

// 8 or 9 dot characters; total plus five
uint64_t Wd90c26::dotsPerLine() const {
    const unsigned dots = (seq_[kSeqClocking] & 0x01u) ? 8u : 9u;
    return uint64_t(crtc_[kCrHTotal] + 5u) * dots;
}

unsigned Wd90c26::horizontalDisplayEnd() const {
    const unsigned dots = (seq_[kSeqClocking] & 0x01u) ? 8u : 9u;
    return (crtc_[kCrHDisplayEnd] + 1u) * dots;
}

// 10-bit vertical values; no bit 10 (CR3E is PR39)
unsigned Wd90c26::linesPerFrame() const {
    const uint8_t ov = crtc_[kCrOverflow];
    const unsigned total = crtc_[kCrVTotal] | (bit(ov, 0) << 8) | (bit(ov, 5) << 9);
    return (total + 2u) * ((crtc_[kCrMode] & 0x04u) ? 2u : 1u);
}

unsigned Wd90c26::verticalDisplayEnd() const {
    const uint8_t ov = crtc_[kCrOverflow];
    return (crtc_[kCrVDisplayEnd] | (bit(ov, 1) << 8) | (bit(ov, 6) << 9)) + 1u;
}

unsigned Wd90c26::verticalRetraceStart() const {
    const uint8_t ov = crtc_[kCrOverflow];
    return crtc_[kCrVRetraceStart] | (bit(ov, 2) << 8) | (bit(ov, 7) << 9);
}

Tick Wd90c26::framePeriod() const {
    const Hertz clock = dotClock();
    if (clock == 0) return 0;
    const double dots = double(dotsPerLine()) * double(linesPerFrame());
    return Tick(dots * double(machine_.clock().masterRate()) / double(clock));
}

unsigned long long Wd90c26::frameCount() const {
    const Tick period = framePeriod();
    if (reset_ || period == 0) return 0;
    return (machine_.scheduler().now() - epoch_) / period;
}

// input status 1 from the beam's place; resets the flip-flop
uint8_t Wd90c26::inputStatus1() {
    attrFlipFlop_ = false;
    const Hertz clock = dotClock();
    const uint64_t perLine = dotsPerLine();
    const unsigned lines = linesPerFrame();
    if (clock == 0 || perLine == 0 || lines == 0) return 0x01;
    const double elapsed = double(machine_.scheduler().now() - epoch_) /
                           double(machine_.clock().masterRate());
    const uint64_t dots = uint64_t(elapsed * double(clock));
    const uint64_t line = (dots / perLine) % lines;
    const uint64_t column = dots % perLine;
    uint8_t v = 0;
    const bool active = line < verticalDisplayEnd() && column < horizontalDisplayEnd();
    if (!active) v |= 0x01u;
    if (crtc_[kCrMode] & 0x80u) {
        const unsigned start = verticalRetraceStart();
        unsigned length = ((crtc_[kCrVRetraceEnd] & 0x0Fu) - (start & 0x0Fu)) & 0x0Fu;
        if (length == 0) length = 16;
        if (line >= start && line < start + length) v |= 0x08u;
    }
    return v;
}

// --- scan-out ---

// 256-colour packed mode through the ramdac
void Wd90c26::render() const {
    // the picture is made once a frame, on request
    const unsigned long long frame = frameCount();
    if (rendered_ && renderedFrame_ == frame && renderedEpoch_ == epoch_) return;
    rendered_ = true;
    renderedFrame_ = frame;
    renderedEpoch_ = epoch_;
    frameWidth_ = frameHeight_ = 0;
    if (reset_ || !awake_) return;
    const bool packed = (gr_[kGrMode] & 0x40u) && (attr_[kAttrMode] & 0x40u);
    if (!packed) return;
    const unsigned dotsPerPixel = (gr_[kPr4] & 0x01u) ? 1u : 2u;
    const unsigned width = horizontalDisplayEnd() / dotsPerPixel;
    const unsigned height = verticalDisplayEnd();
    if (width == 0 || height == 0 || width > 2048 || height > 2048) return;
    frame_.assign(size_t(width) * height, 0xFF000000u);
    frameWidth_ = width;
    frameHeight_ = height;
    if (seq_[kSeqClocking] & 0x20u) return;
    uint32_t palette[256];
    for (unsigned i = 0; i < 256; ++i) {
        auto c = [](uint8_t v) { return uint32_t((v << 2) | (v >> 4)); };
        palette[i] = 0xFF000000u | c(dac_[i][0]) << 16 | c(dac_[i][1]) << 8 | c(dac_[i][2]);
    }
    const uint32_t start = uint32_t(crtc_[kCrStartHigh]) << 8 | crtc_[kCrStartLow] |
                           uint32_t(bit(gr_[kPr3], 3)) << 16 | uint32_t(bit(gr_[kPr3], 4)) << 17;
    const unsigned rowLines = (crtc_[kCrMaxScanLine] & 0x1Fu) + 1u;
    const unsigned doubled = (crtc_[kCrMaxScanLine] & 0x80u) ? 2u : 1u;
    const uint32_t pitch = 2u * crtc_[kCrOffset];
    const uint8_t ov = crtc_[kCrOverflow];
    const unsigned lineCompare = crtc_[kCrLineCompare] | (bit(ov, 4) << 8) |
                                 (bit(crtc_[kCrMaxScanLine], 6) << 9);
    uint32_t base = start;
    unsigned lineOfRow = 0;
    for (unsigned y = 0; y < height; ++y) {
        // line compare restarts at address 0
        if (y == lineCompare) { base = 0; lineOfRow = 0; }
        uint32_t* out = &frame_[size_t(y) * width];
        for (unsigned x = 0; x < width; ++x) {
            const uint32_t ma = displayAddress(base + x / 4u) % kPlaneBytes;
            const uint8_t pixel = vram_[(x & 3u) * kPlaneBytes + ma];
            out[x] = palette[pixel & dacMask_];
        }
        if (++lineOfRow == rowLines * doubled) { lineOfRow = 0; base += pitch; }
    }
}

}  // namespace happymac
