// hfs_volume.hpp - hfs, mfs and hfs plus volumes, read and changed; a/ux volumes read
// references: Inside Macintosh: Files ch. 2; Inside Macintosh II-119 to II-123, IV-243; Technote 1150;
//             4.3BSD fs.h and dinode.h; System V filsys.h and ino.h; AppleSingle/AppleDouble Formats (1990)

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace happymac::hfs {

// the disk browser's engine; writes what the file manager would
// key order is the rom's: _RelString's tables, copied below
// structures are rebuilt whole and written back

// _RelString's case table, from the color classic rom
inline constexpr std::array<uint8_t, 256> kUpperText = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,   // $00
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,   // $10
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F,   // $20
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,   // $30
    0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F,   // $40
    0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F,   // $50
    0x61, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F,   // $60
    0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x7B, 0x7C, 0x7D, 0x7E, 0x7F,   // $70
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0xCB, 0x89, 0x80, 0xCC, 0x81, 0x82, 0x83, 0x8F,   // $80
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x84, 0x97, 0x98, 0x99, 0x85, 0xCD, 0x9C, 0x9D, 0x9E, 0x86,   // $90
    0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF,   // $A0
    0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xAE, 0xAF,   // $B0
    0xC0, 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xCB, 0xCC, 0xCD, 0xCE, 0xCE,   // $C0
    0xD0, 0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF,   // $D0
    0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF,   // $E0
    0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,   // $F0
};
// _RelString's sort weights, from the same rom
inline constexpr std::array<uint16_t, 256> kSortWeight = {
    0x0000, 0x0100, 0x0200, 0x0300, 0x0400, 0x0500, 0x0600, 0x0700,   // $00
    0x0800, 0x0900, 0x0A00, 0x0B00, 0x0C00, 0x0D00, 0x0E00, 0x0F00,   // $08
    0x1000, 0x1100, 0x1200, 0x1300, 0x1400, 0x1500, 0x1600, 0x1700,   // $10
    0x1800, 0x1900, 0x1A00, 0x1B00, 0x1C00, 0x1D00, 0x1E00, 0x1F00,   // $18
    0x2000, 0x2100, 0x2200, 0x2300, 0x2400, 0x2500, 0x2600, 0x2700,   // $20
    0x2800, 0x2900, 0x2A00, 0x2B00, 0x2C00, 0x2D00, 0x2E00, 0x2F00,   // $28
    0x3000, 0x3100, 0x3200, 0x3300, 0x3400, 0x3500, 0x3600, 0x3700,   // $30
    0x3800, 0x3900, 0x3A00, 0x3B00, 0x3C00, 0x3D00, 0x3E00, 0x3F00,   // $38
    0x4000, 0x4100, 0x4200, 0x4300, 0x4400, 0x4500, 0x4600, 0x4700,   // $40
    0x4800, 0x4900, 0x4A00, 0x4B00, 0x4C00, 0x4D00, 0x4E00, 0x4F00,   // $48
    0x5000, 0x5100, 0x5200, 0x5300, 0x5400, 0x5500, 0x5600, 0x5700,   // $50
    0x5800, 0x5900, 0x5A00, 0x5B00, 0x5C00, 0x5D00, 0x5E00, 0x5F00,   // $58
    0x6100, 0x4180, 0x4280, 0x4380, 0x4480, 0x4580, 0x4680, 0x4780,   // $60
    0x4880, 0x4980, 0x4A80, 0x4B80, 0x4C80, 0x4D80, 0x4E80, 0x4F80,   // $68
    0x5080, 0x5180, 0x5280, 0x5380, 0x5480, 0x5580, 0x5680, 0x5780,   // $70
    0x5880, 0x5980, 0x5A80, 0x7B00, 0x7C00, 0x7D00, 0x7E00, 0x7F00,   // $78
    0x4108, 0x410C, 0x4310, 0x4502, 0x4E0A, 0x4F08, 0x5508, 0x4182,   // $80
    0x4184, 0x4186, 0x4188, 0x418A, 0x418C, 0x4390, 0x4582, 0x4584,   // $88
    0x4586, 0x4588, 0x4982, 0x4984, 0x4986, 0x4988, 0x4E8A, 0x4F82,   // $90
    0x4F84, 0x4F86, 0x4F88, 0x4F8A, 0x5582, 0x5584, 0x5586, 0x5588,   // $98
    0xA000, 0xA100, 0xA200, 0xA300, 0xA400, 0xA500, 0xA600, 0x5382,   // $A0
    0xA800, 0xA900, 0xAA00, 0xAB00, 0xAC00, 0xAD00, 0x4114, 0x4F0E,   // $A8
    0xB000, 0xB100, 0xB200, 0xB300, 0xB400, 0xB500, 0xB600, 0xB700,   // $B0
    0xB800, 0xB900, 0xBA00, 0x4192, 0x4F92, 0xBD00, 0x4194, 0x4F8E,   // $B8
    0xC000, 0xC100, 0xC200, 0xC300, 0xC400, 0xC500, 0xC600, 0x2206,   // $C0
    0x2208, 0xC900, 0x2000, 0x4104, 0x410A, 0x4F0A, 0x4F14, 0x4F94,   // $C8
    0xD000, 0xD100, 0x2202, 0x2204, 0x2702, 0x2704, 0xD600, 0xD700,   // $D0
    0x5988, 0xD900, 0xDA00, 0xDB00, 0xDC00, 0xDD00, 0xDE00, 0xDF00,   // $D8
    0xE000, 0xE100, 0xE200, 0xE300, 0xE400, 0xE500, 0xE600, 0xE700,   // $E0
    0xE800, 0xE900, 0xEA00, 0xEB00, 0xEC00, 0xED00, 0xEE00, 0xEF00,   // $E8
    0xF000, 0xF100, 0xF200, 0xF300, 0xF400, 0xF500, 0xF600, 0xF700,   // $F0
    0xF800, 0xF900, 0xFA00, 0xFB00, 0xFC00, 0xFD00, 0xFE00, 0xFF00,   // $F8
};

// the file manager's name order: <0, 0, >0
int compareNames(const std::string& a, const std::string& b);

// --- b*-trees held in a file (the desktop database) ---

// a tree's leaf records in key order; empty when it is not a tree of 512-byte nodes
std::vector<std::vector<uint8_t>> treeLeafRecords(const std::vector<uint8_t>& file);
// the tree rebuilt from leaf records in key order within the file's own length,
// keeping its key length, header details and user record; none if they do not fit
std::optional<std::vector<uint8_t>> rebuildTreeFile(const std::vector<uint8_t>& file,
                                                    const std::vector<std::vector<uint8_t>>& records);

inline constexpr uint32_t kRootParentId = 1;
inline constexpr uint32_t kRootFolderId = 2;
inline constexpr uint32_t kExtentsFileId = 3;
inline constexpr uint32_t kCatalogFileId = 4;
inline constexpr uint32_t kBadBlocksFileId = 5;
inline constexpr uint32_t kFirstUserId = 16;      // "The first 16 CNIDs are reserved"
inline constexpr size_t kSectorBytes = 512;
inline constexpr size_t kNodeBytes = 512;          // "each of which is 512 bytes long"
inline constexpr size_t kMaxNameBytes = 31;        // Str31
inline constexpr size_t kMaxVolumeNameBytes = 27;  // drVN, Str27

// finder flag bits used here
inline constexpr uint16_t kFinderIsInvisible = 0x4000;
inline constexpr uint16_t kFinderHasBeenInited = 0x0100;
inline constexpr uint16_t kFinderHasCustomIcon = 0x0400;

// seconds since 1 January 1904, local time
uint32_t macNow();

enum class Fork : uint8_t { Data = 0x00, Resource = 0xFF };

struct Extent {
    uint16_t start = 0, count = 0;
};
using ExtentRecord = std::array<Extent, 3>;

// one file or folder, for a finder window
struct Entry {
    uint32_t id = 0, parent = 0;
    std::string name;          // Mac Roman
    bool folder = false;
    bool locked = false;  // a file's filFlags bit 0
    // FInfo/DInfo and FXInfo/DXInfo, 16 bytes each
    std::array<uint8_t, 16> finderInfo{}, extraFinderInfo{};
    uint32_t dataLength = 0, resourceLength = 0;
    uint32_t dataPhysical = 0, resourcePhysical = 0;
    uint16_t valence = 0;      // a folder's items
    uint32_t created = 0, modified = 0, backedUp = 0;
    // hfs plus: the name's textEncoding hint
    std::optional<uint32_t> textEncoding;

    std::string type() const {
        return folder ? std::string() : std::string(reinterpret_cast<const char*>(&finderInfo[0]), 4);
    }
    std::string creator() const {
        return folder ? std::string() : std::string(reinterpret_cast<const char*>(&finderInfo[4]), 4);
    }
    uint16_t finderFlags() const { return uint16_t(finderInfo[8] << 8 | finderInfo[9]); }
    // the icon's place in its window (v, h)
    int16_t locationV() const { return int16_t(finderInfo[10] << 8 | finderInfo[11]); }
    int16_t locationH() const { return int16_t(finderInfo[12] << 8 | finderInfo[13]); }
};

// a file to put on the volume
struct NewFile {
    std::string name;                        // Mac Roman
    std::array<uint8_t, 16> finderInfo{};    // type, creator, flags...
    std::array<uint8_t, 16> extraFinderInfo{};
    std::vector<uint8_t> data, resource;
    uint32_t created = 0, modified = 0;      // 0: now
};

// hfs, mfs (flat, folders only in the desktop file), hfs plus (read only),
// or an a/ux partition's unix file system: berkeley fast or system v
enum class Format { Hfs, Mfs, HfsPlus, UnixFast, UnixSystemV };

class Volume {
public:
    // mount the volume at offset; the image must outlive it
    // a unix volume has no name of its own: partitionName, or "A/UX"
    static std::optional<Volume> open(std::vector<uint8_t>* image, size_t offset, size_t length,
                                      std::string* why = nullptr,
                                      const std::string& partitionName = {});

    // lay down a new empty hfs volume
    static bool initialize(std::vector<uint8_t>* image, size_t offset, size_t length,
                           const std::string& name, std::string* why = nullptr);

    std::string name() const { return name_; }
    Format format() const { return format_; }
    uint64_t capacityBytes() const { return uint64_t(allocationBlocks_) * blockBytes_; }
    uint64_t freeBytes() const;
    // the finder's "in disk": blocks in use less hfs's catalog and extents files (measured, 7.5.3)
    uint64_t filesBytes() const;
    uint32_t blockBytes() const { return blockBytes_; }
    // the blessed folder, 0 if none
    uint32_t blessedFolder() const;
    // drCrDate, which an alias names its volume by; 0 when there is none
    uint32_t created() const {
        return mdb_.size() >= 6 ? uint32_t(mdb_[2]) << 24 | mdb_[3] << 16 | mdb_[4] << 8 | mdb_[5] : 0;
    }
    // false when locked; nothing then changes
    bool writable() const { return writable_; }
    // the script new and renamed HFS Plus names are written in (a mac os text encoding)
    void setNameEncoding(uint32_t encoding) { newNameEncoding_ = encoding; }
    // the image ends before the volume; read only
    bool shortImage() const { return shortImage_; }

    std::optional<Entry> entry(uint32_t id) const;
    std::vector<Entry> children(uint32_t folder) const;  // in catalog order
    std::optional<Entry> find(uint32_t folder, const std::string& name) const;
    std::vector<uint8_t> readFork(uint32_t file, Fork fork) const;
    // every item in a folder, at any depth
    std::vector<uint32_t> descendants(uint32_t folder) const;

    // each change completes, or fails and changes nothing
    std::optional<uint32_t> createFile(uint32_t folder, const NewFile& file, std::string* why = nullptr);
    std::optional<uint32_t> createFolder(uint32_t folder, const std::string& name,
                                         std::string* why = nullptr);
    // a folder goes with its contents
    bool remove(uint32_t id, std::string* why = nullptr);
    // the root's name is the volume's
    bool rename(uint32_t id, const std::string& name, std::string* why = nullptr);
    bool move(uint32_t id, uint32_t folder, std::string* why = nullptr);
    bool setFinderInfo(uint32_t id, const std::array<uint8_t, 16>& info, std::string* why = nullptr);
    // the second 16 bytes: a folder's DXInfo, a file's FXInfo (hfs only)
    bool setExtraFinderInfo(uint32_t id, const std::array<uint8_t, 16>& info, std::string* why = nullptr);
    bool setLocked(uint32_t id, bool locked, std::string* why = nullptr);
    // a file's fork replaced: where it lies when its length is unchanged,
    // else in blocks allocated afresh (hfs)
    bool rewriteFork(uint32_t id, Fork fork, const std::vector<uint8_t>& bytes, std::string* why = nullptr);

    // structures checked against each other; empty when consistent.
    // lost blocks (marked used, owned by nothing) outlive every later mount,
    // so a disk a machine once stopped on keeps them; a caller says whether
    // they count
    enum class LostBlocks { Problem, Allowed };
    std::vector<std::string> verify(LostBlocks lost = LostBlocks::Problem) const;

private:
    struct CatalogNode {
        uint32_t parent = 0;
        std::string name;
        bool folder = false;
        std::vector<uint8_t> record;  // the leaf data record, 70 or 102 bytes
        std::optional<uint32_t> textEncoding = {};   // HFS Plus
    };
    struct ExtentKey {
        uint32_t file = 0;
        uint8_t fork = 0;
        uint16_t firstBlock = 0;
        bool operator<(const ExtentKey& o) const {
            if (file != o.file) return file < o.file;
            if (fork != o.fork) return fork < o.fork;
            return firstBlock < o.firstBlock;
        }
    };
    // hfs plus; forks kept apart (32-bit blocks, 64-bit lengths)
    struct PlusFork {
        uint64_t logical = 0;
        uint32_t totalBlocks = 0;
        std::vector<std::pair<uint32_t, uint32_t>> extents;   // start, count
    };
    struct State {
        std::map<uint32_t, CatalogNode> nodes;
        std::map<ExtentKey, ExtentRecord> overflow;
        std::vector<uint8_t> bitmap, mdb;
        std::string name;
        std::vector<uint16_t> mfsMap;
        std::vector<uint32_t> mfsOrder;
        // hfs plus
        std::map<std::pair<uint32_t, uint8_t>, PlusFork> plusForks;
        std::map<uint32_t, std::vector<uint8_t>> plusRecords;
        std::map<uint32_t, std::u16string> plusNames;
        std::vector<uint8_t> plusHeader;
        uint32_t plusFreeBlocks = 0, plusBlessed = 0;
    };

    Volume() = default;
    bool load(std::string* why);
    uint8_t* at(size_t byteOffset) { return image_->data() + offset_ + byteOffset; }
    const uint8_t* at(size_t byteOffset) const { return image_->data() + offset_ + byteOffset; }
    size_t blockOffset(uint32_t block) const {
        return size_t(firstBlockSector_) * kSectorBytes + size_t(block) * blockBytes_;
    }
    std::vector<Extent> forkExtents(uint32_t file, Fork fork, const ExtentRecord& first,
                                    uint32_t physical) const;
    std::vector<uint8_t> readExtents(const std::vector<Extent>& extents, uint32_t length) const;
    Entry toEntry(uint32_t id, const CatalogNode& n) const;
    bool used(uint32_t block) const;
    void setUsed(uint32_t block, bool on);
    std::optional<std::vector<Extent>> allocate(uint32_t blocks, uint32_t start = 0);
    void release(const std::vector<Extent>& extents);
    bool writeFork(uint32_t file, Fork fork, const std::vector<uint8_t>& bytes,
                   ExtentRecord* first, uint32_t* physical, std::string* why);
    void releaseFork(uint32_t file, Fork fork, const ExtentRecord& first, uint32_t physical);
    bool nameUsable(const std::string& name, size_t limit, std::string* why) const;
    bool nameTaken(uint32_t folder, const std::string& name, uint32_t except) const;
    bool commit(std::string* why);
    struct PendingWrite {
        size_t offset;
        std::vector<uint8_t> bytes;
    };
    bool writeTree(const std::vector<std::vector<uint8_t>>& records, uint32_t fileId,
                   unsigned maxKeyLength, unsigned sizeField, unsigned extentsField,
                   unsigned clumpField, std::vector<PendingWrite>* writes, std::string* why);
    State save() const;
    void restore(State s);

    // mfs: hfs-layout records; written back as mfs
    bool loadMfs(std::string* why);
    bool commitMfs(std::string* why);
    size_t mfsBlockOffset(uint32_t block) const;
    std::vector<uint8_t> readMfsChain(uint16_t first, uint32_t length) const;
    std::optional<uint16_t> writeMfsChain(const std::vector<uint8_t>& bytes, uint32_t* physical,
                                          std::string* why);
    void releaseMfsChain(uint16_t first);
    std::vector<std::string> verifyMfs(LostBlocks lost) const;
    bool mfsRefuses(uint32_t id, const char* what, std::string* why) const;
    uint16_t mfsFolderNumber(uint32_t folder) const;
    bool mfsNameTaken(const std::string& name, uint32_t except) const;
    std::optional<uint32_t> createMfsFile(uint32_t folder, const NewFile& file, std::string* why);

    bool loadPlus(size_t base, std::string* why);
    PlusFork plusFork(const uint8_t* forkData, uint32_t file, uint8_t forkType) const;
    std::vector<uint8_t> readPlusFork(const PlusFork& f) const;
    size_t plusBase_ = 0;  // the HFS Plus volume's first byte, from offset_
    uint32_t plusFreeBlocks_ = 0, plusBlessed_ = 0;
    std::map<std::pair<uint32_t, uint8_t>, PlusFork> plusForks_;
    // extents overflow records: (file, fork, first block)
    std::map<std::tuple<uint32_t, uint8_t, uint32_t>, std::vector<std::pair<uint32_t, uint32_t>>>
        plusOverflow_;
    // hfs plus writing: each item's record and key name kept as read, so what
    // the browser does not change is written back unchanged (technote 1150)
    std::map<uint32_t, std::vector<uint8_t>> plusRecords_;
    std::map<uint32_t, std::u16string> plusNames_;
    std::vector<uint8_t> plusHeader_;    // the volume header
    bool plusBinaryKeys_ = false;        // hfsx, names compared as they are
    std::string plusReadOnly_;           // why a volume is only read; empty when it is written
    uint32_t newNameEncoding_ = 0;       // mac os roman
    bool commitPlus(std::string* why);
    std::optional<std::vector<std::pair<uint32_t, uint32_t>>> plusAllocate(uint32_t blocks);
    void plusRelease(const std::vector<std::pair<uint32_t, uint32_t>>& extents);
    bool plusWriteFork(uint32_t id, uint8_t forkType, const std::vector<uint8_t>& bytes, std::string* why);
    std::u16string plusKeyName(uint32_t id) const;
    std::string plusWhyReadOnly() const;
    bool writePlusTree(const std::vector<std::vector<uint8_t>>& records, unsigned forkField,
                       std::vector<PendingWrite>* writes, std::string* why);
    std::vector<std::string> verifyPlus(LostBlocks lost) const;
    // a new item's id: the volume's next catalog id
    uint32_t nextCatalogId();
    // a date for a record: local time on hfs, gmt on hfs plus (technote 1150)
    uint32_t stamp() const;
    // a new item's text encoding hint: hfs plus only
    std::optional<uint32_t> newEncoding() const;

    // a/ux: the tree from the directories, files by inode
    bool unixFormat() const { return format_ == Format::UnixFast || format_ == Format::UnixSystemV; }
    struct UnixGeometry {
        uint32_t blockBytes = 0, fragmentBytes = 0;  // system v: both the block
        uint32_t inodes = 0;
        // berkeley: the cylinder groups
        uint32_t inodesPerGroup = 0, fragmentsPerGroup = 0, groupOffset = 0, groupMask = 0;
        uint32_t inodeBlock = 0, fragmentsPerBlock = 0;
        uint32_t groups = 0, groupBlock = 0, dataBlock = 0, superblockBlock = 0;
        uint32_t sectorsPerTrack = 0, sectorsPerCylinder = 0, sectorsPerFragment = 0;
        uint32_t summaryAddress = 0, summaryBytes = 0;
        uint32_t fragments = 0;       // berkeley fs_size; system v s_fsize
        uint32_t firstDataBlock = 0;  // system v: s_isize
    };
    struct UnixInode {
        uint16_t mode = 0, links = 0, owner = 0, group = 0;
        uint64_t size = 0;
        uint32_t modified = 0, changed = 0;  // unix seconds
        uint32_t sectors = 0;                // berkeley di_blocks
        std::array<uint32_t, 15> direct{};   // berkeley: 12 direct, 3 indirect; system v: 10 and 3
    };
    bool loadUnix(Format format, const std::string& partitionName, std::string* why);
    std::optional<UnixInode> unixInode(uint32_t inode) const;
    std::vector<uint8_t> readUnixFile(const UnixInode& inode, uint64_t limit) const;
    // a file's blocks, as (address, fragments); indirect blocks included
    std::vector<std::pair<uint32_t, uint32_t>> unixBlocks(const UnixInode& inode) const;

    // a/ux writing: each change runs on the image, undone whole if it fails
    struct UnixName {
        uint32_t inode = 0;
        std::string name;
    };
    bool unixChange(const std::function<bool(std::string*)>& change, std::string* why);
    std::optional<uint32_t> unixCreate(uint32_t folder, const std::string& name, bool directory,
                                       const NewFile* file, std::string* why);
    bool unixRemove(uint32_t id, std::string* why);
    bool unixRename(uint32_t id, const std::string& name, std::string* why);
    bool unixMove(uint32_t id, uint32_t folder, std::string* why);
    bool unixSetFinderInfo(uint32_t id, const std::array<uint8_t, 16>& info, std::string* why);
    std::vector<std::string> unixVerify() const;
    bool unixNameUsable(const std::string& name, bool withHeader, std::string* why) const;
    // name or %name in the folder; except and %except do not count
    bool unixNameTaken(uint32_t folderInode, const std::string& name, const std::string& except) const;
    // bytes about to change, kept for the undo
    uint8_t* unixTouch(uint64_t at, size_t bytes);
    void unixPutInode(uint32_t inode, const UnixInode& i);
    std::optional<uint32_t> unixAllocateInode(bool directory, uint32_t near);
    void unixFreeInode(uint32_t inode, bool directory);
    std::optional<uint32_t> unixAllocateBlock(uint32_t fragments, uint32_t near);
    void unixFreeBlock(uint32_t address, uint32_t fragments);
    // berkeley: a block's map changes; the group's counts follow
    void unixFastAdjust(uint32_t group, uint32_t block, const std::function<void(uint8_t*)>& change);
    void unixFastCount(uint32_t group, unsigned field, int32_t delta);
    uint8_t* unixGroup(uint32_t group);
    uint64_t unixGroupBase(uint32_t group) const;
    bool unixStore(uint32_t inode, const std::vector<uint8_t>& bytes, std::string* why);
    void unixRelease(uint32_t inode);
    std::vector<UnixName> unixDirectory(uint32_t inode) const;
    bool unixWriteDirectory(uint32_t inode, const std::vector<UnixName>& names, std::string* why);
    bool unixWriteHeader(uint32_t folderInode, const std::string& name, const uint8_t* finderInfo,
                         const std::vector<uint8_t>* resource, std::string* why);
    // one link fewer; at none the inode and its blocks are freed, a directory's contents first
    void unixUnlink(uint32_t inode, unsigned depth = 0);
    std::optional<uint32_t> unixInodeOf(uint32_t id) const;
    uint32_t unixNow() const;
    UnixGeometry unix_;
    std::map<uint32_t, uint32_t> unixFiles_;       // id: its inode
    std::map<uint32_t, uint32_t> unixDoubles_;     // id: its AppleDouble header file's inode
    uint64_t unixFreeBytes_ = 0;
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> unixUndo_;
    bool unixLogging_ = false;

    std::vector<uint8_t>* image_ = nullptr;
    size_t offset_ = 0, length_ = 0;
    Format format_ = Format::Hfs;
    std::vector<uint16_t> mfsMap_;  // block map: block n's entry at [n - 2]
    std::vector<uint32_t> mfsOrder_;    // the files, in the directory's order
    std::vector<uint8_t> mdb_;          // the master directory block
    std::string name_;
    uint32_t blockBytes_ = 0;
    uint32_t allocationBlocks_ = 0;
    uint16_t firstBlockSector_ = 0, bitmapSector_ = 0;
    bool writable_ = true;
    bool shortImage_ = false;
    std::string lockedReason() const {
        if (format_ == Format::HfsPlus && !plusReadOnly_.empty() && !shortImage_) return plusReadOnly_;
        if (unixFormat() && !shortImage_)
            return "This A/UX volume is laid out in a way the Disk Browser does not change; it only reads it.";
        return shortImage_ ?"The disk image ends before its volume does, so nothing on it can be changed."
                           : "The disk is locked.";
    }
    std::map<uint32_t, CatalogNode> nodes_;
    std::map<ExtentKey, ExtentRecord> overflow_;
    std::vector<uint8_t> bitmap_;
};

}  // namespace happymac::hfs
