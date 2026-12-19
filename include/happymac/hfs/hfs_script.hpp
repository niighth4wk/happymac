// hfs_script.hpp - which script a volume's names were written in
// references: Inside Macintosh VI 9-38, 14-140; Technote 1150

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "happymac/hfs/hfs_volume.hpp"

namespace happymac::hfs {

// the disk's itlc, then hfs plus hints, then a guess from the names
// nothing found: nullopt, and Roman
struct NameScriptGuess {
    uint32_t encoding = 0;   // mac_text.hpp's encodings
    std::string reason;      // ASCII, for a log line or a menu
};

std::optional<NameScriptGuess> guessNameEncoding(const Volume& volume);

/// The 'itlc' resource's system script, or nullopt if the fork has none.
std::optional<uint8_t> itlcSystemScript(const std::vector<uint8_t>& resourceFork);

}  // namespace happymac::hfs
