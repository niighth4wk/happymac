// macbinary.hpp - disk images inside a macbinary wrapper
// references: none (a host file format); the MacBinary I, II and III standards

// a 128-byte header, an optional secondary header, the data fork and the
// resource fork, each padded to 128 bytes; a disk image is the data fork

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace happymac::macbinary {

inline constexpr size_t kHeaderSize = 128;

// --- the header's fields ---

inline constexpr size_t kNameLength = 1;        // 1-63
inline constexpr size_t kZeroA = 0;             // old version number, zero
inline constexpr size_t kZeroB = 74;            // zero fill
inline constexpr size_t kZeroC = 82;            // zero fill
inline constexpr size_t kDataLength = 83;       // long
inline constexpr size_t kResourceLength = 87;   // long
inline constexpr size_t kSignature = 102;       // "mBIN" (III)
inline constexpr size_t kSecondaryLength = 120; // word (II)
inline constexpr size_t kCrc = 124;             // word: crc of bytes 0-123 (II)
inline constexpr size_t kCrcSpan = 124;

inline uint32_t readLong(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

inline size_t padded(size_t n) { return (n + kHeaderSize - 1) / kHeaderSize * kHeaderSize; }

// crc-16, polynomial $1021, starting at zero (the xmodem crc the standard names)
inline uint16_t crc(const uint8_t* p, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint16_t(p[i]) << 8;
        for (int b = 0; b < 8; ++b) c = (c & 0x8000) ? uint16_t((c << 1) ^ 0x1021) : uint16_t(c << 1);
    }
    return c;
}

// --- finding the data fork ---

struct Layout {
    size_t dataOffset = 0, dataLength = 0;
    bool hasCrc = false;  // II or III: the crc is written again on a change
};

// the data fork's place, if the file is a macbinary file with one
inline std::optional<Layout> layout(const std::vector<uint8_t>& f) {
    if (f.size() < kHeaderSize * 2) return std::nullopt;
    const uint8_t* h = f.data();
    if (h[kZeroA] != 0 || h[kZeroB] != 0 || h[kZeroC] != 0) return std::nullopt;
    if (h[kNameLength] < 1 || h[kNameLength] > 63) return std::nullopt;
    const bool crcHolds = crc(h, kCrcSpan) == ((uint16_t(h[kCrc]) << 8) | h[kCrc + 1]);
    const bool three = h[kSignature] == 'm' && h[kSignature + 1] == 'B' && h[kSignature + 2] == 'I' &&
                       h[kSignature + 3] == 'N';
    if (!crcHolds && !three) {
        // macbinary i: bytes 99-125 are all zero
        for (size_t i = 99; i <= 125; ++i)
            if (h[i] != 0) return std::nullopt;
    }
    const size_t secondary = (crcHolds || three) ? ((size_t(h[kSecondaryLength]) << 8) | h[kSecondaryLength + 1]) : 0;
    const size_t data = readLong(h + kDataLength);
    const size_t resource = readLong(h + kResourceLength);
    const size_t at = kHeaderSize + padded(secondary);
    if (data == 0) return std::nullopt;
    // the forks must account for the file, the last one's padding optional
    const size_t least = at + (resource ? padded(data) + resource : data);
    const size_t most = at + padded(data) + padded(resource);
    if (f.size() < least || f.size() > most) return std::nullopt;
    return Layout{at, data, crcHolds || three};
}

// what surrounds the data fork, kept to write it back
struct Wrapper {
    std::vector<uint8_t> head;  // the header and secondary header
    std::vector<uint8_t> tail;  // the resource fork, as it was
    bool hasCrc = false;
};

// the file replaced by its data fork, and its wrapper; nothing if it is not macbinary
inline std::optional<Wrapper> unwrap(std::vector<uint8_t>& f) {
    const std::optional<Layout> l = layout(f);
    if (!l) return std::nullopt;
    Wrapper w;
    w.hasCrc = l->hasCrc;
    w.head.assign(f.begin(), f.begin() + l->dataOffset);
    const size_t rest = l->dataOffset + padded(l->dataLength);
    if (rest < f.size()) w.tail.assign(f.begin() + rest, f.end());
    f.erase(f.begin() + l->dataOffset + l->dataLength, f.end());
    f.erase(f.begin(), f.begin() + l->dataOffset);
    return w;
}

// --- writing back ---

// data as the new data fork; the header's length and crc follow it
inline std::vector<uint8_t> wrap(const Wrapper& w, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> out = w.head;
    const uint32_t n = uint32_t(data.size());
    for (int i = 0; i < 4; ++i) out[kDataLength + i] = uint8_t(n >> (24 - 8 * i));
    if (w.hasCrc) {
        const uint16_t c = crc(out.data(), kCrcSpan);
        out[kCrc] = uint8_t(c >> 8);
        out[kCrc + 1] = uint8_t(c);
    }
    out.insert(out.end(), data.begin(), data.end());
    if (!w.tail.empty()) out.resize(w.head.size() + padded(data.size()), 0);
    out.insert(out.end(), w.tail.begin(), w.tail.end());
    return out;
}

}  // namespace happymac::macbinary
