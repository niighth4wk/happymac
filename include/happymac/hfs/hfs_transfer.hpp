// hfs_transfer.hpp - macintosh files on this computer
// references: AppleSingle/AppleDouble Formats for Foreign Files v2 (1990); MacBinary II standard (1987)

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace happymac::hfs {

// both forks and finder info, in applesingle, appledouble or macbinary
struct HostFile {
    std::string name;                         // Mac Roman
    std::array<uint8_t, 16> finderInfo{};  // FInfo: type, creator, flags, location
    std::array<uint8_t, 16> extraFinderInfo{};
    std::vector<uint8_t> data, resource;
    uint32_t created = 0, modified = 0;  // Macintosh seconds; 0 if not known
    bool hasData = true;                      // false for an AppleDouble header alone
    bool locked = false;                      // the file is locked (filFlags bit 0)
};

// applesingle or an appledouble header; else nothing
std::optional<HostFile> parseAppleSingle(const std::vector<uint8_t>& bytes);
// macbinary i, ii or iii; ii and iii need a matching crc
std::optional<HostFile> parseMacBinary(const std::vector<uint8_t>& bytes);

std::vector<uint8_t> makeAppleSingle(const HostFile& f);
// the header half of an appledouble pair
std::vector<uint8_t> makeAppleDouble(const HostFile& f);
std::vector<uint8_t> makeMacBinary(const HostFile& f);

// crc-ccitt from 0 over the first 124 bytes
uint16_t macBinaryCrc(const uint8_t* bytes, size_t length);

}  // namespace happymac::hfs
