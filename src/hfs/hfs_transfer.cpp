// hfs_transfer.cpp - applesingle, appledouble and macbinary
// references: AppleSingle/AppleDouble Formats v2 (1990); MacBinary II standard (1987)

#include "happymac/hfs/hfs_transfer.hpp"

#include <algorithm>
#include <cstring>

namespace happymac::hfs {

namespace {

constexpr uint32_t kAppleSingleMagic = 0x00051600;
constexpr uint32_t kAppleDoubleMagic = 0x00051607;
constexpr uint32_t kAppleSingleVersion2 = 0x00020000;
constexpr unsigned kAppleHeaderBytes = 26;     // magic, version, 16 filler, entry count
constexpr unsigned kAppleEntryBytes = 12;      // id, offset, length
enum : uint32_t { kEntryData = 1, kEntryResource = 2, kEntryRealName = 3, kEntryDates = 8,
                  kEntryFinderInfo = 9, kEntryMacFileInfo = 10 };
// macintosh file info: 32 bits, locked in bit 0, protected in bit 1 (figure 2-2)
constexpr uint32_t kMacFileLocked = 1u << 0;
constexpr unsigned kMacFileInfoBytes = 4;
// dates count from 2000; the macintosh from 1904
constexpr uint32_t kSeconds1904To2000 = 3029529600u;

constexpr size_t kMacBinaryHeader = 128;
constexpr uint8_t kMacBinaryIIVersion = 129;
enum : unsigned {
    kMbNameLength = 1, kMbName = 2, kMbType = 65, kMbFlagsHigh = 73, kMbLocation = 75,
    kMbFolder = 79, kMbProtected = 81, kMbDataLength = 83, kMbResourceLength = 87,
    kMbCreated = 91, kMbModified = 95, kMbCommentLength = 99, kMbFlagsLow = 101,
    kMbSignature = 102, kMbSecondaryLength = 120, kMbVersion = 122, kMbMinVersion = 123,
    kMbCrc = 124,
};
// finder flag bits a receiver clears: inited, changed, busy (8-10);
// on the desk, bFOwnAppl (0-1)
constexpr uint8_t kMbClearedHigh = 0x07, kMbClearedLow = 0x03;

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
size_t roundUp128(size_t n) { return (n + 127) / 128 * 128; }

std::vector<uint8_t> appleFile(const HostFile& f, bool single) {
    struct Item { uint32_t id; std::vector<uint8_t> bytes; };
    std::vector<Item> items;
    items.push_back({kEntryRealName, std::vector<uint8_t>(f.name.begin(), f.name.end())});
    std::vector<uint8_t> dates(16, 0);
    put32(&dates[0], f.created - kSeconds1904To2000);
    put32(&dates[4], f.modified - kSeconds1904To2000);
    put32(&dates[8], 0x80000000u);     // "unknown"
    put32(&dates[12], 0x80000000u);
    items.push_back({kEntryDates, dates});
    std::vector<uint8_t> info(f.finderInfo.begin(), f.finderInfo.end());
    info.insert(info.end(), f.extraFinderInfo.begin(), f.extraFinderInfo.end());
    items.push_back({kEntryFinderInfo, info});
    std::vector<uint8_t> fileInfo(kMacFileInfoBytes, 0);
    put32(&fileInfo[0], f.locked ? kMacFileLocked : 0u);
    items.push_back({kEntryMacFileInfo, fileInfo});
    items.push_back({kEntryResource, f.resource});
    if (single) items.push_back({kEntryData, f.data});
    std::vector<uint8_t> out(kAppleHeaderBytes + kAppleEntryBytes * items.size(), 0);
    put32(&out[0], single ? kAppleSingleMagic : kAppleDoubleMagic);
    put32(&out[4], kAppleSingleVersion2);
    put16(&out[24], uint16_t(items.size()));
    for (size_t i = 0; i < items.size(); ++i) {
        uint8_t* e = &out[kAppleHeaderBytes + kAppleEntryBytes * i];
        put32(e, items[i].id);
        put32(e + 4, uint32_t(out.size()));
        put32(e + 8, uint32_t(items[i].bytes.size()));
        out.insert(out.end(), items[i].bytes.begin(), items[i].bytes.end());
    }
    return out;
}

}  // namespace

std::optional<HostFile> parseAppleSingle(const std::vector<uint8_t>& b) {
    if (b.size() < kAppleHeaderBytes) return std::nullopt;
    const uint32_t magic = get32(b.data());
    if (magic != kAppleSingleMagic && magic != kAppleDoubleMagic) return std::nullopt;
    const unsigned count = get16(&b[24]);
    if (kAppleHeaderBytes + size_t(count) * kAppleEntryBytes > b.size()) return std::nullopt;
    HostFile f;
    f.hasData = magic == kAppleSingleMagic;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t* e = &b[kAppleHeaderBytes + kAppleEntryBytes * i];
        const uint32_t id = get32(e), offset = get32(e + 4), length = get32(e + 8);
        if (size_t(offset) + length > b.size()) return std::nullopt;
        const uint8_t* p = b.data() + offset;
        switch (id) {
            case kEntryData: f.data.assign(p, p + length); f.hasData = true; break;
            case kEntryResource: f.resource.assign(p, p + length); break;
            case kEntryRealName:
                f.name.assign(reinterpret_cast<const char*>(p), std::min<size_t>(length, 31));
                break;
            case kEntryDates:
                if (length >= 8) {
                    f.created = get32(p) + kSeconds1904To2000;
                    f.modified = get32(p + 4) + kSeconds1904To2000;
                }
                break;
            case kEntryFinderInfo:
                std::memcpy(f.finderInfo.data(), p, std::min<size_t>(length, 16));
                if (length >= 32) std::memcpy(f.extraFinderInfo.data(), p + 16, 16);
                break;
            case kEntryMacFileInfo:
                if (length >= kMacFileInfoBytes) f.locked = (get32(p) & kMacFileLocked) != 0u;
                break;
            default: break;
        }
    }
    return f;
}

uint16_t macBinaryCrc(const uint8_t* bytes, size_t length) {
    uint16_t crc = 0;
    for (size_t i = 0; i < length; ++i) {
        crc ^= uint16_t(bytes[i]) << 8;
        for (int k = 0; k < 8; ++k) crc = (crc & 0x8000) ? uint16_t(crc << 1 ^ 0x1021) : uint16_t(crc << 1);
    }
    return crc;
}

std::optional<HostFile> parseMacBinary(const std::vector<uint8_t>& b) {
    if (b.size() < kMacBinaryHeader) return std::nullopt;
    const uint8_t* h = b.data();
    // bytes 0, 74 and 82 must be zero
    if (h[0] != 0 || h[74] != 0 || h[82] != 0) return std::nullopt;
    if (h[kMbNameLength] < 1 || h[kMbNameLength] > 63) return std::nullopt;
    const bool crcGood = macBinaryCrc(h, kMbCrc) == get16(h + kMbCrc);
    const bool mbin3 = std::memcmp(h + kMbSignature, "mBIN", 4) == 0;
    // a newer minimum version than ii's is not ours to decode
    if (crcGood && h[kMbMinVersion] > kMacBinaryIIVersion) return std::nullopt;
    // macbinary i: no crc, bytes 101-125 zero, the lengths fitting exactly
    bool zeros = true;
    for (unsigned i = kMbFlagsLow; i <= kMbCrc + 1; ++i) zeros = zeros && h[i] == 0;
    const uint32_t dataLength = get32(h + kMbDataLength);
    const uint32_t resourceLength = get32(h + kMbResourceLength);
    const size_t secondary = crcGood ? roundUp128(get16(h + kMbSecondaryLength)) : 0;
    const size_t need = kMacBinaryHeader + secondary + roundUp128(dataLength) + resourceLength;
    if (!crcGood && !mbin3 && !(zeros && need <= b.size() && b.size() <= need + 127)) return std::nullopt;
    if (dataLength > 0x7FFFFF || resourceLength > 0x7FFFFF || need > b.size()) return std::nullopt;
    HostFile f;
    f.name.assign(reinterpret_cast<const char*>(h + kMbName), std::min<unsigned>(h[kMbNameLength], 31));
    std::memcpy(&f.finderInfo[0], h + kMbType, 8);                // type, creator
    f.finderInfo[8] = h[kMbFlagsHigh];
    f.finderInfo[9] = crcGood ? h[kMbFlagsLow] : 0;
    // a receiver clears desk, own-appl, inited, changed and busy, and the
    // location and folder stay zero (the standard)
    f.finderInfo[8] &= uint8_t(~kMbClearedHigh);
    f.finderInfo[9] &= uint8_t(~kMbClearedLow);
    f.created = get32(h + kMbCreated);
    f.modified = get32(h + kMbModified);
    const uint8_t* data = h + kMacBinaryHeader + secondary;
    f.data.assign(data, data + dataLength);
    const uint8_t* rsrc = data + roundUp128(dataLength);
    f.resource.assign(rsrc, rsrc + resourceLength);
    return f;
}

std::vector<uint8_t> makeAppleSingle(const HostFile& f) { return appleFile(f, true); }
std::vector<uint8_t> makeAppleDouble(const HostFile& f) { return appleFile(f, false); }

std::vector<uint8_t> makeMacBinary(const HostFile& f) {
    std::vector<uint8_t> out(kMacBinaryHeader, 0);
    uint8_t* h = out.data();
    const size_t n = std::min<size_t>(f.name.size(), 63);
    h[kMbNameLength] = uint8_t(n);
    std::memcpy(h + kMbName, f.name.data(), n);
    std::memcpy(h + kMbType, &f.finderInfo[0], 8);
    h[kMbFlagsHigh] = f.finderInfo[8];
    std::memcpy(h + kMbLocation, &f.finderInfo[10], 6);
    put32(h + kMbDataLength, uint32_t(f.data.size()));
    put32(h + kMbResourceLength, uint32_t(f.resource.size()));
    put32(h + kMbCreated, f.created);
    put32(h + kMbModified, f.modified);
    h[kMbFlagsLow] = f.finderInfo[9];
    h[kMbVersion] = kMacBinaryIIVersion;
    h[kMbMinVersion] = kMacBinaryIIVersion;
    put16(h + kMbCrc, macBinaryCrc(h, kMbCrc));
    out.insert(out.end(), f.data.begin(), f.data.end());
    out.resize(roundUp128(out.size()), 0);
    out.insert(out.end(), f.resource.begin(), f.resource.end());
    out.resize(roundUp128(out.size()), 0);
    return out;
}

}  // namespace happymac::hfs
