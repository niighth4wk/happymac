// hfs_icons.hpp - resource forks and the finder's icons
// references: Inside Macintosh I-128, III-10 to III-13, V and VI 9-9 to 9-27, 17-18

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "happymac/hfs/hfs_decompress.hpp"
#include "happymac/hfs/hfs_volume.hpp"

namespace happymac::hfs {

// a resource fork, read only; damaged reads as empty (IM I-128)
// a compressed resource is unpacked by these decompressors, else by any seen
class ResourceFork {
public:
    explicit ResourceFork(const std::vector<uint8_t>& fork, const Decompressors* decompressors = nullptr);
    // nothing for a compressed resource no decompressor here can unpack
    std::optional<std::vector<uint8_t>> find(const std::string& type, int16_t id) const;
    std::vector<int16_t> ids(const std::string& type) const;
    // a resource's name, empty if none (I-129)
    std::string name(const std::string& type, int16_t id) const;
    bool empty() const { return resources_.empty(); }

private:
    std::map<std::pair<std::string, int16_t>, std::vector<uint8_t>> resources_;
    std::map<std::pair<std::string, int16_t>, uint8_t> attributes_;
    std::map<std::pair<std::string, int16_t>, std::string> names_;
    const Decompressors* decompressors_;
};

// a resource fork with one resource put in, replaced or (no data) taken out,
// the others kept as they were; nothing if the fork cannot be read (IM I-128)
std::optional<std::vector<uint8_t>> withResource(const std::vector<uint8_t>& fork, const std::string& type, int16_t id,
                                                 const std::optional<std::vector<uint8_t>>& data, uint8_t attributes = 0);

// a volume's system file's decompressors, also added to Decompressors::seen()
Decompressors systemDecompressors(const Volume& volume);

// 'ICN#': 32x32 image then mask, one bit a pixel
using Icon = std::array<uint8_t, 256>;

// 'ics#': 16x16 image then mask
using SmallIcon = std::array<uint8_t, 64>;

// an icon family: ICN#, icl8, icl4, and the small ones (IM VI 9-10)
struct IconFamily {
    Icon icn{};
    std::optional<std::array<uint8_t, 1024>> icl8;
    std::optional<std::array<uint8_t, 512>> icl4;
    std::optional<SmallIcon> ics;
    std::optional<std::array<uint8_t, 256>> ics8;
    std::optional<std::array<uint8_t, 128>> ics4;
};

// 'clut' 8 and 4 as 0xRRGGBB, copied from the ii rom
extern const std::array<uint32_t, 256> kStandardColors8;
extern const std::array<uint32_t, 16> kStandardColors4;

// the system file's own icons and special folder names (IM VI 9-41, 13-11 to 13-13)
struct SystemIcons {
    std::map<int16_t, IconFamily> families;
    std::map<std::string, std::string> folderTypes;  // 'fld#': name to folder type
    bool empty() const { return families.empty(); }
    // the first system file read, for a volume without one
    static SystemIcons& seen();
};
SystemIcons systemIconsOf(const Volume& volume, const Decompressors* decompressors);

// the finder's icons: custom icon, else a bundle's FREF and ICN#
// otherwise none; the caller draws a generic one
class VolumeIcons {
public:
    explicit VolumeIcons(const Volume& volume);
    std::optional<Icon> iconFor(const Entry& e) const;
    // the icon with its colour members
    std::optional<IconFamily> familyFor(const Entry& e) const;
    // the finder's default for what the entry is, from a system file; none without one
    std::optional<IconFamily> genericFor(const Entry& e) const;
    // a system icon by its resource id, from a system file
    std::optional<IconFamily> systemFamily(int16_t id) const;

private:
    const SystemIcons& system() const { return system_.empty() ? SystemIcons::seen() : system_; }
    const Volume* volume_;
    Decompressors decompressors_;
    SystemIcons system_;
    std::map<std::pair<std::string, std::string>, IconFamily> bundled_;  // (creator, type)
};

inline constexpr uint16_t kFinderHasBundle = 0x2000;
inline constexpr uint16_t kFinderIsStationery = 0x0800;
inline constexpr int16_t kCustomIconResource = -16455;

// the system file's icon ids (IM VI 13-24)
inline constexpr int16_t kGenericDocumentIcon = -4000;
inline constexpr int16_t kGenericFolderIcon = -3999;
inline constexpr int16_t kFloppyIcon = -3998;
inline constexpr int16_t kGenericApplicationIcon = -3996;
inline constexpr int16_t kTrashIcon = -3993;
inline constexpr int16_t kGenericDeskAccessoryIcon = -3991;
inline constexpr int16_t kGenericEditionFileIcon = -3989;
inline constexpr int16_t kGenericStationeryIcon = -3985;
inline constexpr int16_t kFullTrashIcon = -3984;
inline constexpr int16_t kSystemFolderIcon = -3983;
inline constexpr int16_t kAppleMenuFolderIcon = -3982;
inline constexpr int16_t kStartupFolderIcon = -3981;
inline constexpr int16_t kControlPanelFolderIcon = -3976;
inline constexpr int16_t kPrintMonitorFolderIcon = -3975;
inline constexpr int16_t kPreferencesFolderIcon = -3974;
inline constexpr int16_t kExtensionsFolderIcon = -3973;
inline constexpr int16_t kGenericPreferencesIcon = -3971;
inline constexpr int16_t kGenericSuitcaseIcon = -3970;
inline constexpr int16_t kGenericExtensionIcon = -16415;
inline constexpr int16_t kGenericQueryDocumentIcon = -16506;
// later than IM VI: the fonts folder's, a folder with an "A" (measured, 7.1 on)
inline constexpr int16_t kFontsFolderIcon = -3968;

}  // namespace happymac::hfs
