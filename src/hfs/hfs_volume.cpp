// hfs_volume.cpp - hfs, mfs and hfs plus volumes; a/ux volumes read
// references: Inside Macintosh: Files ch. 2; Inside Macintosh II-84, II-119 to II-123, IV-243; Technote 1150;
//             4.3BSD fs.h and dinode.h; System V filsys.h and ino.h; AppleSingle/AppleDouble Formats (1990)

#include "happymac/hfs/hfs_volume.hpp"

#include "happymac/hfs/hfs_disk.hpp"

#include "happymac/hfs/hfs_icons.hpp"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <set>

#include "happymac/text/mac_text.hpp"

namespace happymac::hfs {

namespace {

// the master directory block (IM: Files 2-59)
enum : unsigned {
    kDrSigWord = 0, kDrCrDate = 2, kDrLsMod = 6, kDrAtrb = 10, kDrNmFls = 12, kDrVBMSt = 14,
    kDrAllocPtr = 16, kDrNmAlBlks = 18, kDrAlBlkSiz = 20, kDrClpSiz = 24, kDrAlBlSt = 28,
    kDrNxtCNID = 30, kDrFreeBks = 34, kDrVN = 36, kDrWrCnt = 70, kDrXTClpSiz = 74,
    kDrCTClpSiz = 78, kDrNmRtDirs = 82, kDrFilCnt = 84, kDrDirCnt = 88, kDrFndrInfo = 92,
    kDrEmbedSigWord = 124, kDrXTFlSize = 130, kDrXTExtRec = 134, kDrCTFlSize = 146,
    kDrCTExtRec = 150,
};
constexpr uint16_t kHfsSignature = 0x4244;          // 'BD'
constexpr uint16_t kHfsxSignature = 0x4858;  // 'HX', HFS Plus that may be case-sensitive
constexpr uint16_t kHfsPlusSignature = 0x482B;  // 'H+', an HFS Plus volume inside
// mfs's drSigWord, $D2D7 (IM IV-123)
constexpr uint16_t kMfsSignature = 0xD2D7;
constexpr size_t kMdbOffset = 2 * kSectorBytes;     // logical block 2
constexpr uint16_t kAtrbHardwareLock = 1u << 7, kAtrbUnmounted = 1u << 8,
                   kAtrbSoftwareLock = 1u << 15;

// catalog data records (IM: Files 2-72)
enum : unsigned { kRecType = 0 };
constexpr uint8_t kDirRecord = 1, kFileRecord = 2, kDirThread = 3, kFileThread = 4;
enum : unsigned {
    kDirFlags = 2, kDirVal = 4, kDirDirID = 6, kDirCrDat = 10, kDirMdDat = 14, kDirBkDat = 18,
    kDirUsrInfo = 22, kDirFndrInfo = 38, kDirRecordBytes = 70,
};
enum : unsigned {
    kFilFlags = 2, kFilUsrWds = 4, kFilFlNum = 20, kFilStBlk = 24, kFilLgLen = 26,
    kFilPyLen = 30, kFilRStBlk = 34, kFilRLgLen = 36, kFilRPyLen = 40, kFilCrDat = 44,
    kFilMdDat = 48, kFilBkDat = 52, kFilFndrInfo = 56, kFilClpSize = 72, kFilExtRec = 74,
    kFilRExtRec = 86, kFileRecordBytes = 102,
};
enum : unsigned { kThdParID = 10, kThdCName = 14, kThreadRecordBytes = 46 };
constexpr uint8_t kFileLocked = 1u << 0, kFileHasThread = 1u << 1;

// b*-tree nodes (IM: Files 2-64 to 2-69)
constexpr uint8_t kIndexNode = 0x00, kHeaderNode = 0x01, kMapNode = 0x02, kLeafNode = 0xFF;
constexpr unsigned kNodeDescriptorBytes = 14;
constexpr unsigned kHeaderRecordBytes = 106, kHeaderUserBytes = 128, kHeaderMapBytes = 256;
constexpr unsigned kMapNodeBytes = kNodeBytes - kNodeDescriptorBytes - 4;   // 494
constexpr unsigned kCatalogMaxKeyLength = 0x25;   // "always contains the value $25"
constexpr unsigned kExtentsMaxKeyLength = 7;      // "always contains the value 7"

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}

ExtentRecord getExtents(const uint8_t* p) {
    ExtentRecord r;
    for (unsigned i = 0; i < 3; ++i) r[i] = {get16(p + 4 * i), get16(p + 4 * i + 2)};
    return r;
}
void putExtents(uint8_t* p, const ExtentRecord& r) {
    for (unsigned i = 0; i < 3; ++i) { put16(p + 4 * i, r[i].start); put16(p + 4 * i + 2, r[i].count); }
}

void say(std::string* why, const std::string& s) { if (why) *why = s; }

// a leaf key; the length excludes the pad byte
std::vector<uint8_t> catalogKey(uint32_t parent, const std::string& name) {
    std::vector<uint8_t> k(7 + name.size());
    k[1] = 0;
    put32(&k[2], parent);
    k[6] = uint8_t(name.size());
    std::memcpy(&k[7], name.data(), name.size());
    k[0] = uint8_t(6 + name.size());
    if (k.size() & 1) k.push_back(0);
    return k;
}

std::vector<uint8_t> threadRecord(uint8_t type, uint32_t parent, const std::string& name) {
    std::vector<uint8_t> r(kThreadRecordBytes, 0);
    r[kRecType] = type;
    put32(&r[kThdParID], parent);
    r[kThdCName] = uint8_t(name.size());
    std::memcpy(&r[kThdCName + 1], name.data(), name.size());
    return r;
}

// a tree being built, in 512-byte nodes
struct Node {
    uint8_t type = 0, height = 0;
    uint32_t forward = 0, backward = 0;
    std::vector<std::vector<uint8_t>> records;
    size_t used() const {
        size_t n = kNodeDescriptorBytes + 2 * (records.size() + 1);
        for (const auto& r : records) n += r.size();
        return n;
    }
    bool fits(const std::vector<uint8_t>& r) const { return used() + r.size() + 2 <= kNodeBytes; }
    std::vector<uint8_t> pack() const {
        std::vector<uint8_t> b(kNodeBytes, 0);
        put32(&b[0], forward);
        put32(&b[4], backward);
        b[8] = type;
        b[9] = height;
        put16(&b[10], uint16_t(records.size()));
        size_t at = kNodeDescriptorBytes;
        for (size_t i = 0; i <= records.size(); ++i) {
            put16(&b[kNodeBytes - 2 * (i + 1)], uint16_t(at));
            if (i < records.size()) {
                std::memcpy(&b[at], records[i].data(), records[i].size());
                at += records[i].size();
            }
        }
        return b;
    }
};

}  // namespace

int compareNames(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const uint16_t x = kSortWeight[kUpperText[uint8_t(a[i])]];
        const uint16_t y = kSortWeight[kUpperText[uint8_t(b[i])]];
        if (x != y) return x < y ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

uint32_t macNow() {
    // 1904 to 1970 in seconds; local time
    constexpr int64_t kEpochGap = 2082844800;
    const std::time_t now = std::time(nullptr);
    std::tm local{}, utc{};
#if defined(_WIN32)
    localtime_s(&local, &now);
    gmtime_s(&utc, &now);
#else
    localtime_r(&now, &local);
    gmtime_r(&now, &utc);
#endif
    utc.tm_isdst = local.tm_isdst;
    const int64_t offset = int64_t(std::mktime(&local)) - int64_t(std::mktime(&utc));
    return uint32_t(int64_t(now) + offset + kEpochGap);
}

// --- a/ux: appledouble header files ---

namespace {

// AppleSingle/AppleDouble Formats (1990): magic, version, 16 filler bytes, entries
constexpr uint32_t kAppleDoubleMagic = 0x00051607;
constexpr unsigned kDoubleEntryCount = 24, kDoubleEntries = 26, kDoubleEntryBytes = 12;
constexpr uint32_t kDoubleResourceFork = 2, kDoubleFinderInfo = 9;

// an entry's offset and length, inside the file
std::optional<std::pair<size_t, size_t>> appleDoubleEntry(const std::vector<uint8_t>& f, uint32_t id) {
    if (f.size() < kDoubleEntries || get32(f.data()) != kAppleDoubleMagic) return std::nullopt;
    const unsigned count = get16(f.data() + kDoubleEntryCount);
    for (unsigned i = 0; i < count; ++i) {
        const size_t at = kDoubleEntries + size_t(i) * kDoubleEntryBytes;
        if (at + kDoubleEntryBytes > f.size()) break;
        if (get32(f.data() + at) != id) continue;
        const size_t offset = get32(f.data() + at + 4), length = get32(f.data() + at + 8);
        if (offset > f.size() || length > f.size() - offset) return std::nullopt;
        return std::make_pair(offset, length);
    }
    return std::nullopt;
}

}  // namespace

// --- reading ---

std::optional<Volume> Volume::open(std::vector<uint8_t>* image, size_t offset, size_t length,
                                   std::string* why, const std::string& partitionName) {
    if (!image || offset + length > image->size() || length < 4 * kSectorBytes) {
        say(why, "The disk is too small to hold a volume.");
        return std::nullopt;
    }
    Volume v;
    v.image_ = image;
    v.offset_ = offset;
    v.length_ = length;
    // a unix file system keeps nothing where the mdb would be
    if (const auto unix = unixFileSystemAt(*image, offset, length)) {
        if (!v.loadUnix(*unix == UnixFileSystem::Fast ? Format::UnixFast : Format::UnixSystemV,
                        partitionName, why))
            return std::nullopt;
        return v;
    }
    if (!v.load(why)) return std::nullopt;
    return v;
}

bool Volume::load(std::string* why) {
    mdb_.assign(at(kMdbOffset), at(kMdbOffset) + kSectorBytes);
    const uint8_t* m = mdb_.data();
    if (get16(m + kDrSigWord) == kMfsSignature) {
        format_ = Format::Mfs;
        return loadMfs(why);
    }
    // an hfs plus header sits where the mdb would
    if (get16(m + kDrSigWord) == kHfsPlusSignature || get16(m + kDrSigWord) == kHfsxSignature)
        return loadPlus(0, why);
    if (get16(m + kDrSigWord) != kHfsSignature) {
        say(why, "This is not an HFS or MFS disk. It may be blank, or a disk of another kind.");
        return false;
    }
    // hfs plus inside an hfs wrapper (tn1150)
    if (get16(m + kDrEmbedSigWord) == kHfsPlusSignature) {
        const size_t base = size_t(get16(m + kDrAlBlSt)) * kSectorBytes +
                            size_t(get16(m + kDrEmbedSigWord + 2)) * get32(m + kDrAlBlkSiz);
        return loadPlus(base, why);
    }
    blockBytes_ = get32(m + kDrAlBlkSiz);
    allocationBlocks_ = get16(m + kDrNmAlBlks);
    firstBlockSector_ = get16(m + kDrAlBlSt);
    bitmapSector_ = get16(m + kDrVBMSt);
    const size_t bitmapEnd = size_t(bitmapSector_) * kSectorBytes + (allocationBlocks_ + 7) / 8;
    if (blockBytes_ == 0 || blockBytes_ % kSectorBytes != 0 || bitmapEnd > length_ ||
        blockOffset(0) > length_) {
        say(why, "The disk's master directory block describes more disk than there is.");
        return false;
    }
    // an image cut short: read, never written
    shortImage_ = blockOffset(allocationBlocks_) > length_;
    const uint16_t atrb = get16(m + kDrAtrb);
    writable_ = !(atrb & (kAtrbHardwareLock | kAtrbSoftwareLock)) && !shortImage_;
    name_.assign(reinterpret_cast<const char*>(m + kDrVN + 1), std::min<size_t>(m[kDrVN], 27));

    const size_t bitmapBytes = (allocationBlocks_ + 7) / 8;
    bitmap_.assign(at(size_t(bitmapSector_) * kSectorBytes),
                   at(size_t(bitmapSector_) * kSectorBytes) + bitmapBytes);

    // walk a tree's leaves from the first
    auto readTree = [&](unsigned sizeField, unsigned extentsField) {
        const uint32_t size = get32(m + sizeField);
        std::vector<Extent> ext;
        for (const Extent& e : getExtents(m + extentsField)) if (e.count) ext.push_back(e);
        return readExtents(ext, size);
    };
    auto leafRecords = [&](const std::vector<uint8_t>& tree, auto&& visit) -> bool {
        if (tree.size() < kNodeBytes) return false;
        uint32_t node = get32(&tree[kNodeDescriptorBytes + 10]);   // bthFNode
        std::set<uint32_t> seen;
        while (node) {
            if (size_t(node + 1) * kNodeBytes > tree.size() || !seen.insert(node).second) return false;
            const uint8_t* n = &tree[size_t(node) * kNodeBytes];
            if (n[8] != kLeafNode) return false;
            const unsigned count = get16(n + 10);
            for (unsigned i = 0; i < count; ++i) {
                const unsigned o = get16(n + kNodeBytes - 2 * (i + 1));
                if (o >= kNodeBytes - 8) return false;
                if (!visit(n + o, kNodeBytes - o)) return false;
            }
            node = get32(n);
        }
        return true;
    };

    const std::vector<uint8_t> extents = readTree(kDrXTFlSize, kDrXTExtRec);
    if (get32(m + kDrXTFlSize) >= kNodeBytes && extents.size() >= kNodeBytes &&
        get32(&extents[kNodeDescriptorBytes + 2]) != 0) {            // bthRoot
        const bool extentsOk = leafRecords(extents, [&](const uint8_t* r, size_t room) {
            if (r[0] == 0) return true;
            if (r[0] != kExtentsMaxKeyLength || room < 8 + 12) return false;
            overflow_[ExtentKey{get32(r + 2), r[1], get16(r + 6)}] = getExtents(r + 8);
            return true;
        });
        if (!extentsOk) {
            say(why, "The disk's extents file is damaged; the Disk Browser will not change it.");
            return false;
        }
    }
    // the extents file first: the catalog may continue there
    const std::vector<uint8_t> catalog = readExtents(
        forkExtents(kCatalogFileId, Fork::Data, getExtents(m + kDrCTExtRec), get32(m + kDrCTFlSize)),
        get32(m + kDrCTFlSize));
    const bool catalogOk = leafRecords(catalog, [&](const uint8_t* r, size_t room) {
        const unsigned keyLength = r[0];
        if (keyLength == 0) return true;  // a deleted record
        if (keyLength < 6 || keyLength + 1u > room) return false;
        const uint32_t parent = get32(r + 2);
        const unsigned nameLength = std::min<unsigned>(r[6], keyLength - 6);
        std::string name(reinterpret_cast<const char*>(r + 7), nameLength);
        size_t data = 1 + keyLength;
        data += data & 1;
        if (data >= room) return false;
        const uint8_t* d = r + data;
        if (d[kRecType] == kDirRecord) {
            if (data + kDirRecordBytes > room) return false;
            CatalogNode c{parent, name, true, std::vector<uint8_t>(d, d + kDirRecordBytes)};
            nodes_[get32(d + kDirDirID)] = std::move(c);
        } else if (d[kRecType] == kFileRecord) {
            if (data + kFileRecordBytes > room) return false;
            CatalogNode c{parent, name, false, std::vector<uint8_t>(d, d + kFileRecordBytes)};
            nodes_[get32(d + kFilFlNum)] = std::move(c);
        } else if (d[kRecType] != kDirThread && d[kRecType] != kFileThread) {
            return false;
        }
        return true;
    });
    if (!catalogOk || !nodes_.count(kRootFolderId)) {
        say(why, "The disk's catalog is damaged; the Disk Browser will not change it.");
        return false;
    }
    return true;
}

std::vector<uint8_t> Volume::readExtents(const std::vector<Extent>& extents, uint32_t length) const {
    std::vector<uint8_t> out;
    out.reserve(length);
    for (const Extent& e : extents) {
        for (uint32_t b = 0; b < e.count && out.size() < length; ++b) {
            const size_t from = blockOffset(uint32_t(e.start) + b);
            if (from + blockBytes_ > length_) return out;
            const size_t take = std::min<size_t>(blockBytes_, length - out.size());
            out.insert(out.end(), at(from), at(from) + take);
        }
    }
    return out;
}

std::vector<Extent> Volume::forkExtents(uint32_t file, Fork fork, const ExtentRecord& first,
                                        uint32_t physical) const {
    std::vector<Extent> list;
    uint32_t blocks = 0;
    for (const Extent& e : first) {
        if (!e.count) break;
        list.push_back(e);
        blocks += e.count;
    }
    const uint32_t needed = (physical + blockBytes_ - 1) / blockBytes_;
    while (blocks < needed) {
        auto it = overflow_.find(ExtentKey{file, uint8_t(fork), uint16_t(blocks)});
        if (it == overflow_.end()) break;
        bool any = false;
        for (const Extent& e : it->second) {
            if (!e.count) break;
            list.push_back(e);
            blocks += e.count;
            any = true;
        }
        if (!any) break;
    }
    return list;
}

Entry Volume::toEntry(uint32_t id, const CatalogNode& n) const {
    Entry e;
    e.id = id;
    e.parent = n.parent;
    e.name = id == kRootFolderId ? name_ : n.name;
    e.folder = n.folder;
    const uint8_t* r = n.record.data();
    if (n.folder) {
        e.valence = get16(r + kDirVal);
        std::memcpy(e.finderInfo.data(), r + kDirUsrInfo, 16);
        std::memcpy(e.extraFinderInfo.data(), r + kDirFndrInfo, 16);
        e.created = get32(r + kDirCrDat);
        e.modified = get32(r + kDirMdDat);
        e.backedUp = get32(r + kDirBkDat);
    } else {
        e.locked = r[kFilFlags] & kFileLocked;
        std::memcpy(e.finderInfo.data(), r + kFilUsrWds, 16);
        std::memcpy(e.extraFinderInfo.data(), r + kFilFndrInfo, 16);
        e.dataLength = get32(r + kFilLgLen);
        e.dataPhysical = get32(r + kFilPyLen);
        e.resourceLength = get32(r + kFilRLgLen);
        e.resourcePhysical = get32(r + kFilRPyLen);
        e.created = get32(r + kFilCrDat);
        e.modified = get32(r + kFilMdDat);
        e.backedUp = get32(r + kFilBkDat);
    }
    e.textEncoding = n.textEncoding;
    return e;
}

std::optional<Entry> Volume::entry(uint32_t id) const {
    auto it = nodes_.find(id);
    if (it == nodes_.end()) return std::nullopt;
    return toEntry(id, it->second);
}

std::vector<Entry> Volume::children(uint32_t folder) const {
    std::vector<Entry> out;
    for (const auto& [id, n] : nodes_)
        if (n.parent == folder && id != kRootFolderId) out.push_back(toEntry(id, n));
    std::sort(out.begin(), out.end(),
              [](const Entry& a, const Entry& b) { return compareNames(a.name, b.name) < 0; });
    return out;
}

std::optional<Entry> Volume::find(uint32_t folder, const std::string& name) const {
    for (const auto& [id, n] : nodes_)
        if (n.parent == folder && id != kRootFolderId && compareNames(n.name, name) == 0)
            return toEntry(id, n);
    return std::nullopt;
}

std::vector<uint32_t> Volume::descendants(uint32_t folder) const {
    std::vector<uint32_t> out, pending{folder};
    while (!pending.empty()) {
        const uint32_t f = pending.back();
        pending.pop_back();
        for (const auto& [id, n] : nodes_) {
            if (n.parent != f || id == kRootFolderId) continue;
            out.push_back(id);
            if (n.folder) pending.push_back(id);
        }
    }
    return out;
}

std::vector<uint8_t> Volume::readFork(uint32_t file, Fork fork) const {
    auto it = nodes_.find(file);
    if (it == nodes_.end() || it->second.folder) return {};
    const uint8_t* r = it->second.record.data();
    const bool data = fork == Fork::Data;
    if (unixFormat()) {
        const auto inode = unixFiles_.find(file);
        if (data) {
            if (inode == unixFiles_.end()) return {};
            const auto i = unixInode(inode->second);
            return i ? readUnixFile(*i, length_) : std::vector<uint8_t>{};
        }
        // the resource fork is in the AppleDouble header file
        const auto header = unixDoubles_.find(file);
        if (header == unixDoubles_.end()) return {};
        const auto i = unixInode(header->second);
        if (!i) return {};
        const std::vector<uint8_t> bytes = readUnixFile(*i, length_);
        const auto fork = appleDoubleEntry(bytes, kDoubleResourceFork);
        return fork ? std::vector<uint8_t>(bytes.begin() + long(fork->first),
                                           bytes.begin() + long(fork->first + fork->second))
                    : std::vector<uint8_t>{};
    }
    if (format_ == Format::HfsPlus) {
        auto f = plusForks_.find({file, uint8_t(data ? 0x00 : 0xFF)});
        return f == plusForks_.end() ? std::vector<uint8_t>{} : readPlusFork(f->second);
    }
    if (format_ == Format::Mfs)
        return readMfsChain(get16(r + (data ? kFilStBlk : kFilRStBlk)),
                            get32(r + (data ? kFilLgLen : kFilRLgLen)));
    const ExtentRecord first = getExtents(r + (data ? kFilExtRec : kFilRExtRec));
    const uint32_t logical = get32(r + (data ? kFilLgLen : kFilRLgLen));
    const uint32_t physical = get32(r + (data ? kFilPyLen : kFilRPyLen));
    return readExtents(forkExtents(file, fork, first, physical), logical);
}

uint64_t Volume::freeBytes() const {
    if (format_ == Format::HfsPlus) return uint64_t(plusFreeBlocks_) * blockBytes_;
    if (unixFormat()) return unixFreeBytes_;
    if (format_ == Format::Mfs)
        return uint64_t(std::count(mfsMap_.begin(), mfsMap_.end(), uint16_t(0))) * blockBytes_;
    uint64_t free = 0;
    for (uint32_t b = 0; b < allocationBlocks_; ++b) free += !used(b);
    return free * blockBytes_;
}

uint64_t Volume::filesBytes() const {
    const uint64_t used = capacityBytes() - std::min(capacityBytes(), freeBytes());
    if (format_ != Format::Hfs || mdb_.size() < kSectorBytes) return used;
    const uint64_t trees = uint64_t(get32(mdb_.data() + kDrXTFlSize)) + get32(mdb_.data() + kDrCTFlSize);
    return used - std::min(used, trees);
}

// mfs has no blessed folder; the system is found by name
uint32_t Volume::blessedFolder() const {
    if (format_ == Format::HfsPlus) return plusBlessed_;
    if (unixFormat()) return 0;
    return format_ == Format::Mfs ? 0 : get32(mdb_.data() + kDrFndrInfo);
}

// --- hfs plus names (technote 1150) ---

namespace detail {
extern const uint16_t kPlusLatinFold[];
extern const uint16_t kPlusLowerCase[];
}  // namespace detail

namespace {

constexpr uint8_t kPlusDataType = 0x00, kPlusResourceType = 0xFF;  // HFSPlusExtentKey forkType
constexpr unsigned kVhFinderInfoAt = 80;   // the volume header's finderInfo[8]

// FastUnicodeCompare's folding: case folded, ignorable characters zero
uint16_t plusFold(uint16_t c) {
    if (c < 0x100) return detail::kPlusLatinFold[c];
    const uint16_t sub = detail::kPlusLowerCase[c >> 8];
    return sub ? detail::kPlusLowerCase[sub + (c & 0xFF)] : c;
}

// a catalog key's name order: folded and ignorables skipped (FastUnicodeCompare),
// or unit by unit on an hfsx volume that compares binary
int plusCompareNames(const std::u16string& a, const std::u16string& b, bool binary) {
    if (binary) return a < b ? -1 : (a == b ? 0 : 1);
    size_t i = 0, j = 0;
    for (;;) {
        uint16_t c1 = 0, c2 = 0;
        while (i < a.size() && c1 == 0) c1 = plusFold(a[i++]);
        while (j < b.size() && c2 == 0) c2 = plusFold(b[j++]);
        if (c1 != c2) return c1 < c2 ? -1 : 1;
        if (c1 == 0) return 0;
    }
}

// a mac name as hfs plus stores it: unicode, fully decomposed, in utf-16
std::u16string plusUnicodeName(const std::string& mac, uint32_t encoding) {
    if (!mactext::known(encoding)) encoding = mactext::kRoman;
    std::u16string out;
    for (char32_t c : mactext::decompose(mactext::toUnicode(encoding, mac))) {
        if (c >= 0x10000) {
            out += char16_t(0xD800 + ((c - 0x10000) >> 10));
            out += char16_t(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else {
            out += char16_t(c);
        }
    }
    return out;
}

}  // namespace

// --- allocation ---

bool Volume::used(uint32_t block) const { return bitmap_[block / 8] & (0x80u >> (block % 8)); }

void Volume::setUsed(uint32_t block, bool on) {
    if (on) bitmap_[block / 8] |= uint8_t(0x80u >> (block % 8));
    else bitmap_[block / 8] &= uint8_t(~(0x80u >> (block % 8)));
}

std::optional<std::vector<Extent>> Volume::allocate(uint32_t blocks, uint32_t start) {
    // one run if possible, else the free runs; 65,535 blocks an extent
    std::vector<Extent> out;
    if (blocks == 0) return out;
    auto runAt = [&](uint32_t b) {
        uint32_t n = 0;
        while (b + n < allocationBlocks_ && !used(b + n) && n < 0xFFFF) ++n;
        return n;
    };
    for (uint32_t pass = 0; pass < 2; ++pass) {
        for (uint32_t b = pass ? 0 : start; b < allocationBlocks_;) {
            if (used(b)) { ++b; continue; }
            const uint32_t n = runAt(b);
            if (n >= blocks) {
                out.push_back({uint16_t(b), uint16_t(blocks)});
                for (uint32_t i = 0; i < blocks; ++i) setUsed(b + i, true);
                return out;
            }
            b += n;
        }
        if (start == 0) break;
    }
    uint32_t left = blocks;
    for (uint32_t b = 0; b < allocationBlocks_ && left;) {
        if (used(b)) { ++b; continue; }
        const uint32_t n = std::min(runAt(b), left);
        out.push_back({uint16_t(b), uint16_t(n)});
        for (uint32_t i = 0; i < n; ++i) setUsed(b + i, true);
        left -= n;
        b += n;
    }
    if (left) {
        release(out);
        return std::nullopt;
    }
    return out;
}

void Volume::release(const std::vector<Extent>& extents) {
    for (const Extent& e : extents)
        for (uint32_t i = 0; i < e.count; ++i)
            if (uint32_t(e.start) + i < allocationBlocks_) setUsed(uint32_t(e.start) + i, false);
}

bool Volume::writeFork(uint32_t file, Fork fork, const std::vector<uint8_t>& bytes,
                       ExtentRecord* first, uint32_t* physical, std::string* why) {
    *first = ExtentRecord{};
    *physical = 0;
    if (bytes.empty()) return true;
    const uint32_t blocks = uint32_t((bytes.size() + blockBytes_ - 1) / blockBytes_);
    auto got = allocate(blocks);
    if (!got) {
        say(why, "There is not enough room on the disk.");
        return false;
    }
    size_t from = 0;
    for (const Extent& e : *got) {
        for (uint32_t b = 0; b < e.count; ++b) {
            uint8_t* to = at(blockOffset(uint32_t(e.start) + b));
            const size_t take = std::min<size_t>(blockBytes_, bytes.size() - std::min(from, bytes.size()));
            std::memset(to, 0, blockBytes_);
            if (take) std::memcpy(to, bytes.data() + from, take);
            from += blockBytes_;
        }
    }
    // three extents in the record; the rest in overflow records
    for (size_t i = 0; i < got->size() && i < 3; ++i) (*first)[i] = (*got)[i];
    uint32_t before = 0;
    for (size_t i = 0; i < got->size() && i < 3; ++i) before += (*got)[i].count;
    for (size_t i = 3; i < got->size(); i += 3) {
        ExtentRecord r{};
        uint32_t inRecord = 0;
        for (size_t k = 0; k < 3 && i + k < got->size(); ++k) {
            r[k] = (*got)[i + k];
            inRecord += r[k].count;
        }
        overflow_[ExtentKey{file, uint8_t(fork), uint16_t(before)}] = r;
        before += inRecord;
    }
    *physical = blocks * blockBytes_;
    return true;
}

void Volume::releaseFork(uint32_t file, Fork fork, const ExtentRecord& first, uint32_t physical) {
    release(forkExtents(file, fork, first, physical));
    for (auto it = overflow_.begin(); it != overflow_.end();) {
        if (it->first.file == file && it->first.fork == uint8_t(fork)) it = overflow_.erase(it);
        else ++it;
    }
}

// --- changing ---

Volume::State Volume::save() const {
    return State{nodes_, overflow_, bitmap_, mdb_, name_, mfsMap_, mfsOrder_,
                 plusForks_, plusRecords_, plusNames_, plusHeader_, plusFreeBlocks_, plusBlessed_};
}

void Volume::restore(State s) {
    nodes_ = std::move(s.nodes);
    overflow_ = std::move(s.overflow);
    bitmap_ = std::move(s.bitmap);
    mdb_ = std::move(s.mdb);
    name_ = std::move(s.name);
    mfsMap_ = std::move(s.mfsMap);
    mfsOrder_ = std::move(s.mfsOrder);
    plusForks_ = std::move(s.plusForks);
    plusRecords_ = std::move(s.plusRecords);
    plusNames_ = std::move(s.plusNames);
    plusHeader_ = std::move(s.plusHeader);
    plusFreeBlocks_ = s.plusFreeBlocks;
    plusBlessed_ = s.plusBlessed;
}

bool Volume::nameUsable(const std::string& name, size_t limit, std::string* why) const {
    if (name.empty()) { say(why, "A name cannot be empty."); return false; }
    if (name.size() > limit) {
        say(why, "That name is too long: a Macintosh name has at most " + std::to_string(limit) +
                     " characters.");
        return false;
    }
    if (name.find(':') != std::string::npos) {
        say(why, "A Macintosh name cannot contain a colon.");
        return false;
    }
    return true;
}

bool Volume::nameTaken(uint32_t folder, const std::string& name, uint32_t except) const {
    if (format_ == Format::HfsPlus) {
        const std::u16string key = plusUnicodeName(name, newNameEncoding_);
        for (const auto& [id, n] : nodes_)
            if (id != except && id != kRootFolderId && n.parent == folder &&
                plusCompareNames(plusKeyName(id), key, plusBinaryKeys_) == 0)
                return true;
        return false;
    }
    for (const auto& [id, n] : nodes_)
        if (id != except && id != kRootFolderId && n.parent == folder &&
            compareNames(n.name, name) == 0)
            return true;
    return false;
}

std::optional<uint32_t> Volume::createFile(uint32_t folder, const NewFile& file, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return std::nullopt; }
    if (unixFormat()) return unixCreate(folder, file.name, false, &file, why);
    if (format_ == Format::Mfs) return createMfsFile(folder, file, why);
    auto parent = nodes_.find(folder);
    if (parent == nodes_.end() || !parent->second.folder) { say(why, "No such folder."); return std::nullopt; }
    if (!nameUsable(file.name, kMaxNameBytes, why)) return std::nullopt;
    if (nameTaken(folder, file.name, 0)) {
        say(why, "An item named \"" + file.name + "\" is already in this folder.");
        return std::nullopt;
    }
    State before = save();
    const uint32_t id = nextCatalogId();
    std::vector<uint8_t> r(kFileRecordBytes, 0);
    r[kRecType] = kFileRecord;
    std::memcpy(&r[kFilUsrWds], file.finderInfo.data(), 16);
    std::memcpy(&r[kFilFndrInfo], file.extraFinderInfo.data(), 16);
    put32(&r[kFilFlNum], id);
    const uint32_t now = stamp();
    put32(&r[kFilCrDat], file.created ? file.created : now);
    put32(&r[kFilMdDat], file.modified ? file.modified : now);
    if (format_ == Format::HfsPlus) {
        nodes_[id] = CatalogNode{folder, file.name, false, std::move(r), newEncoding()};
        if (!plusWriteFork(id, kPlusDataType, file.data, why) ||
            !plusWriteFork(id, kPlusResourceType, file.resource, why)) {
            restore(std::move(before));
            return std::nullopt;
        }
        put32(&nodes_[folder].record[kDirMdDat], now);
        if (!commit(why)) {
            restore(std::move(before));
            return std::nullopt;
        }
        return id;
    }
    ExtentRecord data{}, rsrc{};
    uint32_t dataPhysical = 0, rsrcPhysical = 0;
    if (!writeFork(id, Fork::Data, file.data, &data, &dataPhysical, why) ||
        !writeFork(id, Fork::Resource, file.resource, &rsrc, &rsrcPhysical, why)) {
        restore(std::move(before));
        return std::nullopt;
    }
    // filStBlk and filRStBlk stay zero, as Apple's HFS writes them (the
    // books name them; Copland's catalog check refuses a record without)
    put32(&r[kFilLgLen], uint32_t(file.data.size()));
    put32(&r[kFilPyLen], dataPhysical);
    put32(&r[kFilRLgLen], uint32_t(file.resource.size()));
    put32(&r[kFilRPyLen], rsrcPhysical);
    putExtents(&r[kFilExtRec], data);
    putExtents(&r[kFilRExtRec], rsrc);
    nodes_[id] = CatalogNode{folder, file.name, false, std::move(r)};
    put32(&nodes_[folder].record[kDirMdDat], now);
    if (!commit(why)) {
        restore(std::move(before));
        return std::nullopt;
    }
    return id;
}

std::optional<uint32_t> Volume::createFolder(uint32_t folder, const std::string& name,
                                             std::string* why) {
    if (!writable_) { say(why, lockedReason()); return std::nullopt; }
    if (unixFormat()) return unixCreate(folder, name, true, nullptr, why);
    if (format_ == Format::Mfs) {
        mfsRefuses(kRootFolderId, "made", why);
        return std::nullopt;
    }
    auto parent = nodes_.find(folder);
    if (parent == nodes_.end() || !parent->second.folder) { say(why, "No such folder."); return std::nullopt; }
    if (!nameUsable(name, kMaxNameBytes, why)) return std::nullopt;
    if (nameTaken(folder, name, 0)) {
        say(why, "An item named \"" + name + "\" is already in this folder.");
        return std::nullopt;
    }
    State before = save();
    const uint32_t id = nextCatalogId();
    std::vector<uint8_t> r(kDirRecordBytes, 0);
    r[kRecType] = kDirRecord;
    put32(&r[kDirDirID], id);
    const uint32_t now = stamp();
    put32(&r[kDirCrDat], now);
    put32(&r[kDirMdDat], now);
    nodes_[id] = CatalogNode{folder, name, true, std::move(r), newEncoding()};
    put32(&nodes_[folder].record[kDirMdDat], now);
    if (!commit(why)) {
        restore(std::move(before));
        return std::nullopt;
    }
    return id;
}

bool Volume::remove(uint32_t id, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    if (unixFormat() && id != kRootFolderId) return unixRemove(id, why);
    if (id == kRootFolderId) { say(why, "The disk itself cannot be deleted."); return false; }
    auto it = nodes_.find(id);
    if (it == nodes_.end()) { say(why, "No such item."); return false; }
    if (format_ == Format::Mfs && mfsRefuses(id, "deleted", why)) return false;
    State before = save();
    std::vector<uint32_t> gone = descendants(id);
    gone.push_back(id);
    for (uint32_t g : gone) {
        const CatalogNode& n = nodes_.at(g);
        if (!n.folder && format_ == Format::Mfs) {
            releaseMfsChain(get16(n.record.data() + kFilStBlk));
            releaseMfsChain(get16(n.record.data() + kFilRStBlk));
            mfsOrder_.erase(std::remove(mfsOrder_.begin(), mfsOrder_.end(), g), mfsOrder_.end());
        } else if (!n.folder && format_ == Format::HfsPlus) {
            for (uint8_t type : {kPlusDataType, kPlusResourceType}) {
                auto f = plusForks_.find({g, type});
                if (f != plusForks_.end()) plusRelease(f->second.extents);
                plusForks_.erase({g, type});
            }
        } else if (!n.folder) {
            const uint8_t* r = n.record.data();
            releaseFork(g, Fork::Data, getExtents(r + kFilExtRec), get32(r + kFilPyLen));
            releaseFork(g, Fork::Resource, getExtents(r + kFilRExtRec), get32(r + kFilRPyLen));
        }
    }
    const uint32_t parent = it->second.parent;
    for (uint32_t g : gone) {
        nodes_.erase(g);
        plusRecords_.erase(g);
        plusNames_.erase(g);
    }
    if (auto p = nodes_.find(parent); p != nodes_.end()) put32(&p->second.record[kDirMdDat], stamp());
    // the volume header's finder info: the blessed folder, startup application,
    // open folders and mac os x's blessed folder; a vanished one is forgotten
    if (format_ == Format::HfsPlus)
        for (unsigned i : {0u, 1u, 2u, 3u, 5u}) {
            const uint32_t ref = get32(&plusHeader_[kVhFinderInfoAt + 4 * i]);
            if (ref && std::find(gone.begin(), gone.end(), ref) != gone.end())
                put32(&plusHeader_[kVhFinderInfoAt + 4 * i], 0);
            if (i == 0) plusBlessed_ = get32(&plusHeader_[kVhFinderInfoAt]);
        }
    // drFndrInfo[0] and [1]; a vanished one is forgotten
    for (unsigned i = 0; i < 2 && format_ == Format::Hfs; ++i) {
        const uint32_t ref = get32(&mdb_[kDrFndrInfo + 4 * i]);
        if (ref && std::find(gone.begin(), gone.end(), ref) != gone.end())
            put32(&mdb_[kDrFndrInfo + 4 * i], 0);
    }
    if (!commit(why)) {
        restore(std::move(before));
        return false;
    }
    return true;
}

bool Volume::rename(uint32_t id, const std::string& name, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    if (unixFormat()) return unixRename(id, name, why);
    auto it = nodes_.find(id);
    if (it == nodes_.end()) { say(why, "No such item."); return false; }
    if (format_ == Format::Mfs && mfsRefuses(id, "renamed", why)) return false;
    State before = save();
    if (id == kRootFolderId && format_ == Format::HfsPlus) {
        if (!nameUsable(name, kMaxVolumeNameBytes, why)) return false;
        name_ = name;
        it->second.name = name;
        it->second.textEncoding = newEncoding();
        plusNames_.erase(id);
    } else if (id == kRootFolderId) {
        if (!nameUsable(name, kMaxVolumeNameBytes, why)) return false;
        name_ = name;
        it->second.name = name;
        mdb_[kDrVN] = uint8_t(name.size());
        std::memset(&mdb_[kDrVN + 1], 0, kMaxVolumeNameBytes);
        std::memcpy(&mdb_[kDrVN + 1], name.data(), name.size());
    } else {
        if (!nameUsable(name, kMaxNameBytes, why)) return false;
        if (format_ == Format::Mfs ? mfsNameTaken(name, id) : nameTaken(it->second.parent, name, id)) {
            say(why, format_ == Format::Mfs
                         ? "A file named \"" + name + "\" is already on this disk."
                         : "An item named \"" + name + "\" is already in this folder.");
            return false;
        }
        it->second.name = name;
        if (format_ == Format::HfsPlus) {
            it->second.textEncoding = newEncoding();
            plusNames_.erase(id);
        }
    }
    if (!commit(why)) {
        restore(std::move(before));
        return false;
    }
    return true;
}

bool Volume::move(uint32_t id, uint32_t folder, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    if (unixFormat()) return unixMove(id, folder, why);
    auto it = nodes_.find(id);
    auto to = nodes_.find(folder);
    if (it == nodes_.end() || to == nodes_.end() || !to->second.folder) {
        say(why, "No such item.");
        return false;
    }
    if (id == kRootFolderId) { say(why, "The disk itself cannot be moved."); return false; }
    if (it->second.parent == folder) return true;
    if (format_ == Format::Mfs) {
        // mfs: a file's folder is its fdFldr (II-84)
        if (mfsRefuses(id, "moved", why)) return false;
        State before = save();
        it->second.parent = folder;
        put16(&it->second.record[kFilUsrWds + 14], mfsFolderNumber(folder));
        if (!commit(why)) {
            restore(std::move(before));
            return false;
        }
        return true;
    }
    if (id == folder) { say(why, "A folder cannot go inside itself."); return false; }
    if (it->second.folder) {
        const auto inside = descendants(id);
        if (std::find(inside.begin(), inside.end(), folder) != inside.end()) {
            say(why, "A folder cannot go inside itself.");
            return false;
        }
    }
    if (nameTaken(folder, it->second.name, id)) {
        say(why, "An item named \"" + it->second.name + "\" is already in that folder.");
        return false;
    }
    State before = save();
    const uint32_t now = stamp();
    put32(&nodes_[it->second.parent].record[kDirMdDat], now);
    put32(&nodes_[folder].record[kDirMdDat], now);
    it->second.parent = folder;
    if (!commit(why)) {
        restore(std::move(before));
        return false;
    }
    return true;
}

bool Volume::setFinderInfo(uint32_t id, const std::array<uint8_t, 16>& info, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    if (unixFormat()) return unixSetFinderInfo(id, info, why);
    auto it = nodes_.find(id);
    if (it == nodes_.end()) { say(why, "No such item."); return false; }
    if (format_ == Format::Mfs && mfsRefuses(id, "changed", why)) return false;
    State before = save();
    std::memcpy(&it->second.record[it->second.folder ? unsigned(kDirUsrInfo) : unsigned(kFilUsrWds)], info.data(), 16);
    // mfs fdFldr follows the volume, not the caller
    if (format_ == Format::Mfs && it->second.parent != kRootParentId)
        put16(&it->second.record[kFilUsrWds + 14], mfsFolderNumber(it->second.parent));
    if (!commit(why)) {
        restore(std::move(before));
        return false;
    }
    return true;
}

bool Volume::setExtraFinderInfo(uint32_t id, const std::array<uint8_t, 16>& info, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    auto it = nodes_.find(id);
    if ((format_ != Format::Hfs && format_ != Format::HfsPlus) || it == nodes_.end()) {
        say(why, "The item's extended Finder information cannot be changed here.");
        return false;
    }
    State before = save();
    std::memcpy(&it->second.record[it->second.folder ? unsigned(kDirFndrInfo) : unsigned(kFilFndrInfo)], info.data(), 16);
    if (!commit(why)) {
        restore(std::move(before));
        return false;
    }
    return true;
}

bool Volume::rewriteFork(uint32_t id, Fork fork, const std::vector<uint8_t>& bytes, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    auto it = nodes_.find(id);
    if (format_ == Format::HfsPlus && it != nodes_.end() && !it->second.folder) {
        State before = save();
        if (!plusWriteFork(id, fork == Fork::Data ? kPlusDataType : kPlusResourceType, bytes, why) ||
            !commit(why)) {
            restore(std::move(before));
            return false;
        }
        return true;
    }
    if (format_ != Format::Hfs || it == nodes_.end() || it->second.folder) {
        say(why, "The file cannot be changed here.");
        return false;
    }
    const uint8_t* r = it->second.record.data();
    const bool data = fork == Fork::Data;
    const uint32_t length = get32(r + (data ? kFilLgLen : kFilRLgLen));
    const uint32_t physical = get32(r + (data ? kFilPyLen : kFilRPyLen));
    if (bytes.size() != length) {
        // a new length: the fork's blocks given back and the bytes laid down afresh
        State before = save();
        std::vector<uint8_t>& rec = it->second.record;
        releaseFork(id, fork, getExtents(r + (data ? kFilExtRec : kFilRExtRec)), physical);
        ExtentRecord first{};
        uint32_t newPhysical = 0;
        if (!writeFork(id, fork, bytes, &first, &newPhysical, why)) {
            restore(std::move(before));
            return false;
        }
        put16(&rec[data ? kFilStBlk : kFilRStBlk], first[0].start);
        put32(&rec[data ? kFilLgLen : kFilRLgLen], uint32_t(bytes.size()));
        put32(&rec[data ? kFilPyLen : kFilRPyLen], newPhysical);
        putExtents(&rec[data ? kFilExtRec : kFilRExtRec], first);
        if (!commit(why)) {
            restore(std::move(before));
            return false;
        }
        return true;
    }
    size_t from = 0;
    for (const Extent& e : forkExtents(id, fork, getExtents(r + (data ? kFilExtRec : kFilRExtRec)), physical))
        for (uint32_t b = 0; b < e.count && from < bytes.size(); ++b, from += blockBytes_)
            std::memcpy(at(blockOffset(uint32_t(e.start) + b)), bytes.data() + from,
                        std::min<size_t>(blockBytes_, bytes.size() - from));
    return true;
}

bool Volume::setLocked(uint32_t id, bool locked, std::string* why) {
    if (!writable_) { say(why, lockedReason()); return false; }
    if (unixFormat()) {
        say(why, "A file on an A/UX volume cannot be locked; A/UX keeps no such flag.");
        return false;
    }
    auto it = nodes_.find(id);
    if (it == nodes_.end() || it->second.folder) { say(why, "Only a file can be locked."); return false; }
    State before = save();
    uint8_t& flags = it->second.record[kFilFlags];
    flags = locked ? uint8_t(flags | kFileLocked) : uint8_t(flags & ~kFileLocked);
    if (!commit(why)) {
        restore(std::move(before));
        return false;
    }
    return true;
}

// --- writing the structures ---

namespace {

// leaves in key order, index levels above
struct BuiltTree {
    std::vector<Node> nodes;  // [0] is the header placeholder
    uint32_t depth = 0, root = 0, firstLeaf = 0, lastLeaf = 0, records = 0;
};

BuiltTree buildTree(const std::vector<std::vector<uint8_t>>& records, unsigned maxKeyLength) {
    BuiltTree t;
    t.nodes.emplace_back();  // the header, filled in later
    t.records = uint32_t(records.size());
    if (records.empty()) return t;
    std::vector<uint32_t> level;
    std::vector<std::vector<uint8_t>> firstKeys;
    Node cur;
    cur.type = kLeafNode;
    cur.height = 1;
    auto flush = [&](Node& n, std::vector<uint32_t>& into) {
        into.push_back(uint32_t(t.nodes.size()));
        t.nodes.push_back(n);
        n.records.clear();
    };
    for (const auto& r : records) {
        if (!cur.fits(r)) flush(cur, level);
        if (cur.records.empty()) {
            // index keys padded to the maximum length
            std::vector<uint8_t> k(1 + maxKeyLength, 0);
            const unsigned keyLength = std::min<unsigned>(r[0], maxKeyLength);
            std::memcpy(&k[1], &r[1], keyLength);
            k[0] = uint8_t(maxKeyLength);
            firstKeys.push_back(std::move(k));
        }
        cur.records.push_back(r);
    }
    flush(cur, level);
    for (size_t i = 0; i < level.size(); ++i) {
        t.nodes[level[i]].forward = i + 1 < level.size() ? level[i + 1] : 0;
        t.nodes[level[i]].backward = i ? level[i - 1] : 0;
    }
    t.firstLeaf = level.front();
    t.lastLeaf = level.back();
    t.depth = 1;
    uint8_t height = 1;
    while (level.size() > 1) {
        ++height;
        std::vector<uint32_t> up;
        std::vector<std::vector<uint8_t>> upKeys;
        Node idx;
        idx.type = kIndexNode;
        idx.height = height;
        for (size_t i = 0; i < level.size(); ++i) {
            std::vector<uint8_t> rec = firstKeys[i];
            rec.resize(rec.size() + 4);
            put32(&rec[rec.size() - 4], level[i]);
            if (!idx.fits(rec)) flush(idx, up);
            if (idx.records.empty()) upKeys.push_back(firstKeys[i]);
            idx.records.push_back(std::move(rec));
        }
        flush(idx, up);
        for (size_t i = 0; i < up.size(); ++i) {
            t.nodes[up[i]].forward = i + 1 < up.size() ? up[i + 1] : 0;
            t.nodes[up[i]].backward = i ? up[i - 1] : 0;
        }
        level = std::move(up);
        firstKeys = std::move(upKeys);
        ++t.depth;
    }
    t.root = level.front();
    return t;
}

uint32_t mapNodesFor(uint32_t totalNodes) {
    const uint32_t inHeader = kHeaderMapBytes * 8;   // 2048
    if (totalNodes <= inHeader) return 0;
    return (totalNodes - inHeader + kMapNodeBytes * 8 - 1) / (kMapNodeBytes * 8);
}

}  // namespace

bool Volume::writeTree(const std::vector<std::vector<uint8_t>>& records, uint32_t fileId,
                       unsigned maxKeyLength, unsigned sizeField, unsigned extentsField,
                       unsigned clumpField, std::vector<PendingWrite>* writes, std::string* why) {
    BuiltTree t = buildTree(records, maxKeyLength);
    uint32_t size = get32(&mdb_[sizeField]);
    std::vector<Extent> list =
        forkExtents(fileId, Fork::Data, getExtents(&mdb_[extentsField]), size);
    auto totalNodes = [&] { return size / uint32_t(kNodeBytes); };
    // grow by the clump until the nodes and map fit
    while (uint32_t(t.nodes.size()) + mapNodesFor(totalNodes()) > totalNodes()) {
        uint32_t clump = get32(&mdb_[clumpField]);
        if (clump < blockBytes_) clump = blockBytes_ * 4;
        const uint32_t blocks = (clump + blockBytes_ - 1) / blockBytes_;
        bool grown = false;
        if (!list.empty()) {
            Extent& last = list.back();
            const uint32_t end = uint32_t(last.start) + last.count;
            bool free = end + blocks <= allocationBlocks_ && last.count + blocks <= 0xFFFF;
            for (uint32_t i = 0; free && i < blocks; ++i) free = !used(end + i);
            if (free) {
                for (uint32_t i = 0; i < blocks; ++i) setUsed(end + i, true);
                last.count = uint16_t(last.count + blocks);
                grown = true;
            }
        }
        if (!grown) {
            if (list.size() >= 3 && fileId == kExtentsFileId) {
                say(why, "The disk's extents file is full and cannot grow any further.");
                return false;
            }
            auto got = allocate(blocks);
            if (!got) {
                say(why, "There is not enough room on the disk.");
                return false;
            }
            list.insert(list.end(), got->begin(), got->end());
        }
        size += blocks * blockBytes_;
    }
    ExtentRecord ext{};
    for (size_t i = 0; i < list.size() && i < 3; ++i) ext[i] = list[i];
    for (auto it = overflow_.begin(); it != overflow_.end();) {
        if (it->first.file == fileId) it = overflow_.erase(it);
        else ++it;
    }
    uint32_t before = 0;
    for (size_t i = 0; i < list.size() && i < 3; ++i) before += list[i].count;
    for (size_t i = 3; i < list.size(); i += 3) {
        ExtentRecord r{};
        uint32_t inRecord = 0;
        for (size_t k = 0; k < 3 && i + k < list.size(); ++k) {
            r[k] = list[i + k];
            inRecord += r[k].count;
        }
        overflow_[ExtentKey{fileId, uint8_t(Fork::Data), uint16_t(before)}] = r;
        before += inRecord;
    }
    const uint32_t total = totalNodes();
    const uint32_t maps = mapNodesFor(total);
    std::vector<uint32_t> mapNumbers;
    for (uint32_t i = 0; i < maps; ++i) {
        mapNumbers.push_back(uint32_t(t.nodes.size()));
        Node m;
        m.type = kMapNode;
        t.nodes.push_back(m);
    }
    const uint32_t usedNodes = uint32_t(t.nodes.size());
    std::vector<uint8_t> bits((total + 7) / 8, 0);
    for (uint32_t n = 0; n < usedNodes; ++n) bits[n / 8] |= uint8_t(0x80u >> (n % 8));

    Node header;
    header.type = kHeaderNode;
    header.forward = maps ? mapNumbers[0] : 0;
    std::vector<uint8_t> h(kHeaderRecordBytes, 0);
    put16(&h[0], uint16_t(t.depth));
    put32(&h[2], t.root);
    put32(&h[6], t.records);
    put32(&h[10], t.firstLeaf);
    put32(&h[14], t.lastLeaf);
    put16(&h[18], uint16_t(kNodeBytes));
    put16(&h[20], uint16_t(maxKeyLength));
    put32(&h[22], total);
    put32(&h[26], total - usedNodes);
    header.records.push_back(h);
    header.records.emplace_back(kHeaderUserBytes, 0);
    std::vector<uint8_t> map(kHeaderMapBytes, 0);
    std::memcpy(map.data(), bits.data(), std::min<size_t>(bits.size(), kHeaderMapBytes));
    header.records.push_back(map);
    t.nodes[0] = header;
    for (uint32_t i = 0; i < maps; ++i) {
        Node& m = t.nodes[mapNumbers[i]];
        m.forward = i + 1 < maps ? mapNumbers[i + 1] : 0;
        std::vector<uint8_t> part(kMapNodeBytes, 0);
        const size_t from = kHeaderMapBytes + size_t(i) * kMapNodeBytes;
        if (from < bits.size())
            std::memcpy(part.data(), bits.data() + from, std::min<size_t>(kMapNodeBytes, bits.size() - from));
        m.records.push_back(part);
    }

    // every node written, unused ones zero
    std::vector<size_t> nodeOffsets;
    for (const Extent& e : list)
        for (uint32_t b = 0; b < e.count; ++b)
            for (uint32_t k = 0; k < blockBytes_ / kNodeBytes; ++k)
                nodeOffsets.push_back(blockOffset(uint32_t(e.start) + b) + k * kNodeBytes);
    for (uint32_t n = 0; n < total && n < nodeOffsets.size(); ++n)
        writes->push_back({nodeOffsets[n], n < t.nodes.size() ? t.nodes[n].pack()
                                                               : std::vector<uint8_t>(kNodeBytes, 0)});
    put32(&mdb_[sizeField], size);
    putExtents(&mdb_[extentsField], ext);
    return true;
}

// --- b*-trees held in a file ---

std::vector<std::vector<uint8_t>> treeLeafRecords(const std::vector<uint8_t>& file) {
    std::vector<std::vector<uint8_t>> out;
    if (file.size() < kNodeBytes || file[8] != kHeaderNode) return out;
    const uint8_t* h = &file[kNodeDescriptorBytes];
    if (get16(h + 18) != kNodeBytes) return out;
    const size_t nodes = file.size() / kNodeBytes;
    std::set<uint32_t> seen;
    for (uint32_t n = get32(h + 10); n && n < nodes && seen.insert(n).second;) {
        const uint8_t* d = &file[size_t(n) * kNodeBytes];
        if (d[8] != kLeafNode) break;
        const unsigned count = get16(d + 10);
        for (unsigned i = 0; i < count; ++i) {
            const unsigned from = get16(d + kNodeBytes - 2 * (i + 1));
            const unsigned to = get16(d + kNodeBytes - 2 * (i + 2));
            if (from < kNodeDescriptorBytes || to <= from || to > kNodeBytes) return {};
            out.emplace_back(d + from, d + to);
        }
        n = get32(d);
    }
    return out;
}

std::optional<std::vector<uint8_t>> rebuildTreeFile(const std::vector<uint8_t>& file,
                                                    const std::vector<std::vector<uint8_t>>& records) {
    if (file.size() < kNodeBytes || file[8] != kHeaderNode) return std::nullopt;
    const uint8_t* old = &file[kNodeDescriptorBytes];
    const unsigned maxKeyLength = get16(old + 20);
    const uint32_t total = uint32_t(file.size() / kNodeBytes);
    // the header's own map only: 2048 nodes, a megabyte
    if (get16(old + 18) != kNodeBytes || total > kHeaderMapBytes * 8) return std::nullopt;
    BuiltTree t = buildTree(records, maxKeyLength);
    const uint32_t usedNodes = uint32_t(t.nodes.size());
    if (usedNodes > total) return std::nullopt;
    Node header;
    header.type = kHeaderNode;
    std::vector<uint8_t> h(old, old + kHeaderRecordBytes);  // clump size and attributes kept
    put16(&h[0], uint16_t(t.depth));
    put32(&h[2], t.root);
    put32(&h[6], t.records);
    put32(&h[10], t.firstLeaf);
    put32(&h[14], t.lastLeaf);
    put32(&h[22], total);
    put32(&h[26], total - usedNodes);
    header.records.push_back(h);
    header.records.emplace_back(old + kHeaderRecordBytes, old + kHeaderRecordBytes + kHeaderUserBytes);
    std::vector<uint8_t> map(kHeaderMapBytes, 0);
    for (uint32_t n = 0; n < usedNodes; ++n) map[n / 8] |= uint8_t(0x80u >> (n % 8));
    header.records.push_back(map);
    t.nodes[0] = header;
    std::vector<uint8_t> out(file.size(), 0);
    for (uint32_t n = 0; n < usedNodes; ++n) {
        const auto b = t.nodes[n].pack();
        std::memcpy(&out[size_t(n) * kNodeBytes], b.data(), kNodeBytes);
    }
    return out;
}

bool Volume::commit(std::string* why) {
    if (format_ == Format::Mfs) return commitMfs(why);
    if (format_ == Format::HfsPlus) return commitPlus(why);
    // a record for every item, threads for folders and flagged files
    struct Keyed {
        uint32_t parent;
        std::string name;
        std::vector<uint8_t> bytes;
    };
    std::vector<Keyed> keyed;
    std::map<uint32_t, uint16_t> valence;
    uint32_t files = 0, folders = 0, rootFiles = 0, rootFolders = 0;
    for (const auto& [id, n] : nodes_)
        if (id != kRootFolderId) ++valence[n.parent];
    for (auto& [id, n] : nodes_) {
        if (n.folder) {
            put16(&n.record[kDirVal], valence[id]);
            if (id != kRootFolderId) {
                ++folders;
                rootFolders += n.parent == kRootFolderId;
            }
        } else {
            ++files;
            rootFiles += n.parent == kRootFolderId;
        }
        const std::string& name = id == kRootFolderId ? name_ : n.name;
        Keyed rec{n.parent, name, catalogKey(n.parent, name)};
        rec.bytes.insert(rec.bytes.end(), n.record.begin(), n.record.end());
        keyed.push_back(std::move(rec));
        const bool thread = n.folder || (n.record[kFilFlags] & kFileHasThread);
        if (thread) {
            Keyed th{id, std::string(), catalogKey(id, std::string())};
            const auto body = threadRecord(n.folder ? kDirThread : kFileThread, n.parent, name);
            th.bytes.insert(th.bytes.end(), body.begin(), body.end());
            keyed.push_back(std::move(th));
        }
    }
    std::sort(keyed.begin(), keyed.end(), [](const Keyed& a, const Keyed& b) {
        if (a.parent != b.parent) return a.parent < b.parent;
        return compareNames(a.name, b.name) < 0;
    });
    std::vector<std::vector<uint8_t>> catalog;
    for (auto& k : keyed) catalog.push_back(std::move(k.bytes));

    // plan both trees before writing anything
    std::vector<PendingWrite> writes;
    if (!writeTree(catalog, kCatalogFileId, kCatalogMaxKeyLength, kDrCTFlSize, kDrCTExtRec,
                   kDrCTClpSiz, &writes, why))
        return false;
    std::vector<std::vector<uint8_t>> extents;
    for (const auto& [key, rec] : overflow_) {
        std::vector<uint8_t> r(8 + 12, 0);
        r[0] = uint8_t(kExtentsMaxKeyLength);
        r[1] = key.fork;
        put32(&r[2], key.file);
        put16(&r[6], key.firstBlock);
        putExtents(&r[8], rec);
        extents.push_back(std::move(r));
    }

    if (!writeTree(extents, kExtentsFileId, kExtentsMaxKeyLength, kDrXTFlSize, kDrXTExtRec,
                   kDrXTClpSiz, &writes, why))
        return false;
    for (const PendingWrite& w : writes) std::memcpy(at(w.offset), w.bytes.data(), w.bytes.size());

    uint32_t freeBlocks = 0;
    for (uint32_t b = 0; b < allocationBlocks_; ++b) freeBlocks += !used(b);
    uint8_t* m = mdb_.data();
    put32(m + kDrLsMod, macNow());
    put16(m + kDrNmFls, uint16_t(rootFiles));
    put16(m + kDrNmRtDirs, uint16_t(rootFolders));
    put32(m + kDrFilCnt, files);
    put32(m + kDrDirCnt, folders);
    put16(m + kDrFreeBks, uint16_t(freeBlocks));
    put32(m + kDrWrCnt, get32(m + kDrWrCnt) + 1);
    std::memcpy(at(size_t(bitmapSector_) * kSectorBytes), bitmap_.data(), bitmap_.size());
    std::memcpy(at(kMdbOffset), mdb_.data(), kSectorBytes);
    // the alternate mdb, next-to-last block
    std::memcpy(at(length_ - 2 * kSectorBytes), mdb_.data(), kSectorBytes);
    return true;
}

// --- a new volume ---

bool Volume::initialize(std::vector<uint8_t>* image, size_t offset, size_t length,
                        const std::string& name, std::string* why) {
    // the layout apple's initialised volumes have
    if (!image || offset + length > image->size()) { say(why, "No disk."); return false; }
    const uint32_t sectors = uint32_t(length / kSectorBytes);
    if (sectors < 64) { say(why, "The disk is too small."); return false; }
    if (name.empty() || name.size() > kMaxVolumeNameBytes || name.find(':') != std::string::npos) {
        say(why, "A disk's name has 1 to 27 characters and no colon.");
        return false;
    }
    const uint32_t perBlock = (sectors + 65534) / 65535;  // sectors per block
    const uint32_t blockBytes = perBlock * uint32_t(kSectorBytes);
    uint32_t bitmapSectors = 1, blocks = 0;
    for (int pass = 0; pass < 3; ++pass) {
        blocks = (sectors - 3 - bitmapSectors - 2) / perBlock;
        bitmapSectors = (blocks + 4095) / 4096;
    }
    const uint32_t treeBlocks = std::max<uint32_t>(sectors / 128 / perBlock, 1);
    std::fill(image->begin() + offset, image->begin() + offset + length, 0);
    uint8_t* m = image->data() + offset + kMdbOffset;
    const uint32_t now = macNow();
    put16(m + kDrSigWord, kHfsSignature);
    put32(m + kDrCrDate, now);
    put32(m + kDrLsMod, now);
    put16(m + kDrAtrb, kAtrbUnmounted);
    put16(m + kDrVBMSt, 3);
    put16(m + kDrNmAlBlks, uint16_t(blocks));
    put32(m + kDrAlBlkSiz, blockBytes);
    put32(m + kDrClpSiz, blockBytes * 4);
    put16(m + kDrAlBlSt, uint16_t(3 + bitmapSectors));
    put32(m + kDrNxtCNID, kFirstUserId);
    m[kDrVN] = uint8_t(name.size());
    std::memcpy(m + kDrVN + 1, name.data(), name.size());
    put32(m + kDrXTClpSiz, treeBlocks * blockBytes);
    put32(m + kDrCTClpSiz, treeBlocks * blockBytes);
    put32(m + kDrXTFlSize, treeBlocks * blockBytes);
    put16(m + kDrXTExtRec, 0);
    put16(m + kDrXTExtRec + 2, uint16_t(treeBlocks));
    put32(m + kDrCTFlSize, treeBlocks * blockBytes);
    put16(m + kDrCTExtRec, uint16_t(treeBlocks));
    put16(m + kDrCTExtRec + 2, uint16_t(treeBlocks));
    uint8_t* bitmap = image->data() + offset + 3 * kSectorBytes;
    for (uint32_t b = 0; b < 2 * treeBlocks; ++b) bitmap[b / 8] |= uint8_t(0x80u >> (b % 8));
    put16(m + kDrFreeBks, uint16_t(blocks - 2 * treeBlocks));

    // the root folder, then an ordinary commit
    Volume vol;
    vol.image_ = image;
    vol.offset_ = offset;
    vol.length_ = length;
    vol.mdb_.assign(m, m + kSectorBytes);
    vol.name_ = name;
    vol.blockBytes_ = blockBytes;
    vol.allocationBlocks_ = blocks;
    vol.firstBlockSector_ = uint16_t(3 + bitmapSectors);
    vol.bitmapSector_ = 3;
    vol.bitmap_.assign(bitmap, bitmap + (blocks + 7) / 8);
    std::vector<uint8_t> root(kDirRecordBytes, 0);
    root[kRecType] = kDirRecord;
    put32(&root[kDirDirID], kRootFolderId);
    put32(&root[kDirCrDat], now);
    put32(&root[kDirMdDat], now);
    vol.nodes_[kRootFolderId] = CatalogNode{kRootParentId, name, true, std::move(root)};
    if (!vol.commit(why)) return false;
    // a fresh volume has no writes
    put32(image->data() + offset + kMdbOffset + kDrWrCnt, 0);
    std::memcpy(image->data() + offset + length - 2 * kSectorBytes,
                image->data() + offset + kMdbOffset, kSectorBytes);
    return true;
}

// --- checking ---

std::vector<std::string> Volume::verify(LostBlocks lost) const {
    if (format_ == Format::Mfs) return verifyMfs(lost);
    if (unixFormat()) return unixVerify();
    if (format_ == Format::HfsPlus) return verifyPlus(lost);
    std::vector<std::string> problems;
    auto problem = [&](const std::string& s) { if (problems.size() < 50) problems.push_back(s); };

    // read back from the image afresh
    std::vector<uint8_t> copy(at(0), at(0) + length_);
    std::string why;
    auto fresh = open(&copy, 0, length_, &why);
    if (!fresh) return {"does not open: " + why};
    const Volume& v = *fresh;
    const uint8_t* m = v.mdb_.data();

    // the leaves in key order
    {
        const uint32_t size = get32(m + kDrCTFlSize);
        const std::vector<uint8_t> tree = v.readExtents(
            v.forkExtents(kCatalogFileId, Fork::Data, getExtents(m + kDrCTExtRec), size), size);
        const uint8_t* hdr = tree.data() + kNodeDescriptorBytes;
        uint32_t node = get32(hdr + 10), count = 0;
        bool havePrev = false;
        uint32_t prevParent = 0;
        std::string prevName;
        std::set<uint32_t> threads;
        while (node) {
            const uint8_t* n = tree.data() + size_t(node) * kNodeBytes;
            for (unsigned i = 0; i < get16(n + 10); ++i) {
                const uint8_t* r = n + get16(n + kNodeBytes - 2 * (i + 1));
                const uint32_t parent = get32(r + 2);
                const std::string name(reinterpret_cast<const char*>(r + 7), r[6]);
                if (havePrev && (parent < prevParent ||
                                 (parent == prevParent && compareNames(prevName, name) >= 0)))
                    problem("catalog out of order at \"" + name + "\"");
                size_t data = 1 + r[0];
                data += data & 1;
                if (r[data] == kDirThread || r[data] == kFileThread) threads.insert(parent);
                havePrev = true;
                prevParent = parent;
                prevName = name;
                ++count;
            }
            node = get32(n);
        }
        if (count != get32(hdr + 2 + 4)) problem("catalog header counts the wrong number of records");
        for (const auto& [id, n] : v.nodes_)
            if (n.folder && !threads.count(id)) problem("folder " + std::to_string(id) + " has no thread");
    }

    // counts
    std::map<uint32_t, uint16_t> valence;
    uint32_t files = 0, folders = 0, rootFiles = 0, rootFolders = 0;
    for (const auto& [id, n] : v.nodes_) {
        if (id == kRootFolderId) continue;
        ++valence[n.parent];
        if (!v.nodes_.count(n.parent) || !v.nodes_.at(n.parent).folder)
            problem("\"" + n.name + "\" is in a folder that does not exist");
        if (n.folder) { ++folders; rootFolders += n.parent == kRootFolderId; }
        else { ++files; rootFiles += n.parent == kRootFolderId; }
    }
    for (const auto& [id, n] : v.nodes_)
        if (n.folder && get16(n.record.data() + kDirVal) != valence[id])
            problem("folder \"" + n.name + "\" has the wrong valence");
    if (get16(m + kDrNmFls) != rootFiles) problem("drNmFls is wrong");
    if (get16(m + kDrNmRtDirs) != rootFolders) problem("drNmRtDirs is wrong");
    if (get32(m + kDrFilCnt) != files) problem("drFilCnt is wrong");
    if (get32(m + kDrDirCnt) != folders) problem("drDirCnt is wrong");
    if (get32(m + kDrNxtCNID) <= (v.nodes_.empty() ? 0 : v.nodes_.rbegin()->first))
        problem("drNxtCNID is not past every catalog ID");

    // each block in at most one fork; the bitmap exact
    std::vector<uint32_t> owner(v.allocationBlocks_, 0);
    auto claim = [&](const std::vector<Extent>& list, uint32_t who) {
        for (const Extent& e : list)
            for (uint32_t b = 0; b < e.count; ++b) {
                const uint32_t blk = uint32_t(e.start) + b;
                if (blk >= v.allocationBlocks_) { problem("an extent runs off the volume"); return; }
                if (owner[blk]) problem("block " + std::to_string(blk) + " belongs to two forks");
                owner[blk] = who;
            }
    };
    auto treeExtents = [&](unsigned field) {
        std::vector<Extent> l;
        for (const Extent& e : getExtents(m + field)) if (e.count) l.push_back(e);
        return l;
    };
    claim(treeExtents(kDrXTExtRec), kExtentsFileId);
    claim(v.forkExtents(kCatalogFileId, Fork::Data, getExtents(m + kDrCTExtRec),
                        get32(m + kDrCTFlSize)),
          kCatalogFileId);
    for (const auto& [key, rec] : v.overflow_)
        if (key.file == kBadBlocksFileId) claim(std::vector<Extent>(rec.begin(), rec.end()), kBadBlocksFileId);
    for (const auto& [id, n] : v.nodes_) {
        if (n.folder) continue;
        const uint8_t* r = n.record.data();
        for (int f = 0; f < 2; ++f) {
            const Fork fork = f ? Fork::Resource : Fork::Data;
            const uint32_t physical = get32(r + (f ? kFilRPyLen : kFilPyLen));
            const uint32_t logical = get32(r + (f ? kFilRLgLen : kFilLgLen));
            const auto list = v.forkExtents(id, fork, getExtents(r + (f ? kFilRExtRec : kFilExtRec)), physical);
            uint32_t blocks = 0;
            for (const Extent& e : list) blocks += e.count;
            if (uint64_t(blocks) * v.blockBytes_ < physical) problem("\"" + n.name + "\" is missing extents");
            if (logical > physical) problem("\"" + n.name + "\" is longer than its blocks");
            claim(list, id);
        }
    }
    // the unmounted bit says only how the last mount ended; mounting does
    // not reclaim lost blocks, so it cannot excuse them
    uint32_t freeBlocks = 0;
    for (uint32_t b = 0; b < v.allocationBlocks_; ++b) {
        freeBlocks += !v.used(b);
        if (owner[b] && !v.used(b))
            problem("block " + std::to_string(b) + " belongs to a file and is marked free");
        if (!owner[b] && v.used(b) && lost == LostBlocks::Problem)
            problem("block " + std::to_string(b) + " is marked used and belongs to nothing");
    }
    if (get16(m + kDrFreeBks) != freeBlocks) problem("drFreeBks is wrong");
    // the alternate mdb is often older; not compared
    return problems;
}

// --- mfs ---
// the 400K flat file system (IM II-119 to II-123)
// folders are the finder's FOBJ resources in the desktop file
// files move by fdFldr; folders are not made, renamed or deleted

namespace {

// volume information (II-121)
enum : unsigned {
    kMfsNmFls = 12, kMfsDirSt = 14, kMfsBlLen = 16, kMfsNmAlBlks = 18, kMfsAlBlkSiz = 20,
    kMfsAlBlSt = 28, kMfsNxtFNum = 30, kMfsFreeBks = 34, kMfsVN = 36, kMfsMapStart = 64,
};
constexpr size_t kMfsMdbBytes = 2 * kSectorBytes;  // "always occupies two blocks"
constexpr size_t kMfsMaxVolumeNameBytes = 27;  // the MDB's 64 bytes end after drVN
// a file directory entry (II-123)
enum : unsigned {
    kFlFlags = 0, kFlTyp = 1, kFlUsrWds = 2, kFlFlNum = 18, kFlStBlk = 22, kFlLgLen = 24,
    kFlPyLen = 28, kFlRStBlk = 32, kFlRLgLen = 34, kFlRPyLen = 38, kFlCrDat = 42, kFlMdDat = 46,
    kFlNam = 50, kMfsEntryBytes = 51,  // 51 bytes plus one per character
};
constexpr uint8_t kFlInUse = 0x80, kFlLocked = 0x01;  // bit 7 in use, bit 0 locked
constexpr uint16_t kMfsUnused = 0, kMfsLast = 1, kMfsDirectoryBlock = 0xFFF;
// fdFldr values (II-84)
constexpr int16_t kFldrTrash = -3;
// mfs ids: files from 16, folders in their own range
constexpr uint32_t kMfsFolderIds = 0x00100000;
// the FOBJ kind word for a folder
constexpr uint16_t kFobjFolder = 8;

}  // namespace

size_t Volume::mfsBlockOffset(uint32_t block) const {
    return size_t(firstBlockSector_) * kSectorBytes + size_t(block - 2) * blockBytes_;
}

std::vector<uint8_t> Volume::readMfsChain(uint16_t first, uint32_t length) const {
    std::vector<uint8_t> out;
    out.reserve(length);
    std::set<uint16_t> seen;
    for (uint16_t b = first; b >= 2 && size_t(b - 2) < mfsMap_.size() && out.size() < length;
         b = mfsMap_[b - 2]) {
        if (!seen.insert(b).second) break;
        const size_t from = mfsBlockOffset(b);
        if (from + blockBytes_ > length_) break;
        const size_t take = std::min<size_t>(blockBytes_, length - out.size());
        out.insert(out.end(), at(from), at(from) + take);
    }
    return out;
}

void Volume::releaseMfsChain(uint16_t first) {
    std::set<uint16_t> seen;
    for (uint16_t b = first; b >= 2 && size_t(b - 2) < mfsMap_.size() && seen.insert(b).second;) {
        const uint16_t next = mfsMap_[b - 2];
        mfsMap_[b - 2] = kMfsUnused;
        if (next == kMfsLast || next == kMfsUnused || next == kMfsDirectoryBlock) break;
        b = next;
    }
}

std::optional<uint16_t> Volume::writeMfsChain(const std::vector<uint8_t>& bytes, uint32_t* physical,
                                              std::string* why) {
    *physical = 0;
    if (bytes.empty()) return uint16_t(0);  // "0 if the ... fork doesn't exist"
    const size_t blocks = (bytes.size() + blockBytes_ - 1) / blockBytes_;
    // one run if possible, else free blocks in order
    std::vector<uint16_t> chosen;
    for (size_t i = 0; i < mfsMap_.size() && chosen.size() < blocks; ++i) {
        if (mfsMap_[i] != kMfsUnused) { chosen.clear(); continue; }
        chosen.push_back(uint16_t(i + 2));
    }
    if (chosen.size() < blocks) {
        chosen.clear();
        for (size_t i = 0; i < mfsMap_.size() && chosen.size() < blocks; ++i)
            if (mfsMap_[i] == kMfsUnused) chosen.push_back(uint16_t(i + 2));
    }
    if (chosen.size() < blocks) {
        say(why, "There is not enough room on the disk.");
        return std::nullopt;
    }
    for (size_t k = 0; k < chosen.size(); ++k) {
        mfsMap_[chosen[k] - 2] = k + 1 < chosen.size() ? chosen[k + 1] : kMfsLast;
        uint8_t* to = at(mfsBlockOffset(chosen[k]));
        const size_t from = k * blockBytes_;
        const size_t take = std::min<size_t>(blockBytes_, bytes.size() - from);
        std::memset(to, 0, blockBytes_);
        std::memcpy(to, bytes.data() + from, take);
    }
    *physical = uint32_t(blocks * blockBytes_);
    return chosen.front();
}

uint16_t Volume::mfsFolderNumber(uint32_t folder) const {
    return folder == kRootFolderId ? 0 : uint16_t(folder - kMfsFolderIds);
}

bool Volume::mfsNameTaken(const std::string& name, uint32_t except) const {
    // one directory: names are the volume's
    for (const auto& [id, n] : nodes_)
        if (id != except && !n.folder && compareNames(n.name, name) == 0) return true;
    return false;
}

bool Volume::mfsRefuses(uint32_t id, const char* what, std::string* why) const {
    auto it = nodes_.find(id);
    const bool folder = id != kRootFolderId && it != nodes_.end() && it->second.folder;
    if (!folder && std::string(what) != "made") return false;
    say(why, std::string("On a 400K (MFS) disk a folder is kept by the Finder in its Desktop file, "
                         "and the Disk Browser cannot have it ") + what +
                 ". Files can be added, moved between folders, renamed and deleted.");
    return true;
}

bool Volume::loadMfs(std::string* why) {
    mdb_.assign(at(kMdbOffset), at(kMdbOffset) + kMfsMdbBytes);
    const uint8_t* m = mdb_.data();
    blockBytes_ = get32(m + kMfsAlBlkSiz);
    allocationBlocks_ = get16(m + kMfsNmAlBlks);
    firstBlockSector_ = get16(m + kMfsAlBlSt);
    const size_t mapEntries = (kMfsMdbBytes - kMfsMapStart) * 8 / 12;
    if (blockBytes_ == 0 || blockBytes_ % kSectorBytes != 0 || allocationBlocks_ > mapEntries ||
        mfsBlockOffset(allocationBlocks_ + 2) > length_ ||
        size_t(get16(m + kMfsDirSt) + get16(m + kMfsBlLen)) * kSectorBytes > length_) {
        say(why, "The disk's volume information describes more disk than there is.");
        return false;
    }
    const uint16_t atrb = get16(m + kDrAtrb);
    writable_ = !(atrb & (kAtrbHardwareLock | kAtrbSoftwareLock));
    name_.assign(reinterpret_cast<const char*>(m + kMfsVN + 1),
                 std::min<size_t>(m[kMfsVN], kMfsMaxVolumeNameBytes));
    mfsMap_.assign(allocationBlocks_, 0);
    for (uint32_t i = 0; i < allocationBlocks_; ++i) {
        const size_t bit = size_t(i) * 12;
        const uint16_t pair = get16(m + kMfsMapStart + bit / 8);
        mfsMap_[i] = bit % 8 == 0 ? uint16_t(pair >> 4) : uint16_t(pair & 0x0FFF);
    }

    // the root: the disk window, named for the volume
    std::vector<uint8_t> root(kDirRecordBytes, 0);
    root[kRecType] = kDirRecord;
    put32(&root[kDirDirID], kRootFolderId);
    put32(&root[kDirCrDat], get32(m + kDrCrDate));
    nodes_[kRootFolderId] = CatalogNode{kRootParentId, name_, true, root};

    // the file directory, until an unused entry
    const unsigned dirStart = get16(m + kMfsDirSt), dirBlocks = get16(m + kMfsBlLen);
    std::map<uint32_t, int16_t> folderOf;
    for (unsigned blk = 0; blk < dirBlocks; ++blk) {
        const uint8_t* b = at(size_t(dirStart + blk) * kSectorBytes);
        for (size_t e = 0; e + kMfsEntryBytes <= kSectorBytes;) {
            const uint8_t* d = b + e;
            if (!(d[kFlFlags] & kFlInUse)) break;
            const size_t bytes = (kMfsEntryBytes + d[kFlNam] + 1) & ~size_t(1);
            if (e + bytes > kSectorBytes) {
                say(why, "The disk's file directory is damaged; the Disk Browser will not change it.");
                return false;
            }
            const uint32_t number = get32(d + kFlFlNum);
            const uint32_t id = number + kFirstUserId;
            if (id >= kMfsFolderIds || nodes_.count(id)) {
                say(why, "The disk's file directory is damaged; the Disk Browser will not change it.");
                return false;
            }
            std::vector<uint8_t> r(kFileRecordBytes, 0);
            r[kRecType] = kFileRecord;
            r[1] = d[kFlTyp];  // the version number, kept for write-back
            r[kFilFlags] = d[kFlFlags] & kFlLocked;
            std::memcpy(&r[kFilUsrWds], d + kFlUsrWds, 16);
            put32(&r[kFilFlNum], number);
            put16(&r[kFilStBlk], get16(d + kFlStBlk));
            put32(&r[kFilLgLen], get32(d + kFlLgLen));
            put32(&r[kFilPyLen], get32(d + kFlPyLen));
            put16(&r[kFilRStBlk], get16(d + kFlRStBlk));
            put32(&r[kFilRLgLen], get32(d + kFlRLgLen));
            put32(&r[kFilRPyLen], get32(d + kFlRPyLen));
            put32(&r[kFilCrDat], get32(d + kFlCrDat));
            put32(&r[kFilMdDat], get32(d + kFlMdDat));
            const std::string name(reinterpret_cast<const char*>(d + kFlNam + 1), d[kFlNam]);
            nodes_[id] = CatalogNode{kRootFolderId, name, false, std::move(r)};
            folderOf[id] = int16_t(get16(d + kFlUsrWds + 14));
            mfsOrder_.push_back(id);
            e += bytes;
        }
    }

    // the finder's folders from its desktop file
    for (uint32_t id : mfsOrder_) {
        const CatalogNode& n = nodes_.at(id);
        if (compareNames(n.name, "Desktop") != 0) continue;
        const ResourceFork desk(readFork(id, Fork::Resource));
        for (int16_t number : desk.ids("FOBJ")) {
            const auto obj = desk.find("FOBJ", number);
            if (!obj || obj->size() < 6 || get16(obj->data()) != kFobjFolder || number <= 0) continue;
            std::vector<uint8_t> r(kDirRecordBytes, 0);
            r[kRecType] = kDirRecord;
            const uint32_t folderId = kMfsFolderIds + uint16_t(number);
            put32(&r[kDirDirID], folderId);
            // DInfo: inited, location from the FOBJ
            put16(&r[kDirUsrInfo + 8], kFinderHasBeenInited);
            std::memcpy(&r[kDirUsrInfo + 10], obj->data() + 2, 4);
            nodes_[folderId] = CatalogNode{kRootFolderId, desk.name("FOBJ", number), true, std::move(r)};
        }
        break;
    }
    // each file in a named folder, else the disk window
    for (const auto& [id, folder] : folderOf) {
        if (folder == kFldrTrash) nodes_[id].parent = kRootParentId;
        else if (folder > 0 && nodes_.count(kMfsFolderIds + uint16_t(folder)))
            nodes_[id].parent = kMfsFolderIds + uint16_t(folder);
    }
    for (auto& [id, n] : nodes_)
        if (n.folder) {
            uint16_t count = 0;
            for (const auto& [cid, c] : nodes_) count += cid != kRootFolderId && c.parent == id;
            put16(&n.record[kDirVal], count);
        }
    return true;
}

std::optional<uint32_t> Volume::createMfsFile(uint32_t folder, const NewFile& file, std::string* why) {
    auto parent = nodes_.find(folder);
    if (parent == nodes_.end() || !parent->second.folder) { say(why, "No such folder."); return std::nullopt; }
    if (!nameUsable(file.name, kMaxNameBytes, why)) return std::nullopt;
    if (mfsNameTaken(file.name, 0)) {
        say(why, "A file named \"" + file.name + "\" is already on this disk: a 400K (MFS) disk "
                 "has one list of names for all its folders.");
        return std::nullopt;
    }
    State before = save();
    const uint32_t number = get32(&mdb_[kMfsNxtFNum]);
    const uint32_t id = number + kFirstUserId;
    if (id >= kMfsFolderIds) { say(why, "The disk has run out of file numbers."); return std::nullopt; }
    put32(&mdb_[kMfsNxtFNum], number + 1);
    std::vector<uint8_t> r(kFileRecordBytes, 0);
    r[kRecType] = kFileRecord;
    std::memcpy(&r[kFilUsrWds], file.finderInfo.data(), 16);
    put16(&r[kFilUsrWds + 14], mfsFolderNumber(folder));
    put32(&r[kFilFlNum], number);
    const uint32_t now = macNow();
    put32(&r[kFilCrDat], file.created ? file.created : now);
    put32(&r[kFilMdDat], file.modified ? file.modified : now);
    uint32_t dataPhysical = 0, rsrcPhysical = 0;
    const auto data = writeMfsChain(file.data, &dataPhysical, why);
    const auto rsrc = data ? writeMfsChain(file.resource, &rsrcPhysical, why) : std::nullopt;
    if (!data || !rsrc) {
        restore(std::move(before));
        return std::nullopt;
    }
    put16(&r[kFilStBlk], *data);
    put32(&r[kFilLgLen], uint32_t(file.data.size()));
    put32(&r[kFilPyLen], dataPhysical);
    put16(&r[kFilRStBlk], *rsrc);
    put32(&r[kFilRLgLen], uint32_t(file.resource.size()));
    put32(&r[kFilRPyLen], rsrcPhysical);
    nodes_[id] = CatalogNode{folder, file.name, false, std::move(r)};
    mfsOrder_.push_back(id);
    if (!commit(why)) {
        restore(std::move(before));
        return std::nullopt;
    }
    return id;
}

bool Volume::commitMfs(std::string* why) {
    // the file directory packed from its first block
    const unsigned dirStart = get16(&mdb_[kMfsDirSt]), dirBlocks = get16(&mdb_[kMfsBlLen]);
    std::vector<uint8_t> directory(size_t(dirBlocks) * kSectorBytes, 0);
    size_t blk = 0, used = 0;
    for (uint32_t id : mfsOrder_) {
        const CatalogNode& n = nodes_.at(id);
        const uint8_t* r = n.record.data();
        std::vector<uint8_t> e((kMfsEntryBytes + n.name.size() + 1) & ~size_t(1), 0);
        e[kFlFlags] = uint8_t(kFlInUse | (r[kFilFlags] & kFlLocked));
        e[kFlTyp] = r[1];
        std::memcpy(&e[kFlUsrWds], r + kFilUsrWds, 16);
        put32(&e[kFlFlNum], get32(r + kFilFlNum));
        put16(&e[kFlStBlk], get16(r + kFilStBlk));
        put32(&e[kFlLgLen], get32(r + kFilLgLen));
        put32(&e[kFlPyLen], get32(r + kFilPyLen));
        put16(&e[kFlRStBlk], get16(r + kFilRStBlk));
        put32(&e[kFlRLgLen], get32(r + kFilRLgLen));
        put32(&e[kFlRPyLen], get32(r + kFilRPyLen));
        put32(&e[kFlCrDat], get32(r + kFilCrDat));
        put32(&e[kFlMdDat], get32(r + kFilMdDat));
        e[kFlNam] = uint8_t(n.name.size());
        std::memcpy(&e[kFlNam + 1], n.name.data(), n.name.size());
        if (used + e.size() > kSectorBytes) { ++blk; used = 0; }
        if (blk >= dirBlocks) {
            say(why, "The disk's file directory is full: a 400K (MFS) disk holds only so many files.");
            return false;
        }
        std::memcpy(&directory[blk * kSectorBytes + used], e.data(), e.size());
        used += e.size();
    }
    for (auto& [id, n] : nodes_)
        if (n.folder) {
            uint16_t count = 0;
            for (const auto& [cid, c] : nodes_) count += cid != kRootFolderId && c.parent == id;
            put16(&n.record[kDirVal], count);
        }

    uint8_t* m = mdb_.data();
    std::memset(m + kMfsMapStart, 0, kMfsMdbBytes - kMfsMapStart);
    for (size_t i = 0; i < mfsMap_.size(); ++i) {
        const size_t bit = i * 12;
        uint8_t* p = m + kMfsMapStart + bit / 8;
        const uint16_t v = mfsMap_[i] & 0x0FFF;
        if (bit % 8 == 0) { p[0] = uint8_t(v >> 4); p[1] = uint8_t((p[1] & 0x0F) | (v & 0x0F) << 4); }
        else { p[0] = uint8_t((p[0] & 0xF0) | v >> 8); p[1] = uint8_t(v); }
    }
    put16(m + kMfsNmFls, uint16_t(mfsOrder_.size()));
    put16(m + kMfsFreeBks, uint16_t(std::count(mfsMap_.begin(), mfsMap_.end(), kMfsUnused)));
    m[kMfsVN] = uint8_t(name_.size());
    std::memset(m + kMfsVN + 1, 0, kMfsMaxVolumeNameBytes);
    std::memcpy(m + kMfsVN + 1, name_.data(), std::min(name_.size(), kMfsMaxVolumeNameBytes));
    std::memcpy(at(kMdbOffset), mdb_.data(), kMfsMdbBytes);
    std::memcpy(at(size_t(dirStart) * kSectorBytes), directory.data(), directory.size());
    return true;
}

std::vector<std::string> Volume::verifyMfs(LostBlocks lost) const {
    std::vector<std::string> problems;
    auto problem = [&](const std::string& s) { if (problems.size() < 50) problems.push_back(s); };
    std::vector<uint8_t> copy(at(0), at(0) + length_);
    std::string why;
    auto fresh = open(&copy, 0, length_, &why);
    if (!fresh) return {"does not open: " + why};
    const Volume& v = *fresh;
    const uint8_t* m = v.mdb_.data();
    std::vector<uint32_t> owner(v.mfsMap_.size(), 0);
    uint32_t highest = 0;
    for (uint32_t id : v.mfsOrder_) {
        const CatalogNode& n = v.nodes_.at(id);
        const uint8_t* r = n.record.data();
        highest = std::max(highest, get32(r + kFilFlNum));
        for (uint32_t other : v.mfsOrder_)
            if (other < id && compareNames(v.nodes_.at(other).name, n.name) == 0)
                problem("two files are named \"" + n.name + "\"");
        for (int f = 0; f < 2; ++f) {
            const uint16_t first = get16(r + (f ? kFilRStBlk : kFilStBlk));
            const uint32_t logical = get32(r + (f ? kFilRLgLen : kFilLgLen));
            const uint32_t physical = get32(r + (f ? kFilRPyLen : kFilPyLen));
            uint32_t blocks = 0;
            for (uint16_t b = first; b != 0;) {
                if (b < 2 || size_t(b - 2) >= v.mfsMap_.size()) { problem("\"" + n.name + "\" runs off the volume"); break; }
                if (owner[b - 2]) { problem("block " + std::to_string(b) + " belongs to two forks"); break; }
                owner[b - 2] = id;
                ++blocks;
                const uint16_t next = v.mfsMap_[b - 2];
                if (next == kMfsUnused || next == kMfsDirectoryBlock) { problem("\"" + n.name + "\" has a broken chain"); break; }
                b = next == kMfsLast ? 0 : next;
            }
            if (uint64_t(blocks) * v.blockBytes_ != physical) problem("\"" + n.name + "\" has the wrong physical length");
            if (logical > physical) problem("\"" + n.name + "\" is longer than its blocks");
        }
    }
    uint32_t freeBlocks = 0;
    for (size_t i = 0; i < v.mfsMap_.size(); ++i) {
        freeBlocks += v.mfsMap_[i] == kMfsUnused;
        if (v.mfsMap_[i] != kMfsUnused && v.mfsMap_[i] != kMfsDirectoryBlock && !owner[i] &&
            lost == LostBlocks::Problem)
            problem("block " + std::to_string(i + 2) + " is marked used and belongs to nothing");
    }
    if (get16(m + kMfsFreeBks) != freeBlocks) problem("drFreeBks is wrong");
    if (get16(m + kMfsNmFls) != v.mfsOrder_.size()) problem("drNmFls is wrong");
    if (get32(m + kMfsNxtFNum) <= highest) problem("drNxtFNum is not past every file number");
    return problems;
}

// --- hfs plus (read only) ---
// offsets per technote 1150

namespace {

// HFSPlusVolumeHeader
enum : unsigned {
    kVhSignature = 0, kVhAttributes = 4, kVhLastMountedVersion = 8, kVhJournalInfoBlock = 12,
    kVhModifyDate = 20, kVhFileCount = 32, kVhFolderCount = 36, kVhBlockSize = 40,
    kVhTotalBlocks = 44, kVhFreeBlocks = 48, kVhNextCatalogId = 64, kVhWriteCount = 68,
    kVhEncodingsBitmap = 72, kVhFinderInfo = 80, kVhAllocationFile = 112, kVhExtentsFile = 192,
    kVhCatalogFile = 272, kVhAttributesFile = 352,
};
// attributes: hardware lock (7), unmounted cleanly (8), inconsistent (11), journaled (13), software lock (15)
constexpr uint32_t kVhHardwareLock = 1u << 7, kVhUnmounted = 1u << 8, kVhInconsistent = 1u << 11,
                   kVhJournaled = 1u << 13, kVhSoftwareLock = 1u << 15;
constexpr uint32_t kHappyMacSignature = 0x484D6163;   // 'HMac', the user's choice for lastMountedVersion
constexpr uint32_t kPlusAllocationFileId = 6, kPlusAttributesFileId = 8;
constexpr uint32_t kPlusFirstUserId = 16;   // kHFSFirstUserCatalogNodeID
// JournalInfoBlock flags and offset; journal_header start and end (technote 1150)
constexpr uint32_t kJournalInFs = 1, kJournalNeedsInit = 4;
constexpr unsigned kJibOffset = 36, kJhEndian = 4, kJhStart = 8, kJhEnd = 16;
constexpr uint32_t kJournalEndian = 0x12345678;
constexpr size_t kVolumeHeaderBytes = 512;
constexpr uint32_t kPlusExtentsFileId = 3;   // kHFSExtentsFileID
// HFSPlusForkData and its eight extents
enum : unsigned { kForkLogical = 0, kForkTotalBlocks = 12, kForkExtents = 16, kForkDataBytes = 80 };
constexpr unsigned kPlusExtentsPerRecord = 8;
// BTHeaderRec after the node descriptor
enum : unsigned {
    kBthDepth = kNodeDescriptorBytes, kBthRoot = kNodeDescriptorBytes + 2, kBthLeafRecords = kNodeDescriptorBytes + 6,
    kBthFirstLeaf = kNodeDescriptorBytes + 10, kBthLastLeaf = kNodeDescriptorBytes + 14,
    kBthNodeSize = kNodeDescriptorBytes + 18, kBthMaxKeyLength = kNodeDescriptorBytes + 20,
    kBthTotalNodes = kNodeDescriptorBytes + 22, kBthFreeNodes = kNodeDescriptorBytes + 26,
    kBthKeyCompare = kNodeDescriptorBytes + 37, kBthAttributes = kNodeDescriptorBytes + 38,
};
constexpr uint8_t kBinaryCompare = 0xBC;      // kHFSBinaryCompare
constexpr uint32_t kBtVariableIndexKeys = 4;  // kBTVariableIndexKeysMask
constexpr uint16_t kPlusThreadExists = 0x0002, kPlusHasFolderCount = 0x0010;
constexpr unsigned kPlusFolderCount = 84, kPlusAttributeMod = 20, kForkClump = 8;
// catalog folder and file records
constexpr uint16_t kPlusFolderRecord = 1, kPlusFileRecord = 2, kPlusFolderThread = 3,
                   kPlusFileThread = 4;
enum : unsigned {
    kPlusFlags = 2, kPlusValence = 4, kPlusId = 8, kPlusCreate = 12, kPlusContentMod = 16,
    kPlusBackup = 28, kPlusUserInfo = 48, kPlusFinderInfo = 64, kPlusTextEncoding = 80,
    kPlusFolderBytes = 88,
    kPlusDataFork = 88, kPlusResourceFork = 168, kPlusFileBytes = 248,
};
constexpr uint16_t kPlusFileLocked = 0x0001;   // kHFSFileLockedMask
constexpr uint8_t kPlusDataForkType = 0x00, kPlusResourceForkType = 0xFF;

uint64_t get64(const uint8_t* p) { return uint64_t(get32(p)) << 32 | get32(p + 4); }
void put64(uint8_t* p, uint64_t v) {
    put32(p, uint32_t(v >> 32));
    put32(p + 4, uint32_t(v));
}

// a name recomposed into its record's encoding; '?' if missing
std::string plusName(const uint8_t* utf16, unsigned length, uint32_t encoding) {
    std::u32string chars;
    for (unsigned i = 0; i < length; ++i) {
        char32_t c = get16(utf16 + 2 * i);
        // a surrogate pair
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < length) {
            const char32_t low = get16(utf16 + 2 * (i + 1));
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        chars += c;
    }
    if (!mactext::known(encoding)) encoding = mactext::kRoman;
    std::string out;
    for (char32_t c : mactext::recompose(chars)) {
        auto b = mactext::fromUnicode(encoding, std::u32string(1, c));
        out += b ? *b : std::string("?");
    }
    return out;
}

}  // namespace

Volume::PlusFork Volume::plusFork(const uint8_t* forkData, uint32_t file, uint8_t forkType) const {
    PlusFork f;
    f.logical = get64(forkData + kForkLogical);
    f.totalBlocks = get32(forkData + kForkTotalBlocks);
    uint32_t blocks = 0;
    auto take = [&](const uint8_t* extents) {
        bool any = false;
        for (unsigned i = 0; i < kPlusExtentsPerRecord && blocks < f.totalBlocks; ++i) {
            const uint32_t start = get32(extents + 8 * i), count = get32(extents + 8 * i + 4);
            if (!count) break;
            f.extents.emplace_back(start, count);
            blocks += count;
            any = true;
        }
        return any;
    };
    take(forkData + kForkExtents);
    // the rest in the extents overflow file
    while (blocks < f.totalBlocks) {
        auto it = plusOverflow_.find({file, forkType, blocks});
        if (it == plusOverflow_.end()) break;
        const uint32_t before = blocks;
        for (const auto& [start, count] : it->second) {
            if (blocks >= f.totalBlocks) break;
            f.extents.emplace_back(start, count);
            blocks += count;
        }
        if (blocks == before) break;
    }
    return f;
}

std::vector<uint8_t> Volume::readPlusFork(const PlusFork& f) const {
    std::vector<uint8_t> out;
    const uint64_t want = std::min<uint64_t>(f.logical, uint64_t(f.totalBlocks) * blockBytes_);
    out.reserve(size_t(std::min<uint64_t>(want, length_)));
    for (const auto& [start, count] : f.extents) {
        for (uint32_t b = 0; b < count && out.size() < want; ++b) {
            const size_t from = plusBase_ + size_t(start + b) * blockBytes_;
            if (from >= length_) return out;  // an image cut short
            const size_t take = size_t(std::min<uint64_t>(
                {uint64_t(blockBytes_), want - out.size(), uint64_t(length_ - from)}));
            out.insert(out.end(), at(from), at(from) + take);
        }
    }
    return out;
}

bool Volume::loadPlus(size_t base, std::string* why) {
    format_ = Format::HfsPlus;
    writable_ = false;
    plusBase_ = base;
    if (base + kMdbOffset + kVolumeHeaderBytes > length_) {
        say(why, "The disk's HFS Plus volume lies beyond the end of the disk.");
        return false;
    }
    const uint8_t* h = at(base + kMdbOffset);
    if (get16(h + kVhSignature) != kHfsPlusSignature && get16(h + kVhSignature) != kHfsxSignature) {
        say(why, "The disk's HFS Plus volume header is missing.");
        return false;
    }
    plusHeader_.assign(h, h + kVolumeHeaderBytes);
    blockBytes_ = get32(h + kVhBlockSize);
    allocationBlocks_ = get32(h + kVhTotalBlocks);
    plusFreeBlocks_ = get32(h + kVhFreeBlocks);
    plusBlessed_ = get32(h + kVhFinderInfo);  // finderInfo[0], the System Folder's id
    // blockSize: a power of two, at least 512
    if (blockBytes_ < kSectorBytes || (blockBytes_ & (blockBytes_ - 1))) {
        say(why, "The disk's HFS Plus volume header gives an impossible block size.");
        return false;
    }
    shortImage_ = base + uint64_t(allocationBlocks_) * blockBytes_ > length_;

    // walk a b-tree's leaves; node size from the header
    auto leafRecords = [&](const std::vector<uint8_t>& tree, auto&& visit) -> bool {
        if (tree.size() < kNodeDescriptorBytes + 106) return false;
        const unsigned nodeSize = get16(&tree[kBthNodeSize]);
        if (nodeSize < 512 || tree.size() < nodeSize) return false;
        uint32_t node = get32(&tree[kBthFirstLeaf]);
        std::set<uint32_t> seen;
        while (node) {
            if (size_t(node + 1) * nodeSize > tree.size() || !seen.insert(node).second) return false;
            const uint8_t* n = &tree[size_t(node) * nodeSize];
            if (n[8] != kLeafNode) return false;
            const unsigned count = get16(n + 10);
            for (unsigned i = 0; i < count; ++i) {
                const unsigned o = get16(n + nodeSize - 2 * (i + 1));
                if (o < kNodeDescriptorBytes || o >= nodeSize - 2 * (count + 1)) return false;
                if (!visit(n + o, nodeSize - 2 * (count + 1) - o)) return false;
            }
            node = get32(n);
        }
        return true;
    };

    // the extents file first
    const std::vector<uint8_t> extents =
        readPlusFork(plusFork(h + kVhExtentsFile, kPlusExtentsFileId, kPlusDataForkType));
    if (extents.size() >= kNodeDescriptorBytes + 106 && get32(&extents[kNodeDescriptorBytes + 2])) {
        const bool ok = leafRecords(extents, [&](const uint8_t* r, size_t room) {
            // HFSPlusExtentKey
            if (room < 12 + 8 * kPlusExtentsPerRecord || get16(r) != 10) return false;
            auto& list = plusOverflow_[{get32(r + 4), r[2], get32(r + 8)}];
            for (unsigned i = 0; i < kPlusExtentsPerRecord; ++i) {
                const uint32_t count = get32(r + 12 + 8 * i + 4);
                if (!count) break;
                list.emplace_back(get32(r + 12 + 8 * i), count);
            }
            return true;
        });
        if (!ok) {
            say(why, "The disk's extents file is damaged.");
            return false;
        }
    }

    const std::vector<uint8_t> catalog =
        readPlusFork(plusFork(h + kVhCatalogFile, kCatalogFileId, kPlusDataForkType));
    const bool catalogOk = leafRecords(catalog, [&](const uint8_t* r, size_t room) {
        // HFSPlusCatalogKey
        const unsigned keyLength = get16(r);
        if (keyLength < 6 || 2u + keyLength + 2 > room) return false;
        const uint32_t parent = get32(r + 2);
        const unsigned nameLength = std::min<unsigned>(get16(r + 6), (keyLength - 6) / 2);
        // the name read once the record is whole
        auto name = [&] { return plusName(r + 8, nameLength, get32(r + 2 + keyLength + kPlusTextEncoding)); };
        const size_t data = 2 + keyLength;
        const uint8_t* d = r + data;
        // the record and its key's name as they are, for writing back
        auto keep = [&](uint32_t id, size_t bytes) {
            plusRecords_[id].assign(d, d + bytes);
            std::u16string units;
            for (unsigned i = 0; i < nameLength; ++i) units += char16_t(get16(r + 8 + 2 * i));
            plusNames_[id] = std::move(units);
        };
        const uint16_t type = get16(d);
        auto clamp32 = [](uint64_t v) { return uint32_t(std::min<uint64_t>(v, 0xFFFFFFFFu)); };
        if (type == kPlusFolderRecord) {
            if (data + kPlusFolderBytes > room) return false;
            // held as an hfs record, for one toEntry
            std::vector<uint8_t> rec(kDirRecordBytes);
            rec[kRecType] = kDirRecord;
            put16(&rec[kDirVal], uint16_t(std::min<uint32_t>(get32(d + kPlusValence), 0xFFFF)));
            put32(&rec[kDirDirID], get32(d + kPlusId));
            // hfs plus dates are gmt; shown as stored
            put32(&rec[kDirCrDat], get32(d + kPlusCreate));
            put32(&rec[kDirMdDat], get32(d + kPlusContentMod));
            put32(&rec[kDirBkDat], get32(d + kPlusBackup));
            std::memcpy(&rec[kDirUsrInfo], d + kPlusUserInfo, 16);
            std::memcpy(&rec[kDirFndrInfo], d + kPlusFinderInfo, 16);
            nodes_[get32(d + kPlusId)] =
                CatalogNode{parent, name(), true, std::move(rec), get32(d + kPlusTextEncoding)};
            keep(get32(d + kPlusId), kPlusFolderBytes);
        } else if (type == kPlusFileRecord) {
            if (data + kPlusFileBytes > room) return false;
            const uint32_t id = get32(d + kPlusId);
            const PlusFork dataFork = plusFork(d + kPlusDataFork, id, kPlusDataForkType);
            const PlusFork resourceFork = plusFork(d + kPlusResourceFork, id, kPlusResourceForkType);
            std::vector<uint8_t> rec(kFileRecordBytes);
            rec[kRecType] = kFileRecord;
            rec[kFilFlags] = (get16(d + kPlusFlags) & kPlusFileLocked) ? kFileLocked : 0;
            std::memcpy(&rec[kFilUsrWds], d + kPlusUserInfo, 16);
            put32(&rec[kFilFlNum], id);
            put32(&rec[kFilLgLen], clamp32(dataFork.logical));
            put32(&rec[kFilPyLen], clamp32(uint64_t(dataFork.totalBlocks) * blockBytes_));
            put32(&rec[kFilRLgLen], clamp32(resourceFork.logical));
            put32(&rec[kFilRPyLen], clamp32(uint64_t(resourceFork.totalBlocks) * blockBytes_));
            put32(&rec[kFilCrDat], get32(d + kPlusCreate));
            put32(&rec[kFilMdDat], get32(d + kPlusContentMod));
            put32(&rec[kFilBkDat], get32(d + kPlusBackup));
            std::memcpy(&rec[kFilFndrInfo], d + kPlusFinderInfo, 16);
            nodes_[id] = CatalogNode{parent, name(), false, std::move(rec), get32(d + kPlusTextEncoding)};
            keep(id, kPlusFileBytes);
            plusForks_[{id, kPlusDataForkType}] = dataFork;
            plusForks_[{id, kPlusResourceForkType}] = resourceFork;
        } else if (type != kPlusFolderThread && type != kPlusFileThread) {
            return false;
        }
        return true;
    });
    if (!catalogOk || !nodes_.count(kRootFolderId)) {
        say(why, "The disk's catalog is damaged.");
        return false;
    }
    // the root's key names the volume
    name_ = nodes_[kRootFolderId].name;
    // hfsx keeps its order in the catalog's header: keyCompareType
    plusBinaryKeys_ = get16(h + kVhSignature) == kHfsxSignature && catalog.size() > kBthKeyCompare &&
                      catalog[kBthKeyCompare] == kBinaryCompare;
    // the allocation file: one bit a block, the first block's the high bit
    bitmap_ = readPlusFork(plusFork(h + kVhAllocationFile, kPlusAllocationFileId, kPlusDataForkType));
    bitmap_.resize((size_t(allocationBlocks_) + 7) / 8, 0xFF);
    plusReadOnly_ = plusWhyReadOnly();
    writable_ = plusReadOnly_.empty() && !shortImage_;
    return true;
}

// --- hfs plus writing ---
// the catalog and extents trees, the allocation file and both volume headers
// written afresh from the items, as technote 1150 lays them out

namespace {

// a node of a given size, records packed from the descriptor up
struct PlusNode {
    uint8_t type = 0, height = 0;
    uint32_t forward = 0, backward = 0;
    std::vector<std::vector<uint8_t>> records;
    size_t used() const {
        size_t n = kNodeDescriptorBytes + 2 * (records.size() + 1);
        for (const auto& r : records) n += r.size();
        return n;
    }
    bool fits(const std::vector<uint8_t>& r, size_t nodeSize) const { return used() + r.size() + 2 <= nodeSize; }
    std::vector<uint8_t> pack(size_t nodeSize) const {
        std::vector<uint8_t> b(nodeSize, 0);
        put32(&b[0], forward);
        put32(&b[4], backward);
        b[8] = type;
        b[9] = height;
        put16(&b[10], uint16_t(records.size()));
        size_t at = kNodeDescriptorBytes;
        for (size_t i = 0; i <= records.size(); ++i) {
            put16(&b[nodeSize - 2 * (i + 1)], uint16_t(at));
            if (i < records.size()) {
                std::memcpy(&b[at], records[i].data(), records[i].size());
                at += records[i].size();
            }
        }
        return b;
    }
};

// the header node's map record: what is left after its other two records
size_t plusHeaderMapBytes(size_t nodeSize) {
    return nodeSize - kNodeDescriptorBytes - kHeaderRecordBytes - kHeaderUserBytes - 2 * 4;
}

void putPlusExtents(uint8_t* p, const std::vector<std::pair<uint32_t, uint32_t>>& extents, size_t from) {
    std::memset(p, 0, 8 * kPlusExtentsPerRecord);
    for (size_t i = 0; i < kPlusExtentsPerRecord && from + i < extents.size(); ++i) {
        put32(p + 8 * i, extents[from + i].first);
        put32(p + 8 * i + 4, extents[from + i].second);
    }
}

}  // namespace

uint32_t Volume::stamp() const {
    if (format_ != Format::HfsPlus) return macNow();
    constexpr int64_t kEpochGap = 2082844800;   // 1904 to 1970, in seconds
    return uint32_t(int64_t(std::time(nullptr)) + kEpochGap);
}

std::optional<uint32_t> Volume::newEncoding() const {
    if (format_ != Format::HfsPlus) return std::nullopt;
    return newNameEncoding_;
}

uint32_t Volume::nextCatalogId() {
    if (format_ != Format::HfsPlus) {
        const uint32_t id = get32(&mdb_[kDrNxtCNID]);
        put32(&mdb_[kDrNxtCNID], id + 1);
        return id;
    }
    // ids may have wrapped round (kHFSCatalogNodeIDsReusedBit): skip those in use
    uint32_t id = std::max(get32(&plusHeader_[kVhNextCatalogId]), kPlusFirstUserId);
    while (nodes_.count(id)) ++id;
    put32(&plusHeader_[kVhNextCatalogId], id + 1);
    return id;
}

std::u16string Volume::plusKeyName(uint32_t id) const {
    if (auto it = plusNames_.find(id); it != plusNames_.end()) return it->second;
    const auto n = nodes_.find(id);
    if (n == nodes_.end()) return {};
    return plusUnicodeName(id == kRootFolderId ? name_ : n->second.name,
                           n->second.textEncoding.value_or(mactext::kRoman));
}

std::string Volume::plusWhyReadOnly() const {
    const uint8_t* h = plusHeader_.data();
    const uint32_t attributes = get32(h + kVhAttributes);
    if (attributes & (kVhHardwareLock | kVhSoftwareLock)) return "The disk is locked.";
    if (!(attributes & kVhUnmounted) || (attributes & kVhInconsistent))
        return "This Mac OS Extended volume was not put away properly; the Disk Browser only reads it until "
               "the Mac has checked it.";
    if (attributes & kVhJournaled) {
        // a journal with transactions in it must be replayed first (technote 1150)
        const uint64_t jib = plusBase_ + uint64_t(get32(h + kVhJournalInfoBlock)) * blockBytes_;
        if (jib + kSectorBytes > length_) return "This volume's journal cannot be found; the Disk Browser only reads it.";
        const uint8_t* j = at(size_t(jib));
        const uint32_t flags = get32(j);
        if (!(flags & kJournalNeedsInit)) {
            if (!(flags & kJournalInFs)) return "This volume's journal is on another disk; the Disk Browser only reads it.";
            const uint64_t header = plusBase_ + get64(j + kJibOffset);
            if (header + kJhEnd + 8 > length_) return "This volume's journal cannot be found; the Disk Browser only reads it.";
            const uint8_t* jh = at(size_t(header));
            uint64_t start = get64(jh + kJhStart), end = get64(jh + kJhEnd);
            if (get32(jh + kJhEndian) != kJournalEndian) {
                start = __builtin_bswap64(start);
                end = __builtin_bswap64(end);
            }
            if (start != end)
                return "This volume's journal holds changes not yet made; the Disk Browser only reads it until "
                       "a Mac has mounted it.";
        }
    }
    // the attributes file's records belong to items; nothing here keeps them in step
    const PlusFork attrs = plusFork(h + kVhAttributesFile, kPlusAttributesFileId, kPlusDataForkType);
    if (attrs.logical) {
        const std::vector<uint8_t> tree = readPlusFork(attrs);
        if (tree.size() > kBthLeafRecords + 4 && get32(&tree[kBthLeafRecords]))
            return "This volume keeps extended attributes, which the Disk Browser does not change; it only reads it.";
    }
    // the trees rewritten here keep to eight extents and the header's own map
    for (unsigned field : {kVhCatalogFile, kVhExtentsFile}) {
        const uint32_t fileId = field == kVhCatalogFile ? kCatalogFileId : kPlusExtentsFileId;
        const PlusFork f = plusFork(h + field, fileId, kPlusDataForkType);
        if (f.extents.size() > kPlusExtentsPerRecord)
            return "This volume's catalog is in too many pieces for the Disk Browser to rewrite; it only reads it.";
        const std::vector<uint8_t> tree = readPlusFork(f);
        if (tree.size() < kBthNodeSize + 2) continue;
        const unsigned nodeSize = get16(&tree[kBthNodeSize]);
        if (get32(&tree[kBthTotalNodes]) > plusHeaderMapBytes(nodeSize) * 8)
            return "This volume's catalog is too large for the Disk Browser to rewrite; it only reads it.";
    }
    return {};
}

std::optional<std::vector<std::pair<uint32_t, uint32_t>>> Volume::plusAllocate(uint32_t blocks) {
    // one run if there is one, else the free runs from the start
    std::vector<std::pair<uint32_t, uint32_t>> out;
    if (blocks == 0) return out;
    auto runAt = [&](uint32_t b) {
        uint32_t n = 0;
        while (b + n < allocationBlocks_ && !used(b + n)) ++n;
        return n;
    };
    for (uint32_t b = 0; b < allocationBlocks_;) {
        if (used(b)) { ++b; continue; }
        const uint32_t n = runAt(b);
        if (n >= blocks) {
            for (uint32_t i = 0; i < blocks; ++i) setUsed(b + i, true);
            return std::vector<std::pair<uint32_t, uint32_t>>{{b, blocks}};
        }
        b += n;
    }
    uint32_t left = blocks;
    for (uint32_t b = 0; b < allocationBlocks_ && left;) {
        if (used(b)) { ++b; continue; }
        const uint32_t n = std::min(runAt(b), left);
        out.emplace_back(b, n);
        for (uint32_t i = 0; i < n; ++i) setUsed(b + i, true);
        left -= n;
        b += n;
    }
    if (left) {
        plusRelease(out);
        return std::nullopt;
    }
    return out;
}

void Volume::plusRelease(const std::vector<std::pair<uint32_t, uint32_t>>& extents) {
    for (const auto& [start, count] : extents)
        for (uint32_t i = 0; i < count; ++i)
            if (start + i < allocationBlocks_) setUsed(start + i, false);
}

bool Volume::plusWriteFork(uint32_t id, uint8_t forkType, const std::vector<uint8_t>& bytes, std::string* why) {
    // the new blocks taken while the old are still held, so a failure loses nothing
    const uint32_t blocks = uint32_t((bytes.size() + blockBytes_ - 1) / blockBytes_);
    auto got = plusAllocate(blocks);
    if (!got) {
        say(why, "There is not enough room on the disk.");
        return false;
    }
    size_t from = 0;
    for (const auto& [start, count] : *got)
        for (uint32_t b = 0; b < count; ++b, from += blockBytes_) {
            uint8_t* to = at(plusBase_ + size_t(start + b) * blockBytes_);
            const size_t take = from < bytes.size() ? std::min<size_t>(blockBytes_, bytes.size() - from) : 0;
            std::memset(to, 0, blockBytes_);
            if (take) std::memcpy(to, bytes.data() + from, take);
        }
    PlusFork& f = plusForks_[{id, forkType}];
    plusRelease(f.extents);
    f.logical = bytes.size();
    f.totalBlocks = blocks;
    f.extents = std::move(*got);
    if (auto n = nodes_.find(id); n != nodes_.end() && !n->second.folder) {
        const bool data = forkType == kPlusDataType;
        put32(&n->second.record[data ? kFilLgLen : kFilRLgLen], uint32_t(std::min<uint64_t>(bytes.size(), 0xFFFFFFFFu)));
        put32(&n->second.record[data ? kFilPyLen : kFilRPyLen],
              uint32_t(std::min<uint64_t>(uint64_t(blocks) * blockBytes_, 0xFFFFFFFFu)));
        put32(&n->second.record[kFilMdDat], stamp());
    }
    return true;
}

bool Volume::writePlusTree(const std::vector<std::vector<uint8_t>>& records, unsigned forkField,
                           std::vector<PendingWrite>* writes, std::string* why) {
    uint8_t* forkData = &plusHeader_[forkField];
    const uint32_t fileId = forkField == kVhCatalogFile ? kCatalogFileId : kPlusExtentsFileId;
    PlusFork file = plusFork(forkData, fileId, kPlusDataForkType);
    const std::vector<uint8_t> old = readPlusFork(file);
    if (old.size() < kNodeDescriptorBytes + kHeaderRecordBytes || old[8] != kHeaderNode) {
        say(why, "The disk's catalog is damaged.");
        return false;
    }
    const size_t nodeSize = get16(&old[kBthNodeSize]);
    const unsigned maxKeyLength = get16(&old[kBthMaxKeyLength]);
    const bool variableIndexKeys = get32(&old[kBthAttributes]) & kBtVariableIndexKeys;

    // leaves in key order, then index levels; node 0 the header
    std::vector<PlusNode> nodes(1);
    std::vector<uint32_t> level;
    std::vector<std::vector<uint8_t>> firstKeys;
    PlusNode cur;
    cur.type = kLeafNode;
    cur.height = 1;
    auto flush = [&](PlusNode& n, std::vector<uint32_t>& into) {
        into.push_back(uint32_t(nodes.size()));
        nodes.push_back(n);
        n.records.clear();
    };
    auto indexKey = [&](const std::vector<uint8_t>& r) {
        const unsigned keyLength = get16(r.data());
        std::vector<uint8_t> k(r.begin(), r.begin() + 2 + keyLength);
        // fixed index keys are padded to the maximum, their length saying so
        if (!variableIndexKeys) {
            k.resize(2 + maxKeyLength, 0);
            put16(k.data(), uint16_t(maxKeyLength));
        }
        return k;
    };
    for (const auto& r : records) {
        if (!cur.fits(r, nodeSize)) flush(cur, level);
        if (cur.records.empty()) firstKeys.push_back(indexKey(r));
        cur.records.push_back(r);
    }
    uint32_t depth = 0, root = 0, firstLeaf = 0, lastLeaf = 0;
    if (!records.empty()) {
        flush(cur, level);
        for (size_t i = 0; i < level.size(); ++i) {
            nodes[level[i]].forward = i + 1 < level.size() ? level[i + 1] : 0;
            nodes[level[i]].backward = i ? level[i - 1] : 0;
        }
        firstLeaf = level.front();
        lastLeaf = level.back();
        depth = 1;
        uint8_t height = 1;
        while (level.size() > 1) {
            ++height;
            std::vector<uint32_t> up;
            std::vector<std::vector<uint8_t>> upKeys;
            PlusNode idx;
            idx.type = kIndexNode;
            idx.height = height;
            for (size_t i = 0; i < level.size(); ++i) {
                std::vector<uint8_t> rec = firstKeys[i];
                rec.resize(rec.size() + 4);
                put32(&rec[rec.size() - 4], level[i]);
                if (!idx.fits(rec, nodeSize)) flush(idx, up);
                if (idx.records.empty()) upKeys.push_back(firstKeys[i]);
                idx.records.push_back(std::move(rec));
            }
            flush(idx, up);
            for (size_t i = 0; i < up.size(); ++i) {
                nodes[up[i]].forward = i + 1 < up.size() ? up[i + 1] : 0;
                nodes[up[i]].backward = i ? up[i - 1] : 0;
            }
            level = std::move(up);
            firstKeys = std::move(upKeys);
            ++depth;
        }
        root = level.front();
    }

    // grow the file by its clump until the nodes fit
    auto totalNodes = [&] { return uint32_t(uint64_t(file.totalBlocks) * blockBytes_ / nodeSize); };
    uint32_t clump = get32(forkData + kForkClump);
    if (clump < nodeSize) clump = get32(&old[kNodeDescriptorBytes + 32]);
    if (clump < blockBytes_) clump = blockBytes_ * 4;
    while (nodes.size() > totalNodes()) {
        const uint32_t blocks = (clump + blockBytes_ - 1) / blockBytes_;
        bool grown = false;
        if (!file.extents.empty()) {
            auto& last = file.extents.back();
            const uint32_t end = last.first + last.second;
            bool free = uint64_t(end) + blocks <= allocationBlocks_;
            for (uint32_t i = 0; free && i < blocks; ++i) free = !used(end + i);
            if (free) {
                for (uint32_t i = 0; i < blocks; ++i) setUsed(end + i, true);
                last.second += blocks;
                grown = true;
            }
        }
        if (!grown) {
            auto got = plusAllocate(blocks);
            if (!got || file.extents.size() + got->size() > kPlusExtentsPerRecord) {
                if (got) plusRelease(*got);
                say(why, got ? "The disk's catalog cannot grow any further." : "There is not enough room on the disk.");
                return false;
            }
            file.extents.insert(file.extents.end(), got->begin(), got->end());
        }
        file.totalBlocks += blocks;
    }
    const uint32_t total = totalNodes();
    if (total > plusHeaderMapBytes(nodeSize) * 8) {
        say(why, "The disk's catalog is too large for the Disk Browser to rewrite.");
        return false;
    }

    // the header: its own record with the old clump, type, compare and attributes
    PlusNode header;
    header.type = kHeaderNode;
    std::vector<uint8_t> h(&old[kNodeDescriptorBytes], &old[kNodeDescriptorBytes] + kHeaderRecordBytes);
    put16(&h[kBthDepth - kNodeDescriptorBytes], uint16_t(depth));
    put32(&h[kBthRoot - kNodeDescriptorBytes], root);
    put32(&h[kBthLeafRecords - kNodeDescriptorBytes], uint32_t(records.size()));
    put32(&h[kBthFirstLeaf - kNodeDescriptorBytes], firstLeaf);
    put32(&h[kBthLastLeaf - kNodeDescriptorBytes], lastLeaf);
    put32(&h[kBthTotalNodes - kNodeDescriptorBytes], total);
    put32(&h[kBthFreeNodes - kNodeDescriptorBytes], total - uint32_t(nodes.size()));
    header.records.push_back(h);
    const uint8_t* user = &old[kNodeDescriptorBytes + kHeaderRecordBytes];
    header.records.emplace_back(user, user + kHeaderUserBytes);
    std::vector<uint8_t> map(plusHeaderMapBytes(nodeSize), 0);
    for (uint32_t n = 0; n < nodes.size(); ++n) map[n / 8] |= uint8_t(0x80u >> (n % 8));
    header.records.push_back(map);
    nodes[0] = header;

    // every node written, the unused ones zero
    size_t n = 0;
    for (const auto& [start, count] : file.extents)
        for (uint64_t b = 0; b < uint64_t(count) * blockBytes_ && n < total; b += nodeSize, ++n)
            writes->push_back({plusBase_ + size_t(start) * blockBytes_ + size_t(b),
                               n < nodes.size() ? nodes[n].pack(nodeSize) : std::vector<uint8_t>(nodeSize, 0)});
    put64(forkData + kForkLogical, uint64_t(total) * nodeSize);
    put32(forkData + kForkTotalBlocks, file.totalBlocks);
    putPlusExtents(forkData + kForkExtents, file.extents, 0);
    return true;
}

bool Volume::commitPlus(std::string* why) {
    const uint32_t now = stamp();
    // each folder's items, and its folders
    std::map<uint32_t, uint32_t> valence, subfolders;
    uint32_t files = 0, folders = 0;
    uint64_t encodings = get64(&plusHeader_[kVhEncodingsBitmap]);
    for (const auto& [id, n] : nodes_) {
        if (id == kRootFolderId) continue;
        ++valence[n.parent];
        if (n.folder) ++subfolders[n.parent], ++folders;
        else ++files;
    }

    struct Keyed {
        uint32_t parent;
        std::u16string name;
        std::vector<uint8_t> bytes;
    };
    std::vector<Keyed> keyed;
    auto key = [](uint32_t parent, const std::u16string& name) {
        std::vector<uint8_t> k(8 + 2 * name.size());
        put16(&k[0], uint16_t(6 + 2 * name.size()));
        put32(&k[2], parent);
        put16(&k[6], uint16_t(name.size()));
        for (size_t i = 0; i < name.size(); ++i) put16(&k[8 + 2 * i], name[i]);
        return k;
    };
    for (const auto& [id, n] : nodes_) {
        const std::u16string name = plusKeyName(id);
        const uint32_t encoding = n.textEncoding.value_or(mactext::kRoman);
        if (encoding < 64) encodings |= uint64_t(1) << encoding;
        const uint8_t* r = n.record.data();
        const auto kept = plusRecords_.find(id);
        std::vector<uint8_t> rec;
        if (kept != plusRecords_.end()) rec = kept->second;
        else rec.assign(n.folder ? kPlusFolderBytes : kPlusFileBytes, 0);
        const std::vector<uint8_t> before = rec;
        put16(&rec[0], n.folder ? kPlusFolderRecord : kPlusFileRecord);
        put32(&rec[kPlusId], id);
        put32(&rec[kPlusTextEncoding], encoding);
        if (n.folder) {
            put32(&rec[kPlusValence], valence[id]);
            if (get16(&rec[kPlusFlags]) & kPlusHasFolderCount) put32(&rec[kPlusFolderCount], subfolders[id]);
            put32(&rec[kPlusCreate], get32(r + kDirCrDat));
            put32(&rec[kPlusContentMod], get32(r + kDirMdDat));
            put32(&rec[kPlusBackup], get32(r + kDirBkDat));
            std::memcpy(&rec[kPlusUserInfo], r + kDirUsrInfo, 16);
            std::memcpy(&rec[kPlusFinderInfo], r + kDirFndrInfo, 16);
        } else {
            uint16_t flags = uint16_t((get16(&rec[kPlusFlags]) & ~kPlusFileLocked) | kPlusThreadExists);
            if (r[kFilFlags] & kFileLocked) flags |= kPlusFileLocked;
            put16(&rec[kPlusFlags], flags);
            put32(&rec[kPlusCreate], get32(r + kFilCrDat));
            put32(&rec[kPlusContentMod], get32(r + kFilMdDat));
            put32(&rec[kPlusBackup], get32(r + kFilBkDat));
            std::memcpy(&rec[kPlusUserInfo], r + kFilUsrWds, 16);
            std::memcpy(&rec[kPlusFinderInfo], r + kFilFndrInfo, 16);
            for (uint8_t type : {kPlusDataType, kPlusResourceType}) {
                uint8_t* fork = &rec[type == kPlusDataType ? kPlusDataFork : kPlusResourceFork];
                const auto f = plusForks_.find({id, type});
                const PlusFork none;
                const PlusFork& p = f == plusForks_.end() ? none : f->second;
                put64(fork + kForkLogical, p.logical);
                put32(fork + kForkTotalBlocks, p.totalBlocks);
                putPlusExtents(fork + kForkExtents, p.extents, 0);
            }
        }
        if (rec != before) put32(&rec[kPlusAttributeMod], now);
        Keyed item{n.parent, name, key(n.parent, name)};
        item.bytes.insert(item.bytes.end(), rec.begin(), rec.end());
        keyed.push_back(std::move(item));
        // every item's thread: its parent and name, found by its id
        Keyed thread{id, std::u16string(), key(id, std::u16string())};
        std::vector<uint8_t> t(10 + 2 * name.size(), 0);
        put16(&t[0], n.folder ? kPlusFolderThread : kPlusFileThread);
        put32(&t[4], n.parent);
        put16(&t[8], uint16_t(name.size()));
        for (size_t i = 0; i < name.size(); ++i) put16(&t[10 + 2 * i], name[i]);
        thread.bytes.insert(thread.bytes.end(), t.begin(), t.end());
        keyed.push_back(std::move(thread));
    }
    const bool binary = plusBinaryKeys_;
    std::sort(keyed.begin(), keyed.end(), [binary](const Keyed& a, const Keyed& b) {
        if (a.parent != b.parent) return a.parent < b.parent;
        return plusCompareNames(a.name, b.name, binary) < 0;
    });
    std::vector<std::vector<uint8_t>> catalog;
    for (auto& k : keyed) catalog.push_back(std::move(k.bytes));

    // overflow extents: the system's own files' as they were, every file's past eight
    std::map<std::tuple<uint32_t, uint8_t, uint32_t>, std::vector<std::pair<uint32_t, uint32_t>>> overflow;
    for (const auto& [k, list] : plusOverflow_)
        if (std::get<0>(k) < kPlusFirstUserId && std::get<0>(k) != kCatalogFileId &&
            std::get<0>(k) != kPlusExtentsFileId)
            overflow[k] = list;
    for (const auto& [k, f] : plusForks_) {
        uint32_t before = 0;
        for (size_t i = 0; i < f.extents.size(); ++i) {
            if (i >= kPlusExtentsPerRecord && i % kPlusExtentsPerRecord == 0)
                overflow[{k.first, k.second, before}] = std::vector<std::pair<uint32_t, uint32_t>>(
                    f.extents.begin() + long(i), f.extents.begin() + long(std::min(i + kPlusExtentsPerRecord, f.extents.size())));
            before += f.extents[i].second;
        }
    }
    std::vector<std::vector<uint8_t>> extents;
    for (const auto& [k, list] : overflow) {
        // HFSPlusExtentKey: keyLength, forkType, pad, fileID, startBlock; then eight extents
        std::vector<uint8_t> r(12 + 8 * kPlusExtentsPerRecord, 0);
        put16(&r[0], 10);
        r[2] = std::get<1>(k);
        put32(&r[4], std::get<0>(k));
        put32(&r[8], std::get<2>(k));
        putPlusExtents(&r[12], list, 0);
        extents.push_back(std::move(r));
    }
    // the key order: file, then fork, then first block (technote 1150)
    std::sort(extents.begin(), extents.end(), [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        if (get32(&a[4]) != get32(&b[4])) return get32(&a[4]) < get32(&b[4]);
        if (a[2] != b[2]) return a[2] < b[2];
        return get32(&a[8]) < get32(&b[8]);
    });

    // both trees planned before anything is written
    std::vector<PendingWrite> writes;
    if (!writePlusTree(catalog, kVhCatalogFile, &writes, why)) return false;
    if (!writePlusTree(extents, kVhExtentsFile, &writes, why)) return false;
    for (const PendingWrite& w : writes) std::memcpy(at(w.offset), w.bytes.data(), w.bytes.size());

    // the allocation file, bits past the last block clear
    uint32_t freeBlocks = 0;
    for (uint32_t b = 0; b < allocationBlocks_; ++b) freeBlocks += !used(b);
    const PlusFork allocation = plusFork(&plusHeader_[kVhAllocationFile], kPlusAllocationFileId, kPlusDataForkType);
    std::vector<uint8_t> bits = bitmap_;
    if (allocationBlocks_ % 8) bits.back() &= uint8_t(0xFF00u >> (allocationBlocks_ % 8));
    bits.resize(size_t(uint64_t(allocation.totalBlocks) * blockBytes_), 0);
    size_t from = 0;
    for (const auto& [start, count] : allocation.extents)
        for (uint32_t b = 0; b < count && from < bits.size(); ++b, from += blockBytes_)
            std::memcpy(at(plusBase_ + size_t(start + b) * blockBytes_), bits.data() + from, blockBytes_);

    uint8_t* h = plusHeader_.data();
    put32(h + kVhLastMountedVersion, kHappyMacSignature);
    put32(h + kVhModifyDate, now);
    put32(h + kVhWriteCount, get32(h + kVhWriteCount) + 1);
    put32(h + kVhFileCount, files);
    put32(h + kVhFolderCount, folders);
    put32(h + kVhFreeBlocks, freeBlocks);
    put64(h + kVhEncodingsBitmap, encodings);
    plusFreeBlocks_ = freeBlocks;
    std::memcpy(at(plusBase_ + kMdbOffset), h, kVolumeHeaderBytes);
    // the alternate header, 1024 bytes before the volume's end
    const size_t end = plusBase_ ? plusBase_ + size_t(allocationBlocks_) * blockBytes_ : length_;
    if (end >= 2 * kSectorBytes && end <= length_) {
        const uint16_t sig = get16(at(end - 2 * kSectorBytes));
        if (sig == kHfsPlusSignature || sig == kHfsxSignature)
            std::memcpy(at(end - 2 * kSectorBytes), h, kVolumeHeaderBytes);
    }
    // what was written is now what is kept
    for (const auto& [id, n] : nodes_) plusNames_[id] = plusKeyName(id);
    plusOverflow_ = overflow;
    return true;
}

std::vector<std::string> Volume::verifyPlus(LostBlocks lost) const {
    std::vector<std::string> problems;
    auto problem = [&](const std::string& s) { if (problems.size() < 50) problems.push_back(s); };
    std::vector<uint8_t> copy(at(0), at(0) + length_);
    std::string why;
    auto fresh = open(&copy, 0, length_, &why);
    if (!fresh) return {"does not open: " + why};
    const Volume& v = *fresh;
    const uint8_t* h = v.plusHeader_.data();

    // the catalog's leaves in key order, each item with its thread
    const std::vector<uint8_t> tree = v.readPlusFork(v.plusFork(h + kVhCatalogFile, kCatalogFileId, kPlusDataForkType));
    const size_t nodeSize = get16(&tree[kBthNodeSize]);
    std::set<uint32_t> threads;
    bool havePrev = false;
    uint32_t prevParent = 0, leafCount = 0;
    std::u16string prevName;
    for (uint32_t node = get32(&tree[kBthFirstLeaf]); node; node = get32(&tree[size_t(node) * nodeSize])) {
        const uint8_t* nd = &tree[size_t(node) * nodeSize];
        for (unsigned i = 0; i < get16(nd + 10); ++i) {
            const uint8_t* r = nd + get16(nd + nodeSize - 2 * (i + 1));
            const uint32_t parent = get32(r + 2);
            std::u16string name;
            for (unsigned c = 0; c < get16(r + 6); ++c) name += char16_t(get16(r + 8 + 2 * c));
            if (havePrev && (parent < prevParent ||
                             (parent == prevParent && plusCompareNames(prevName, name, v.plusBinaryKeys_) >= 0)))
                problem("catalog out of order at parent " + std::to_string(parent));
            havePrev = true;
            prevParent = parent;
            prevName = name;
            ++leafCount;
            const uint16_t type = get16(r + 2 + get16(r));
            if (type == kPlusFolderThread || type == kPlusFileThread) threads.insert(parent);
        }
    }
    if (leafCount != get32(&tree[kBthLeafRecords])) problem("catalog header counts the wrong number of records");
    uint32_t files = 0, folders = 0;
    for (const auto& [id, n] : v.nodes_) {
        if (!threads.count(id)) problem("item " + std::to_string(id) + " has no thread");
        if (id == kRootFolderId) continue;
        if (!v.nodes_.count(n.parent)) problem("item " + std::to_string(id) + " is in a missing folder");
        if (n.folder) ++folders; else ++files;
        if (id >= get32(h + kVhNextCatalogId)) problem("item " + std::to_string(id) + " is past the next id");
    }
    if (files != get32(h + kVhFileCount) || folders != get32(h + kVhFolderCount))
        problem("volume header counts the wrong number of items");

    // every block owned once, and only owned blocks marked
    std::vector<uint8_t> owned(v.allocationBlocks_, 0);
    auto own = [&](const PlusFork& f, const std::string& what) {
        for (const auto& [start, count] : f.extents)
            for (uint32_t b = 0; b < count; ++b) {
                if (start + b >= v.allocationBlocks_) { problem(what + " runs past the volume"); return; }
                if (owned[start + b]++) problem("block " + std::to_string(start + b) + " has two owners (" + what + ")");
                if (!v.used(start + b)) problem("block " + std::to_string(start + b) + " is in use but free (" + what + ")");
            }
    };
    for (const auto& [k, f] : v.plusForks_) own(f, "file " + std::to_string(k.first));
    const unsigned special[] = {kVhAllocationFile, kVhExtentsFile, kVhCatalogFile, kVhAttributesFile, kVhAttributesFile + 80};
    const uint32_t specialIds[] = {kPlusAllocationFileId, kPlusExtentsFileId, kCatalogFileId, kPlusAttributesFileId, 7};
    for (size_t i = 0; i < 5; ++i) own(v.plusFork(h + special[i], specialIds[i], kPlusDataForkType), "a system file");
    // the bad block file's extents, kept only in the overflow file
    for (const auto& [k, list] : v.plusOverflow_)
        if (std::get<0>(k) == 5) own(PlusFork{0, 0, list}, "the bad blocks");
    uint32_t free = 0;
    for (uint32_t b = 0; b < v.allocationBlocks_; ++b) {
        free += !v.used(b);
        // the volume header's and the alternate's blocks are marked without an owner
        const bool edge = uint64_t(b) * v.blockBytes_ < kMdbOffset + kVolumeHeaderBytes ||
                          (uint64_t(b) + 1) * v.blockBytes_ > uint64_t(v.allocationBlocks_) * v.blockBytes_ - 2 * kSectorBytes;
        if (v.used(b) && !owned[b] && !edge && lost == LostBlocks::Problem)
            problem("block " + std::to_string(b) + " is marked but owned by nothing");
    }
    if (free != get32(h + kVhFreeBlocks)) problem("volume header counts the wrong number of free blocks");
    return problems;
}

// --- a/ux volumes ---

namespace {

// 4.3BSD struct fs, from SBOFF
constexpr size_t kFsSuperblock = 8192;
enum : unsigned {
    kFsSblkno = 8, kFsCblkno = 12, kFsIblkno = 16, kFsDblkno = 20, kFsCgoffset = 24, kFsCgmask = 28,
    kFsTime = 32, kFsSize = 36, kFsNcg = 44, kFsBsize = 48, kFsFsize = 52, kFsFrag = 56, kFsInopb = 120,
    kFsNspf = 124, kFsCsaddr = 152, kFsCssize = 156, kFsNsect = 168, kFsSpc = 172, kFsCpg = 180,
    kFsIpg = 184, kFsFpg = 188, kFsCstotal = 192,
};
// struct csum: cs_ndir, cs_nbfree, cs_nifree, cs_nffree
constexpr unsigned kCsumBytes = 16, kCsumFields = 4;
enum : unsigned { kCsNdir = 0, kCsNbfree = 4, kCsNifree = 8, kCsNffree = 12 };
// 4.2BSD struct cg: fixed arrays, then cg_magic and the free map (a set bit is free)
enum : unsigned {
    kCgTime = 8, kCgNdblk = 20, kCgCs = 24, kCgFrsum = 52, kCgBtot = 84, kCgB = 212, kCgIused = 724,
    kCgMagic = 980, kCgFree = 984,
};
constexpr uint32_t kCgMagicValue = 0x090255;
// MAXFRAG, MAXCPG, NRPOS, MAXIPG
constexpr uint32_t kMaxFrag = 8, kMaxCpg = 32, kRotationalPositions = 8, kMaxIpg = 2048;
// struct dinode, 128 bytes; di_size is a quad
constexpr unsigned kFastInodeBytes = 128;
enum : unsigned {
    kDiMode = 0, kDiNlink = 2, kDiUid = 4, kDiGid = 6, kDiSize = 8, kDiAtime = 16, kDiMtime = 24,
    kDiCtime = 32, kDiDb = 40, kDiBlocks = 104,
};
constexpr unsigned kFastDirect = 12;
// struct direct: d_ino, d_reclen, d_namlen, d_name; never across a DIRBLKSIZ chunk
constexpr unsigned kDirectHeader = 8, kDirectChunk = 512, kFastNameBytes = 255;

// System V struct filsys, at block 1 (512 bytes in)
constexpr size_t kSvSuperblock = 512, kSvSuperblockBytes = 512;
enum : unsigned {
    kSvIsize = 0, kSvFsize = 2, kSvNfree = 6, kSvFree = 8, kSvNinode = 208, kSvInode = 210,
    kSvTime = 414, kSvTfree = 426, kSvTinode = 430, kSvType = 508,
};
// NICFREE and NICINOD; a free-list block is struct fblk: df_nfree, then df_free
constexpr int kSvFreeCache = 50, kSvInodeCache = 100;
// s_type: 1 is 512-byte blocks, 2 is 1024 (Fs1b, Fs2b)
constexpr uint32_t kSvType512 = 1, kSvType1024 = 2;
// struct dinode, 64 bytes: 13 three-byte addresses from 12; inodes start at block 2
constexpr unsigned kSvInodeBytes = 64, kSvInodeStart = 2;
enum : unsigned {
    kSvMode = 0, kSvNlink = 2, kSvUid = 4, kSvGid = 6, kSvSize = 8, kSvAddr = 12, kSvAtime = 52,
    kSvMtime = 56, kSvCtime = 60,
};
constexpr unsigned kSvDirect = 10;
// struct direct: a 2-byte inode number and a 14-byte name
constexpr unsigned kSvDirectBytes = 16, kSvNameBytes = 14;

constexpr uint32_t kRootInode = 2;
constexpr unsigned kIndirectLevels = 3;
constexpr uint16_t kModeType = 0170000, kModeDirectory = 0040000, kModeRegular = 0100000,
                   kModeSymlink = 0120000;
// new items: rw-r--r-- and rwxr-xr-x
constexpr uint16_t kNewFileMode = kModeRegular | 0644, kNewDirectoryMode = kModeDirectory | 0755;
// seconds from 1904 to 1970
constexpr uint32_t kUnixEpochInMacTime = 2082844800u;
// a/ux's header files: resource fork at 512, finder info (finfo, fxinfo) at 480
constexpr uint32_t kDoubleVersion = 0x00010000;
constexpr unsigned kDoubleFiller = 8, kDoubleFinderAt = 480, kDoubleFinderBytes = 32,
                   kDoubleResourceAt = 512;
constexpr unsigned kMaxDirectoryDepth = 256, kMaxVerifyReports = 20;

// root keeps its id; the rest step clear of the reserved ids
uint32_t idForInode(uint32_t inode) { return inode == kRootInode ? kRootFolderId : inode + kFirstUserId; }

// only files, directories and links hold blocks; a device keeps its number there
bool hasBlocks(uint16_t mode) {
    const uint16_t type = mode & kModeType;
    return type == kModeRegular || type == kModeDirectory || type == kModeSymlink;
}

// where inode n lies from the partition's start (fs.h itod, itoo; system v from block 2)
template <class Geometry>
uint64_t inodeOffset(const Geometry& g, bool fast, uint32_t inode) {
    if (fast) {
        const uint32_t group = inode / g.inodesPerGroup, within = inode % g.inodesPerGroup;
        const uint32_t perBlock = g.blockBytes / kFastInodeBytes;
        const uint64_t groupStart = uint64_t(g.fragmentsPerGroup) * group +
                                    uint64_t(g.groupOffset) * (group & ~g.groupMask);
        const uint64_t fragment = groupStart + g.inodeBlock + uint64_t(within / perBlock) * g.fragmentsPerBlock;
        return fragment * g.fragmentBytes + uint64_t(within % perBlock) * kFastInodeBytes;
    }
    const uint32_t perBlock = g.blockBytes / kSvInodeBytes;
    return (kSvInodeStart + uint64_t(inode - 1) / perBlock) * g.blockBytes +
           uint64_t((inode - 1) % perBlock) * kSvInodeBytes;
}

bool fragmentFree(const uint8_t* cg, uint32_t k) { return cg[kCgFree + k / 8] >> (k % 8) & 1; }
void setFragmentFree(uint8_t* cg, uint32_t k, bool free) {
    uint8_t& b = cg[kCgFree + k / 8];
    b = free ? uint8_t(b | 1u << (k % 8)) : uint8_t(b & ~(1u << (k % 8)));
}
bool inodeUsed(const uint8_t* cg, uint32_t k) { return cg[kCgIused + k / 8] >> (k % 8) & 1; }

}  // namespace

bool Volume::loadUnix(Format format, const std::string& partitionName, std::string* why) {
    format_ = format;
    const uint8_t* base = image_->data() + offset_;
    UnixGeometry& g = unix_;
    if (format == Format::UnixFast) {
        const uint8_t* fs = base + kFsSuperblock;
        g.blockBytes = get32(fs + kFsBsize);
        g.fragmentBytes = get32(fs + kFsFsize);
        g.fragmentsPerBlock = get32(fs + kFsFrag);
        g.inodesPerGroup = get32(fs + kFsIpg);
        g.fragmentsPerGroup = get32(fs + kFsFpg);
        g.groupOffset = get32(fs + kFsCgoffset);
        g.groupMask = get32(fs + kFsCgmask);
        g.inodeBlock = get32(fs + kFsIblkno);
        g.groups = get32(fs + kFsNcg);
        g.groupBlock = get32(fs + kFsCblkno);
        g.dataBlock = get32(fs + kFsDblkno);
        g.superblockBlock = get32(fs + kFsSblkno);
        g.sectorsPerTrack = get32(fs + kFsNsect);
        g.sectorsPerCylinder = get32(fs + kFsSpc);
        g.sectorsPerFragment = get32(fs + kFsNspf);
        g.summaryAddress = get32(fs + kFsCsaddr);
        g.summaryBytes = get32(fs + kFsCssize);
        g.fragments = get32(fs + kFsSize);
        const bool sane = g.fragmentBytes >= 512 && g.blockBytes >= g.fragmentBytes &&
                          g.blockBytes <= 65536 && g.fragmentsPerBlock * g.fragmentBytes == g.blockBytes &&
                          get32(fs + kFsInopb) == g.blockBytes / kFastInodeBytes &&
                          g.inodesPerGroup && g.fragmentsPerGroup && g.groups &&
                          uint64_t(g.groups) * g.inodesPerGroup < (1u << 28) && g.superblockBlock;
        if (!sane) {
            say(why, "The A/UX volume's superblock is damaged.");
            return false;
        }
        g.inodes = g.groups * g.inodesPerGroup;
        blockBytes_ = g.fragmentBytes;
        allocationBlocks_ = g.fragments;
        // the summaries of every group: free blocks and fragments
        const uint64_t at = uint64_t(g.summaryAddress) * g.fragmentBytes;
        const bool summary = at + uint64_t(g.groups) * kCsumBytes <= length_ &&
                             g.summaryBytes >= g.groups * kCsumBytes;
        if (summary)
            for (uint32_t c = 0; c < g.groups; ++c) {
                const uint8_t* cs = base + at + size_t(c) * kCsumBytes;
                unixFreeBytes_ += uint64_t(get32(cs + kCsNbfree)) * g.blockBytes +
                                  uint64_t(get32(cs + kCsNffree)) * g.fragmentBytes;
            }
        // writing needs 4.2's fixed cylinder group and every group's magic number
        shortImage_ = uint64_t(g.fragments) * g.fragmentBytes > length_;
        bool layout = summary && g.fragmentsPerBlock <= kMaxFrag && get32(fs + kFsCpg) <= kMaxCpg &&
                      g.inodesPerGroup <= kMaxIpg && g.fragmentsPerGroup % g.fragmentsPerBlock == 0 &&
                      kCgFree + (g.fragmentsPerGroup + 7) / 8 <= g.blockBytes && g.sectorsPerTrack &&
                      g.sectorsPerCylinder && g.sectorsPerFragment;
        for (uint32_t c = 0; layout && c < g.groups; ++c) {
            const uint64_t cg = (unixGroupBase(c) + g.groupBlock) * g.fragmentBytes;
            layout = cg + g.blockBytes <= length_ && get32(base + cg + kCgMagic) == kCgMagicValue;
        }
        writable_ = layout && !shortImage_;
    } else {
        const uint8_t* sb = base + kSvSuperblock;
        const uint32_t type = get32(sb + kSvType);
        g.blockBytes = type == kSvType512 ? 512u : type == kSvType1024 ? 1024u : 0u;
        const uint32_t inodeBlocks = get16(sb + kSvIsize);
        if (!g.blockBytes || inodeBlocks <= kSvInodeStart) {
            say(why, "The A/UX volume's superblock is damaged.");
            return false;
        }
        g.fragmentBytes = g.blockBytes;
        g.fragmentsPerBlock = 1;
        g.firstDataBlock = inodeBlocks;
        g.fragments = get32(sb + kSvFsize);
        // inodes from block 2 to s_isize
        g.inodes = (inodeBlocks - kSvInodeStart) * (g.blockBytes / kSvInodeBytes);
        blockBytes_ = g.blockBytes;
        allocationBlocks_ = g.fragments;
        unixFreeBytes_ = uint64_t(get32(sb + kSvTfree)) * g.blockBytes;
        shortImage_ = uint64_t(g.fragments) * g.blockBytes > length_;
        const int16_t nfree = int16_t(get16(sb + kSvNfree)), ninode = int16_t(get16(sb + kSvNinode));
        writable_ = !shortImage_ && g.firstDataBlock < g.fragments && nfree >= 0 && nfree <= kSvFreeCache &&
                    ninode >= 0 && ninode <= kSvInodeCache;
    }

    // the tree, from the root directory down
    auto mac = [](uint32_t seconds) { return seconds ? seconds + kUnixEpochInMacTime : 0u; };
    auto folderRecord = [&](const UnixInode& i) {
        std::vector<uint8_t> rec(kDirRecordBytes);
        rec[kRecType] = kDirRecord;
        put32(&rec[kDirCrDat], mac(i.modified));
        put32(&rec[kDirMdDat], mac(i.modified));
        return rec;
    };
    const auto root = unixInode(kRootInode);
    if (!root || (root->mode & kModeType) != kModeDirectory) {
        say(why, "The A/UX volume's root directory is missing.");
        return false;
    }
    nodes_[kRootFolderId] = CatalogNode{kRootParentId, partitionName.empty() ? "A/UX" : partitionName,
                                        true, folderRecord(*root)};
    unixFiles_[kRootFolderId] = kRootInode;
    std::set<uint32_t> seen{kRootInode};
    uint32_t nextLink = idForInode(g.inodes) + 1;
    std::vector<std::pair<uint32_t, uint32_t>> pending{{kRootFolderId, kRootInode}};
    while (!pending.empty()) {
        const auto [folder, dirInode] = pending.back();
        pending.pop_back();
        const std::vector<UnixName> names = unixDirectory(dirInode);
        // a/ux keeps a mac file's finder info and resource fork in %name
        std::set<std::string> plain;
        for (const auto& n : names) plain.insert(n.name);
        std::map<std::string, uint32_t> doubles;
        for (const auto& n : names)
            if (n.name.size() > 1 && n.name[0] == '%' && plain.count(n.name.substr(1)))
                if (const auto i = unixInode(n.inode); i && (i->mode & kModeType) == kModeRegular) {
                    const std::vector<uint8_t> head = readUnixFile(*i, kDoubleEntries);
                    if (head.size() >= 4 && get32(head.data()) == kAppleDoubleMagic)
                        doubles[n.name.substr(1)] = n.inode;
                }
        uint16_t valence = 0;
        for (const auto& [inode, name] : names) {
            if (name.empty() || name == "." || name == "..") continue;
            if (name[0] == '%' && doubles.count(name.substr(1))) continue;
            const auto i = unixInode(inode);
            if (!i) continue;
            const bool directory = (i->mode & kModeType) == kModeDirectory;
            if (directory && seen.count(inode)) continue;
            // a second link to a file is a second entry
            const uint32_t id = seen.insert(inode).second ? idForInode(inode) : nextLink++;
            unixFiles_[id] = inode;
            ++valence;
            std::vector<uint8_t> rec;
            if (directory) {
                rec = folderRecord(*i);
                put32(&rec[kDirDirID], id);
                pending.emplace_back(id, inode);
            } else {
                rec.assign(kFileRecordBytes, 0);
                rec[kRecType] = kFileRecord;
                put32(&rec[kFilFlNum], id);
                const uint32_t length = uint32_t(std::min<uint64_t>(i->size, 0xFFFFFFFFu));
                put32(&rec[kFilLgLen], length);
                put32(&rec[kFilPyLen], format == Format::UnixFast
                                           ? uint32_t(std::min<uint64_t>(uint64_t(i->sectors) * 512, 0xFFFFFFFFu))
                                           : uint32_t((uint64_t(length) + g.blockBytes - 1) / g.blockBytes * g.blockBytes));
                put32(&rec[kFilCrDat], mac(i->modified));
                put32(&rec[kFilMdDat], mac(i->modified));
            }
            if (const auto d = doubles.find(name); d != doubles.end()) {
                unixDoubles_[id] = d->second;
                if (const auto h = unixInode(d->second)) {
                    const std::vector<uint8_t> header = readUnixFile(*h, length_);
                    if (const auto info = appleDoubleEntry(header, kDoubleFinderInfo); info && info->second >= 32) {
                        std::memcpy(&rec[directory ? unsigned(kDirUsrInfo) : unsigned(kFilUsrWds)], &header[info->first], 16);
                        std::memcpy(&rec[directory ? unsigned(kDirFndrInfo) : unsigned(kFilFndrInfo)],
                                    &header[info->first + 16], 16);
                    }
                    if (const auto fork = appleDoubleEntry(header, kDoubleResourceFork); fork && !directory) {
                        put32(&rec[kFilRLgLen], uint32_t(fork->second));
                        put32(&rec[kFilRPyLen], uint32_t(fork->second));
                    }
                }
            }
            nodes_[id] = CatalogNode{folder, name, directory, std::move(rec)};
        }
        put16(&nodes_[folder].record[kDirVal], valence);
    }
    name_ = nodes_[kRootFolderId].name;
    return true;
}

std::optional<Volume::UnixInode> Volume::unixInode(uint32_t inode) const {
    const UnixGeometry& g = unix_;
    const bool fast = format_ == Format::UnixFast;
    if (inode == 0 || inode > g.inodes || (fast && inode == g.inodes)) return std::nullopt;
    const uint64_t at = inodeOffset(g, fast, inode);
    if (at + (fast ? kFastInodeBytes : kSvInodeBytes) > length_) return std::nullopt;
    const uint8_t* d = image_->data() + offset_ + at;
    UnixInode i;
    if (fast) {
        i.mode = get16(d + kDiMode);
        i.links = get16(d + kDiNlink);
        i.owner = get16(d + kDiUid);
        i.group = get16(d + kDiGid);
        i.size = uint64_t(get32(d + kDiSize)) << 32 | get32(d + kDiSize + 4);
        i.modified = get32(d + kDiMtime);
        i.changed = get32(d + kDiCtime);
        i.sectors = get32(d + kDiBlocks);
        for (unsigned k = 0; k < kFastDirect + kIndirectLevels; ++k) i.direct[k] = get32(d + kDiDb + 4 * k);
    } else {
        i.mode = get16(d + kSvMode);
        i.links = get16(d + kSvNlink);
        i.owner = get16(d + kSvUid);
        i.group = get16(d + kSvGid);
        i.size = get32(d + kSvSize);
        i.modified = get32(d + kSvMtime);
        i.changed = get32(d + kSvCtime);
        // three bytes each, most significant first
        for (unsigned k = 0; k < kSvDirect + kIndirectLevels; ++k) {
            const uint8_t* a = d + kSvAddr + 3 * k;
            i.direct[k] = uint32_t(a[0]) << 16 | uint32_t(a[1]) << 8 | a[2];
        }
    }
    return i;
}

std::vector<uint8_t> Volume::readUnixFile(const UnixInode& inode, uint64_t limit) const {
    const UnixGeometry& g = unix_;
    const bool fast = format_ == Format::UnixFast;
    const uint8_t* base = image_->data() + offset_;
    // a block address in fragments (berkeley) or blocks (system v)
    auto byteOf = [&](uint32_t address) { return uint64_t(address) * (fast ? g.fragmentBytes : g.blockBytes); };
    const uint64_t size = std::min({inode.size, limit, uint64_t(length_)});
    std::vector<uint8_t> out(size_t(size), 0);
    if (!hasBlocks(inode.mode)) return out;
    const uint32_t direct = fast ? kFastDirect : kSvDirect;
    const uint64_t perIndirect = g.blockBytes / 4;
    // the address of the file's block n; 0 is a hole
    auto address = [&](uint64_t n) -> uint32_t {
        if (n < direct) return inode.direct[size_t(n)];
        n -= direct;
        uint64_t span = perIndirect;
        for (unsigned level = 0; level < kIndirectLevels; ++level, span *= perIndirect) {
            if (n >= span) { n -= span; continue; }
            uint32_t at = inode.direct[direct + level];
            for (uint64_t below = span / perIndirect;; below /= perIndirect) {
                if (!at || byteOf(at) + g.blockBytes > length_) return 0;
                at = get32(base + byteOf(at) + (n / below) * 4);
                n %= below;
                if (below == 1) return at;
            }
        }
        return 0;
    };
    for (uint64_t n = 0; n * g.blockBytes < size; ++n) {
        const uint64_t from = n * g.blockBytes;
        const uint64_t count = std::min<uint64_t>(g.blockBytes, size - from);
        const uint32_t at = address(n);
        if (!at || byteOf(at) + count > length_) continue;
        std::memcpy(out.data() + from, base + byteOf(at), size_t(count));
    }
    return out;
}

std::vector<std::pair<uint32_t, uint32_t>> Volume::unixBlocks(const UnixInode& inode) const {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    if (!hasBlocks(inode.mode)) return out;
    const UnixGeometry& g = unix_;
    const bool fast = format_ == Format::UnixFast;
    const uint8_t* base = image_->data() + offset_;
    const uint32_t whole = fast ? g.fragmentsPerBlock : 1;
    const uint32_t unit = fast ? g.fragmentBytes : g.blockBytes;
    const uint32_t direct = fast ? kFastDirect : kSvDirect;
    for (uint32_t n = 0; n < direct; ++n) {
        const uint32_t a = inode.direct[n];
        if (!a) continue;
        // the last direct block holds only the fragments it needs (fs.h blksize)
        uint32_t fragments = whole;
        const uint64_t from = uint64_t(n) * g.blockBytes;
        if (fast && inode.size > from && inode.size - from < g.blockBytes)
            fragments = uint32_t((inode.size - from + unit - 1) / unit);
        out.emplace_back(a, fragments);
    }
    const uint64_t perIndirect = g.blockBytes / 4;
    std::function<void(uint32_t, unsigned)> walk = [&](uint32_t at, unsigned level) {
        out.emplace_back(at, whole);
        const uint64_t byte = uint64_t(at) * unit;
        if (byte + g.blockBytes > length_) return;
        for (uint64_t k = 0; k < perIndirect; ++k)
            if (const uint32_t a = get32(base + byte + 4 * k)) {
                if (level) walk(a, level - 1);
                else out.emplace_back(a, whole);
            }
    };
    for (unsigned level = 0; level < kIndirectLevels; ++level)
        if (inode.direct[direct + level]) walk(inode.direct[direct + level], level);
    return out;
}

std::vector<Volume::UnixName> Volume::unixDirectory(uint32_t inode) const {
    std::vector<UnixName> names;
    const auto dir = unixInode(inode);
    if (!dir || (dir->mode & kModeType) != kModeDirectory) return names;
    const std::vector<uint8_t> bytes = readUnixFile(*dir, length_);
    if (format_ == Format::UnixFast) {
        for (size_t at = 0; at + kDirectHeader <= bytes.size();) {
            const uint32_t n = get32(&bytes[at]);
            const unsigned record = get16(&bytes[at + 4]), length = get16(&bytes[at + 6]);
            if (record < kDirectHeader || at + record > bytes.size() || kDirectHeader + length > record) break;
            if (n) names.push_back({n, std::string(reinterpret_cast<const char*>(&bytes[at + kDirectHeader]), length)});
            at += record;
        }
    } else {
        for (size_t at = 0; at + kSvDirectBytes <= bytes.size(); at += kSvDirectBytes) {
            const uint32_t n = get16(&bytes[at]);
            const char* s = reinterpret_cast<const char*>(&bytes[at + 2]);
            if (n) names.push_back({n, std::string(s, strnlen(s, kSvNameBytes))});
        }
    }
    return names;
}

std::optional<uint32_t> Volume::unixInodeOf(uint32_t id) const {
    const auto it = unixFiles_.find(id);
    if (it == unixFiles_.end()) return std::nullopt;
    return it->second;
}

// --- a/ux: writing ---

uint8_t* Volume::unixTouch(uint64_t at, size_t bytes) {
    uint8_t* p = image_->data() + offset_ + at;
    if (unixLogging_) unixUndo_.emplace_back(at, std::vector<uint8_t>(p, p + bytes));
    return p;
}

bool Volume::unixChange(const std::function<bool(std::string*)>& change, std::string* why) {
    const UnixGeometry& g = unix_;
    unixUndo_.clear();
    unixLogging_ = true;
    const bool ok = change(why);
    if (ok && format_ == Format::UnixFast) {
        // fs_cstotal: the sums of every group's summary
        uint32_t total[kCsumFields] = {};
        const uint8_t* sums = image_->data() + offset_ + uint64_t(g.summaryAddress) * g.fragmentBytes;
        for (uint32_t c = 0; c < g.groups; ++c)
            for (unsigned k = 0; k < kCsumFields; ++k) total[k] += get32(sums + c * kCsumBytes + 4 * k);
        uint8_t* fs = unixTouch(kFsSuperblock, kFsCstotal + kCsumBytes);
        for (unsigned k = 0; k < kCsumFields; ++k) put32(fs + kFsCstotal + 4 * k, total[k]);
        put32(fs + kFsTime, unixNow());
    } else if (ok) {
        put32(unixTouch(kSvSuperblock + kSvTime, 4), unixNow());
    }
    unixLogging_ = false;
    if (!ok)  // the first copy of each range is the original: restore newest first
        for (auto it = unixUndo_.rbegin(); it != unixUndo_.rend(); ++it)
            std::memcpy(image_->data() + offset_ + it->first, it->second.data(), it->second.size());
    unixUndo_.clear();
    unixUndo_.shrink_to_fit();
    if (!ok) return false;
    const std::string name = name_;
    nodes_.clear();
    unixFiles_.clear();
    unixDoubles_.clear();
    unixFreeBytes_ = 0;
    return loadUnix(format_, name, why);
}

uint32_t Volume::unixNow() const { return uint32_t(std::time(nullptr)); }

bool Volume::unixNameUsable(const std::string& name, bool withHeader, std::string* why) const {
    if (name.empty()) { say(why, "A name cannot be empty."); return false; }
    if (name.find('/') != std::string::npos || name.find('\0') != std::string::npos) {
        say(why, "An A/UX name cannot contain a slash.");
        return false;
    }
    if (name == "." || name == "..") { say(why, "That name is reserved on an A/UX volume."); return false; }
    // the % header file's name takes one more
    const size_t limit = (format_ == Format::UnixFast ? kFastNameBytes : kSvNameBytes) - (withHeader ? 1 : 0);
    if (name.size() > limit) {
        say(why, "That name is too long: here it can have at most " + std::to_string(limit) + " characters.");
        return false;
    }
    return true;
}

bool Volume::unixNameTaken(uint32_t folderInode, const std::string& name, const std::string& except) const {
    for (const auto& n : unixDirectory(folderInode)) {
        if (!except.empty() && (n.name == except || n.name == "%" + except)) continue;
        if (n.name == name || n.name == "%" + name) return true;
    }
    return false;
}

void Volume::unixPutInode(uint32_t inode, const UnixInode& i) {
    const bool fast = format_ == Format::UnixFast;
    uint8_t* d = unixTouch(inodeOffset(unix_, fast, inode), fast ? kFastInodeBytes : kSvInodeBytes);
    if (fast) {
        put16(d + kDiMode, i.mode);
        put16(d + kDiNlink, i.links);
        put16(d + kDiUid, i.owner);
        put16(d + kDiGid, i.group);
        put32(d + kDiSize, uint32_t(i.size >> 32));
        put32(d + kDiSize + 4, uint32_t(i.size));
        put32(d + kDiAtime, i.modified);
        put32(d + kDiMtime, i.modified);
        put32(d + kDiCtime, i.changed);
        for (unsigned k = 0; k < kFastDirect + kIndirectLevels; ++k) put32(d + kDiDb + 4 * k, i.direct[k]);
        put32(d + kDiBlocks, i.sectors);
        return;
    }
    put16(d + kSvMode, i.mode);
    put16(d + kSvNlink, i.links);
    put16(d + kSvUid, i.owner);
    put16(d + kSvGid, i.group);
    put32(d + kSvSize, uint32_t(i.size));
    for (unsigned k = 0; k < kSvDirect + kIndirectLevels; ++k) {
        uint8_t* a = d + kSvAddr + 3 * k;
        a[0] = uint8_t(i.direct[k] >> 16);
        a[1] = uint8_t(i.direct[k] >> 8);
        a[2] = uint8_t(i.direct[k]);
    }
    put32(d + kSvAtime, i.modified);
    put32(d + kSvMtime, i.modified);
    put32(d + kSvCtime, i.changed);
}

uint64_t Volume::unixGroupBase(uint32_t group) const {
    // cgbase plus the stagger (fs.h cgstart)
    const UnixGeometry& g = unix_;
    return uint64_t(g.fragmentsPerGroup) * group + uint64_t(g.groupOffset) * (group & ~g.groupMask);
}

uint8_t* Volume::unixGroup(uint32_t group) {
    return unixTouch((unixGroupBase(group) + unix_.groupBlock) * unix_.fragmentBytes, unix_.blockBytes);
}

void Volume::unixFastCount(uint32_t group, unsigned field, int32_t delta) {
    uint8_t* cs = unixGroup(group) + kCgCs + field;
    put32(cs, get32(cs) + uint32_t(delta));
    uint8_t* sum = unixTouch(uint64_t(unix_.summaryAddress) * unix_.fragmentBytes +
                                 uint64_t(group) * kCsumBytes + field, 4);
    put32(sum, get32(sum) + uint32_t(delta));
}

void Volume::unixFastAdjust(uint32_t group, uint32_t block, const std::function<void(uint8_t*)>& change) {
    const UnixGeometry& g = unix_;
    uint8_t* cg = unixGroup(group);
    // the block's cylinder and rotational position (fs.h cbtocylno, cbtorpos)
    const uint32_t cylinder = block * g.sectorsPerFragment / g.sectorsPerCylinder;
    const uint32_t position = block * g.sectorsPerFragment % g.sectorsPerTrack * kRotationalPositions / g.sectorsPerTrack;
    auto add32 = [](uint8_t* p, int32_t d) { put32(p, get32(p) + uint32_t(d)); };
    auto account = [&](int32_t sign) {
        uint32_t free = 0;
        for (uint32_t k = 0; k < g.fragmentsPerBlock; ++k) free += fragmentFree(cg, block + k);
        if (free == g.fragmentsPerBlock) {
            unixFastCount(group, kCsNbfree, sign);
            if (cylinder < kMaxCpg) {
                add32(cg + kCgBtot + 4 * cylinder, sign);
                uint8_t* b = cg + kCgB + 2 * (cylinder * kRotationalPositions + position);
                put16(b, uint16_t(get16(b) + sign));
            }
            return;
        }
        unixFastCount(group, kCsNffree, sign * int32_t(free));
        // each run of free fragments in a partial block (fragacct)
        for (uint32_t k = 0, run = 0; k <= g.fragmentsPerBlock; ++k) {
            if (k < g.fragmentsPerBlock && fragmentFree(cg, block + k)) { ++run; continue; }
            if (run) add32(cg + kCgFrsum + 4 * run, sign);
            run = 0;
        }
    };
    account(-1);
    change(cg);
    account(+1);
    put32(cg + kCgTime, unixNow());
}

std::optional<uint32_t> Volume::unixAllocateBlock(uint32_t fragments, uint32_t near) {
    const UnixGeometry& g = unix_;
    const uint8_t* base = image_->data() + offset_;
    if (format_ == Format::UnixSystemV) {
        // the superblock's list; its first entry names the next list's block (alloc)
        uint8_t* sb = unixTouch(kSvSuperblock, kSvSuperblockBytes);
        int nfree = int16_t(get16(sb + kSvNfree));
        if (nfree <= 0 || nfree > kSvFreeCache) return std::nullopt;
        const uint32_t block = get32(sb + kSvFree + 4 * --nfree);
        if (block < g.firstDataBlock || block >= g.fragments) return std::nullopt;
        if (nfree == 0) {
            const uint8_t* next = base + uint64_t(block) * g.blockBytes;
            nfree = int32_t(get32(next));
            if (nfree < 0 || nfree > kSvFreeCache) return std::nullopt;
            std::memcpy(sb + kSvFree, next + 4, 4 * kSvFreeCache);
        }
        put16(sb + kSvNfree, uint16_t(nfree));
        put32(sb + kSvTfree, get32(sb + kSvTfree) - 1);
        return block;
    }
    // a whole block, or a run of fragments: a broken block first, then a whole one
    for (uint32_t n = 0; n < g.groups; ++n) {
        const uint32_t group = (near + n) % g.groups;
        const uint8_t* cg = base + (unixGroupBase(group) + g.groupBlock) * g.fragmentBytes;
        const uint32_t blocks = std::min(get32(cg + kCgNdblk), g.fragmentsPerGroup) / g.fragmentsPerBlock;
        std::optional<uint32_t> whole, part;
        uint32_t partAt = 0;
        for (uint32_t b = 0; b < blocks && !part; ++b) {
            const uint32_t block = b * g.fragmentsPerBlock;
            uint32_t free = 0;
            for (uint32_t k = 0; k < g.fragmentsPerBlock; ++k) free += fragmentFree(cg, block + k);
            if (free == g.fragmentsPerBlock) {
                if (!whole) whole = block;
                if (fragments == g.fragmentsPerBlock) break;
                continue;
            }
            if (fragments == g.fragmentsPerBlock || free < fragments) continue;
            for (uint32_t k = 0, run = 0; k < g.fragmentsPerBlock; ++k) {
                run = fragmentFree(cg, block + k) ? run + 1 : 0;
                if (run == fragments) {
                    part = block;
                    partAt = k + 1 - fragments;
                    break;
                }
            }
        }
        if (!part && !whole) continue;
        const uint32_t block = part ? *part : *whole, first = part ? partAt : 0;
        unixFastAdjust(group, block, [&](uint8_t* c) {
            for (uint32_t k = 0; k < fragments; ++k) setFragmentFree(c, block + first + k, false);
        });
        return uint32_t(uint64_t(g.fragmentsPerGroup) * group + block + first);
    }
    return std::nullopt;
}

void Volume::unixFreeBlock(uint32_t address, uint32_t fragments) {
    const UnixGeometry& g = unix_;
    if (format_ == Format::UnixSystemV) {
        if (address < g.firstDataBlock || address >= g.fragments) return;
        // a full list moves into the freed block (free)
        uint8_t* sb = unixTouch(kSvSuperblock, kSvSuperblockBytes);
        int nfree = int16_t(get16(sb + kSvNfree));
        if (nfree <= 0) {
            nfree = 1;
            put32(sb + kSvFree, 0);
        }
        if (nfree >= kSvFreeCache) {
            uint8_t* b = unixTouch(uint64_t(address) * g.blockBytes, g.blockBytes);
            std::memset(b, 0, g.blockBytes);
            put32(b, uint32_t(nfree));
            std::memcpy(b + 4, sb + kSvFree, 4 * kSvFreeCache);
            nfree = 0;
        }
        put32(sb + kSvFree + 4 * nfree++, address);
        put16(sb + kSvNfree, uint16_t(nfree));
        put32(sb + kSvTfree, get32(sb + kSvTfree) + 1);
        return;
    }
    if (uint64_t(address) + fragments > g.fragments) return;
    const uint32_t group = address / g.fragmentsPerGroup, within = address % g.fragmentsPerGroup;
    const uint32_t block = within - within % g.fragmentsPerBlock;
    unixFastAdjust(group, block, [&](uint8_t* c) {
        for (uint32_t k = 0; k < fragments; ++k) setFragmentFree(c, within + k, true);
    });
}

std::optional<uint32_t> Volume::unixAllocateInode(bool directory, uint32_t near) {
    const UnixGeometry& g = unix_;
    const uint8_t* base = image_->data() + offset_;
    if (format_ == Format::UnixSystemV) {
        // the superblock's cache, refilled from the inode list when empty (ialloc)
        uint8_t* sb = unixTouch(kSvSuperblock, kSvSuperblockBytes);
        for (;;) {
            int count = int16_t(get16(sb + kSvNinode));
            if (count <= 0 || count > kSvInodeCache) {
                count = 0;
                for (uint32_t n = kRootInode + 1; n <= g.inodes && count < kSvInodeCache; ++n)
                    if (get16(base + inodeOffset(g, false, n) + kSvMode) == 0)
                        put16(sb + kSvInode + 2 * count++, uint16_t(n));
                if (!count) {
                    put16(sb + kSvNinode, 0);
                    return std::nullopt;
                }
            }
            const uint32_t inode = get16(sb + kSvInode + 2 * --count);
            put16(sb + kSvNinode, uint16_t(count));
            if (inode <= kRootInode || inode > g.inodes || get16(base + inodeOffset(g, false, inode) + kSvMode))
                continue;
            put16(sb + kSvTinode, uint16_t(get16(sb + kSvTinode) - 1));
            std::memset(unixTouch(inodeOffset(g, false, inode), kSvInodeBytes), 0, kSvInodeBytes);
            return inode;
        }
    }
    std::vector<uint32_t> order;
    if (directory) {
        // a new directory goes where directories are fewest, among groups with free inodes to spare (dirpref)
        const uint8_t* sums = base + uint64_t(g.summaryAddress) * g.fragmentBytes;
        uint64_t freeInodes = 0;
        for (uint32_t c = 0; c < g.groups; ++c) freeInodes += get32(sums + c * kCsumBytes + kCsNifree);
        std::optional<uint32_t> best;
        for (uint32_t c = 0; c < g.groups; ++c) {
            const uint8_t* cs = sums + c * kCsumBytes;
            if (uint64_t(get32(cs + kCsNifree)) * g.groups < freeInodes) continue;
            if (!best || get32(cs + kCsNdir) < get32(sums + *best * kCsumBytes + kCsNdir)) best = c;
        }
        if (best) order.push_back(*best);
    }
    for (uint32_t n = 0; n < g.groups; ++n) order.push_back((near + n) % g.groups);
    for (const uint32_t group : order) {
        const uint8_t* cg = base + (unixGroupBase(group) + g.groupBlock) * g.fragmentBytes;
        if (!get32(cg + kCgCs + kCsNifree)) continue;
        for (uint32_t k = 0; k < g.inodesPerGroup; ++k) {
            const uint32_t inode = group * g.inodesPerGroup + k;
            if (inode <= kRootInode || inodeUsed(cg, k)) continue;
            if (get16(base + inodeOffset(g, true, inode) + kDiMode)) continue;
            unixGroup(group)[kCgIused + k / 8] |= uint8_t(1u << (k % 8));
            unixFastCount(group, kCsNifree, -1);
            if (directory) unixFastCount(group, kCsNdir, 1);
            std::memset(unixTouch(inodeOffset(g, true, inode), kFastInodeBytes), 0, kFastInodeBytes);
            return inode;
        }
    }
    return std::nullopt;
}

void Volume::unixFreeInode(uint32_t inode, bool directory) {
    const UnixGeometry& g = unix_;
    const bool fast = format_ == Format::UnixFast;
    const unsigned bytes = fast ? kFastInodeBytes : kSvInodeBytes;
    std::memset(unixTouch(inodeOffset(g, fast, inode), bytes), 0, bytes);
    if (!fast) {
        uint8_t* sb = unixTouch(kSvSuperblock, kSvSuperblockBytes);
        const int count = int16_t(get16(sb + kSvNinode));
        if (count >= 0 && count < kSvInodeCache) {
            put16(sb + kSvInode + 2 * count, uint16_t(inode));
            put16(sb + kSvNinode, uint16_t(count + 1));
        }
        put16(sb + kSvTinode, uint16_t(get16(sb + kSvTinode) + 1));
        return;
    }
    const uint32_t group = inode / g.inodesPerGroup, k = inode % g.inodesPerGroup;
    unixGroup(group)[kCgIused + k / 8] &= uint8_t(~(1u << (k % 8)));
    unixFastCount(group, kCsNifree, 1);
    if (directory) unixFastCount(group, kCsNdir, -1);
}

void Volume::unixRelease(uint32_t inode) {
    auto i = unixInode(inode);
    if (!i || !hasBlocks(i->mode)) return;
    for (const auto& [address, fragments] : unixBlocks(*i)) unixFreeBlock(address, fragments);
    i->direct.fill(0);
    i->size = 0;
    i->sectors = 0;
    unixPutInode(inode, *i);
}

bool Volume::unixStore(uint32_t inode, const std::vector<uint8_t>& bytes, std::string* why) {
    unixRelease(inode);
    auto i = unixInode(inode);
    if (!i) { say(why, "The A/UX volume is damaged."); return false; }
    const UnixGeometry& g = unix_;
    const bool fast = format_ == Format::UnixFast;
    const uint32_t whole = fast ? g.fragmentsPerBlock : 1;
    const uint32_t unit = fast ? g.fragmentBytes : g.blockBytes;
    const uint32_t direct = fast ? kFastDirect : kSvDirect;
    const uint64_t perIndirect = g.blockBytes / 4;
    const uint32_t near = fast ? inode / g.inodesPerGroup : 0;
    uint8_t* base = image_->data() + offset_;
    // a cleared block or run of fragments, counted in di_blocks
    auto take = [&](uint32_t fragments) -> uint32_t {
        const auto a = unixAllocateBlock(fragments, near);
        if (!a) return 0;
        std::memset(unixTouch(uint64_t(*a) * unit, size_t(fragments) * unit), 0, size_t(fragments) * unit);
        if (fast) i->sectors += fragments * g.sectorsPerFragment;
        return *a;
    };
    auto full = [&] {
        say(why, "There is not enough room on the disk.");
        return false;
    };
    for (uint64_t n = 0; n * g.blockBytes < bytes.size(); ++n) {
        const uint64_t from = n * g.blockBytes;
        const size_t count = size_t(std::min<uint64_t>(g.blockBytes, bytes.size() - from));
        // only a direct block may end in fragments
        const uint32_t fragments = n < direct && count < g.blockBytes ? uint32_t((count + unit - 1) / unit) : whole;
        const uint32_t a = take(fragments);
        if (!a) return full();
        std::memcpy(base + uint64_t(a) * unit, bytes.data() + from, count);
        if (n < direct) {
            i->direct[size_t(n)] = a;
            continue;
        }
        // through the indirect blocks, made as they are needed
        uint64_t m = n - direct, span = perIndirect;
        unsigned level = 0;
        for (; level < kIndirectLevels && m >= span; ++level) {
            m -= span;
            span *= perIndirect;
        }
        if (level == kIndirectLevels) {
            say(why, "The file is too large for this A/UX volume.");
            return false;
        }
        uint32_t& top = i->direct[direct + level];
        if (!top && !(top = take(whole))) return full();
        uint32_t at = top;
        for (uint64_t below = span / perIndirect;; below /= perIndirect) {
            uint8_t* slot = base + uint64_t(at) * unit + (m / below) * 4;
            m %= below;
            if (below == 1) {
                put32(slot, a);
                break;
            }
            uint32_t child = get32(slot);
            if (!child) {
                if (!(child = take(whole))) return full();
                put32(slot, child);
            }
            at = child;
        }
    }
    i->size = bytes.size();
    i->modified = i->changed = unixNow();
    unixPutInode(inode, *i);
    return true;
}

bool Volume::unixWriteDirectory(uint32_t inode, const std::vector<UnixName>& names, std::string* why) {
    std::vector<uint8_t> out;
    if (format_ == Format::UnixFast) {
        // the last entry of each chunk reaches to the chunk's end
        size_t chunk = 0, last = 0;
        bool open = false;
        auto close = [&] {
            put16(&out[last + 4], uint16_t(chunk + kDirectChunk - last));
            out.resize(chunk + kDirectChunk, 0);
            chunk += kDirectChunk;
            open = false;
        };
        for (const auto& n : names) {
            const size_t record = kDirectHeader + ((n.name.size() + 1 + 3) & ~size_t(3));
            if (open && out.size() + record > chunk + kDirectChunk) close();
            last = out.size();
            out.resize(last + record, 0);
            put32(&out[last], n.inode);
            put16(&out[last + 4], uint16_t(record));
            put16(&out[last + 6], uint16_t(n.name.size()));
            std::memcpy(&out[last + kDirectHeader], n.name.data(), n.name.size());
            open = true;
        }
        if (open) close();
    } else {
        for (const auto& n : names) {
            const size_t at = out.size();
            out.resize(at + kSvDirectBytes, 0);
            put16(&out[at], uint16_t(n.inode));
            std::memcpy(&out[at + 2], n.name.data(), std::min<size_t>(n.name.size(), kSvNameBytes));
        }
    }
    return unixStore(inode, out, why);
}

bool Volume::unixWriteHeader(uint32_t folderInode, const std::string& name, const uint8_t* finderInfo,
                             const std::vector<uint8_t>* resource, std::string* why) {
    const std::string headerName = "%" + name;
    const size_t forkBytes = resource ? resource->size() : 0;
    // as a/ux writes it: the resource fork's entry, then the finder info's
    std::vector<uint8_t> h(kDoubleResourceAt + forkBytes, 0);
    put32(&h[0], kAppleDoubleMagic);
    put32(&h[4], kDoubleVersion);
    std::memcpy(&h[kDoubleFiller], "Macintosh       ", 16);
    put16(&h[kDoubleEntryCount], 2);
    put32(&h[kDoubleEntries], kDoubleResourceFork);
    put32(&h[kDoubleEntries + 4], kDoubleResourceAt);
    put32(&h[kDoubleEntries + 8], uint32_t(forkBytes));
    const unsigned second = kDoubleEntries + kDoubleEntryBytes;
    put32(&h[second], kDoubleFinderInfo);
    put32(&h[second + 4], kDoubleFinderAt);
    put32(&h[second + 8], kDoubleFinderBytes);
    std::memcpy(&h[kDoubleFinderAt], finderInfo, kDoubleFinderBytes);
    if (forkBytes) std::memcpy(&h[kDoubleResourceAt], resource->data(), forkBytes);
    std::vector<UnixName> names = unixDirectory(folderInode);
    uint32_t inode = 0;
    for (const auto& n : names)
        if (n.name == headerName) inode = n.inode;
    if (inode) {
        const auto i = unixInode(inode);
        const std::vector<uint8_t> head = i ? readUnixFile(*i, 4) : std::vector<uint8_t>{};
        if (!i || (i->mode & kModeType) != kModeRegular || head.size() < 4 || get32(head.data()) != kAppleDoubleMagic) {
            say(why, "An item named \"" + headerName + "\" is in the way of this item's Finder information.");
            return false;
        }
        return unixStore(inode, h, why);
    }
    const auto parent = unixInode(folderInode);
    const auto made = unixAllocateInode(false, format_ == Format::UnixFast ? folderInode / unix_.inodesPerGroup : 0);
    if (!parent || !made) {
        say(why, "The A/UX volume has no room for another item.");
        return false;
    }
    UnixInode i;
    i.mode = kNewFileMode;
    i.links = 1;
    i.owner = parent->owner;
    i.group = parent->group;
    i.modified = i.changed = unixNow();
    unixPutInode(*made, i);
    if (!unixStore(*made, h, why)) return false;
    names.push_back({*made, headerName});
    return unixWriteDirectory(folderInode, names, why);
}

void Volume::unixUnlink(uint32_t inode, unsigned depth) {
    auto i = unixInode(inode);
    if (!i || !i->mode || depth > kMaxDirectoryDepth) return;
    const bool directory = (i->mode & kModeType) == kModeDirectory;
    if (directory) {
        for (const auto& n : unixDirectory(inode)) {
            if (n.name == "." || n.name == "..") continue;
            // a subdirectory is ours only if its ".." says so
            if (const auto c = unixInode(n.inode); c && (c->mode & kModeType) == kModeDirectory) {
                bool ours = false;
                for (const auto& s : unixDirectory(n.inode)) ours |= s.name == ".." && s.inode == inode;
                if (!ours) continue;
            }
            unixUnlink(n.inode, depth + 1);
        }
    } else if (i->links > 1) {
        --i->links;
        i->changed = unixNow();
        unixPutInode(inode, *i);
        return;
    }
    unixRelease(inode);
    unixFreeInode(inode, directory);
}

std::optional<uint32_t> Volume::unixCreate(uint32_t folder, const std::string& name, bool directory,
                                           const NewFile* file, std::string* why) {
    const auto parent = nodes_.find(folder);
    const auto folderInode = unixInodeOf(folder);
    if (parent == nodes_.end() || !parent->second.folder || !folderInode) {
        say(why, "No such folder.");
        return std::nullopt;
    }
    const std::array<uint8_t, 16> none{};
    const bool withHeader = file && (file->finderInfo != none || file->extraFinderInfo != none || !file->resource.empty());
    if (!unixNameUsable(name, withHeader, why)) return std::nullopt;
    if (unixNameTaken(*folderInode, name, {})) {
        say(why, "An item named \"" + name + "\" is already in this folder.");
        return std::nullopt;
    }
    const bool fast = format_ == Format::UnixFast;
    uint32_t made = 0;
    const bool ok = unixChange([&](std::string* w) {
        auto p = unixInode(*folderInode);
        const auto inode = unixAllocateInode(directory, fast ? *folderInode / unix_.inodesPerGroup : 0);
        if (!p || !inode) {
            say(w, "The A/UX volume has no room for another item.");
            return false;
        }
        UnixInode i;
        i.mode = directory ? kNewDirectoryMode : kNewFileMode;
        i.links = directory ? 2 : 1;
        i.owner = p->owner;
        i.group = p->group;
        i.modified = i.changed = unixNow();
        unixPutInode(*inode, i);
        if (directory) {
            if (!unixWriteDirectory(*inode, {{*inode, "."}, {*folderInode, ".."}}, w)) return false;
            p = unixInode(*folderInode);
            ++p->links;
            unixPutInode(*folderInode, *p);
        } else {
            if (!unixStore(*inode, file ? file->data : std::vector<uint8_t>{}, w)) return false;
            if (file && file->modified > kUnixEpochInMacTime) {
                auto f = unixInode(*inode);
                f->modified = file->modified - kUnixEpochInMacTime;
                unixPutInode(*inode, *f);
            }
        }
        std::vector<UnixName> names = unixDirectory(*folderInode);
        names.push_back({*inode, name});
        if (!unixWriteDirectory(*folderInode, names, w)) return false;
        if (withHeader) {
            std::array<uint8_t, kDoubleFinderBytes> info{};
            std::memcpy(info.data(), file->finderInfo.data(), 16);
            std::memcpy(info.data() + 16, file->extraFinderInfo.data(), 16);
            if (!unixWriteHeader(*folderInode, name, info.data(), &file->resource, w)) return false;
        }
        made = *inode;
        return true;
    }, why);
    if (!ok) return std::nullopt;
    return idForInode(made);
}

bool Volume::unixRemove(uint32_t id, std::string* why) {
    const auto node = nodes_.find(id);
    const auto inode = unixInodeOf(id);
    const auto folderInode = node == nodes_.end() ? std::nullopt : unixInodeOf(node->second.parent);
    if (!inode || !folderInode) { say(why, "No such item."); return false; }
    const std::string name = node->second.name;
    const bool directory = node->second.folder;
    const auto header = unixDoubles_.find(id);
    const uint32_t headerInode = header == unixDoubles_.end() ? 0 : header->second;
    return unixChange([&](std::string* w) {
        std::vector<UnixName> names = unixDirectory(*folderInode);
        const size_t before = names.size();
        names.erase(std::remove_if(names.begin(), names.end(), [&](const UnixName& n) {
                        return (n.name == name && n.inode == *inode) ||
                               (headerInode && n.name == "%" + name && n.inode == headerInode);
                    }),
                    names.end());
        if (names.size() == before) {
            say(w, "No such item.");
            return false;
        }
        if (!unixWriteDirectory(*folderInode, names, w)) return false;
        if (auto p = unixInode(*folderInode); directory && p && p->links) {
            --p->links;
            unixPutInode(*folderInode, *p);
        }
        unixUnlink(*inode);
        if (headerInode) unixUnlink(headerInode);
        return true;
    }, why);
}

bool Volume::unixRename(uint32_t id, const std::string& name, std::string* why) {
    if (id == kRootFolderId) {
        say(why, "An A/UX volume is named by its partition, which the Disk Browser does not rename.");
        return false;
    }
    const auto node = nodes_.find(id);
    const auto inode = unixInodeOf(id);
    const auto folderInode = node == nodes_.end() ? std::nullopt : unixInodeOf(node->second.parent);
    if (!inode || !folderInode) { say(why, "No such item."); return false; }
    const std::string old = node->second.name;
    if (name == old) return true;
    const auto header = unixDoubles_.find(id);
    const uint32_t headerInode = header == unixDoubles_.end() ? 0 : header->second;
    if (!unixNameUsable(name, headerInode != 0, why)) return false;
    if (unixNameTaken(*folderInode, name, old)) {
        say(why, "An item named \"" + name + "\" is already in this folder.");
        return false;
    }
    return unixChange([&](std::string* w) {
        std::vector<UnixName> names = unixDirectory(*folderInode);
        for (auto& n : names) {
            if (n.name == old && n.inode == *inode) n.name = name;
            else if (headerInode && n.name == "%" + old && n.inode == headerInode) n.name = "%" + name;
        }
        return unixWriteDirectory(*folderInode, names, w);
    }, why);
}

bool Volume::unixMove(uint32_t id, uint32_t folder, std::string* why) {
    const auto node = nodes_.find(id);
    const auto to = nodes_.find(folder);
    if (node == nodes_.end() || to == nodes_.end() || !to->second.folder) {
        say(why, "No such item.");
        return false;
    }
    if (id == kRootFolderId) { say(why, "The disk itself cannot be moved."); return false; }
    if (node->second.parent == folder) return true;
    const bool directory = node->second.folder;
    if (id == folder) { say(why, "A folder cannot go inside itself."); return false; }
    if (directory) {
        const auto inside = descendants(id);
        if (std::find(inside.begin(), inside.end(), folder) != inside.end()) {
            say(why, "A folder cannot go inside itself.");
            return false;
        }
    }
    const auto inode = unixInodeOf(id), fromInode = unixInodeOf(node->second.parent), toInode = unixInodeOf(folder);
    if (!inode || !fromInode || !toInode) { say(why, "No such item."); return false; }
    const std::string name = node->second.name;
    if (unixNameTaken(*toInode, name, {})) {
        say(why, "An item named \"" + name + "\" is already in that folder.");
        return false;
    }
    const auto header = unixDoubles_.find(id);
    const uint32_t headerInode = header == unixDoubles_.end() ? 0 : header->second;
    return unixChange([&](std::string* w) {
        std::vector<UnixName> from = unixDirectory(*fromInode);
        from.erase(std::remove_if(from.begin(), from.end(), [&](const UnixName& n) {
                       return (n.name == name && n.inode == *inode) ||
                              (headerInode && n.name == "%" + name && n.inode == headerInode);
                   }),
                   from.end());
        if (!unixWriteDirectory(*fromInode, from, w)) return false;
        std::vector<UnixName> into = unixDirectory(*toInode);
        into.push_back({*inode, name});
        if (headerInode) into.push_back({headerInode, "%" + name});
        if (!unixWriteDirectory(*toInode, into, w)) return false;
        if (directory) {
            // ".." follows, and with it a link from each parent
            std::vector<UnixName> own = unixDirectory(*inode);
            for (auto& n : own)
                if (n.name == "..") n.inode = *toInode;
            if (!unixWriteDirectory(*inode, own, w)) return false;
            if (auto a = unixInode(*fromInode); a && a->links) {
                --a->links;
                unixPutInode(*fromInode, *a);
            }
            if (auto b = unixInode(*toInode)) {
                ++b->links;
                unixPutInode(*toInode, *b);
            }
        }
        return true;
    }, why);
}

bool Volume::unixSetFinderInfo(uint32_t id, const std::array<uint8_t, 16>& info, std::string* why) {
    const auto node = nodes_.find(id);
    if (node == nodes_.end()) { say(why, "No such item."); return false; }
    if (id == kRootFolderId) {
        say(why, "An A/UX volume keeps no Finder information for itself.");
        return false;
    }
    const auto folderInode = unixInodeOf(node->second.parent);
    if (!folderInode) { say(why, "No such item."); return false; }
    const std::string name = node->second.name;
    const auto header = unixDoubles_.find(id);
    const uint32_t headerInode = header == unixDoubles_.end() ? 0 : header->second;
    const std::array<uint8_t, 16> none{};
    if (!headerInode && info == none) return true;
    if (!headerInode && !unixNameUsable(name, true, why)) return false;
    // finfo as given, fxinfo as it is
    std::array<uint8_t, kDoubleFinderBytes> all{};
    std::memcpy(all.data(), info.data(), 16);
    std::memcpy(all.data() + 16,
                &node->second.record[node->second.folder ? unsigned(kDirFndrInfo) : unsigned(kFilFndrInfo)], 16);
    return unixChange([&](std::string* w) {
        if (!headerInode) return unixWriteHeader(*folderInode, name, all.data(), nullptr, w);
        const auto h = unixInode(headerInode);
        std::vector<uint8_t> bytes = h ? readUnixFile(*h, length_) : std::vector<uint8_t>{};
        if (const auto entry = appleDoubleEntry(bytes, kDoubleFinderInfo); entry && entry->second >= 16) {
            std::memcpy(&bytes[entry->first], info.data(), 16);
            return unixStore(headerInode, bytes, w);
        }
        std::vector<uint8_t> fork;
        if (const auto r = appleDoubleEntry(bytes, kDoubleResourceFork))
            fork.assign(bytes.begin() + long(r->first), bytes.begin() + long(r->first + r->second));
        return unixWriteHeader(*folderInode, name, all.data(), &fork, w);
    }, why);
}

// --- a/ux: checking ---

std::vector<std::string> Volume::unixVerify() const {
    std::vector<std::string> out;
    auto report = [&](const std::string& s) {
        if (out.size() < kMaxVerifyReports) out.push_back(s);
    };
    const UnixGeometry& g = unix_;
    const bool fast = format_ == Format::UnixFast;
    const uint8_t* base = image_->data() + offset_;
    if (uint64_t(g.fragments) * g.fragmentBytes > length_) return out;
    const uint32_t first = fast ? 0 : g.firstDataBlock;
    const uint32_t last = fast ? g.inodes - 1 : g.inodes;
    // every inode's blocks, each claimed once
    std::vector<uint8_t> used(g.fragments, 0), allocated(size_t(g.inodes) + 1, 0);
    std::vector<uint32_t> directories;
    uint32_t freeInodes = 0;
    for (uint32_t n = 1; n <= last; ++n) {
        const auto i = unixInode(n);
        if (!i) continue;
        if (!i->mode) {
            ++freeInodes;
            continue;
        }
        // 2: a directory
        const bool directory = (i->mode & kModeType) == kModeDirectory;
        allocated[n] = directory ? 2 : 1;
        if (directory) directories.push_back(n);
        for (const auto& [a, count] : unixBlocks(*i)) {
            if (a < first || uint64_t(a) + count > g.fragments) {
                report("Inode " + std::to_string(n) + " names a block outside the volume.");
                continue;
            }
            for (uint32_t k = 0; k < count; ++k) {
                if (used[a + k]) report("Block " + std::to_string(a + k) + " belongs to two files.");
                used[a + k] = 1;
            }
        }
    }
    for (const uint32_t d : directories)
        for (const auto& n : unixDirectory(d))
            if (n.inode > last || !allocated[n.inode])
                report("A folder names inode " + std::to_string(n.inode) + " (\"" + n.name + "\"), which is free.");

    if (!fast) {
        // the free list, block by block
        const uint8_t* sb = base + kSvSuperblock;
        std::vector<uint8_t> free(g.fragments, 0);
        uint64_t count = 0;
        auto take = [&](uint32_t a) {
            if (a < first || a >= g.fragments) {
                report("The free list names block " + std::to_string(a) + ", outside the volume.");
                return false;
            }
            if (free[a] || used[a]) {
                report("Block " + std::to_string(a) + (free[a] ? " is on the free list twice." : " is free and in use."));
                return false;
            }
            free[a] = 1;
            ++count;
            return true;
        };
        int nfree = int16_t(get16(sb + kSvNfree));
        const uint8_t* list = sb + kSvFree;
        for (;;) {
            if (nfree < 0 || nfree > kSvFreeCache) {
                report("The free list is damaged.");
                break;
            }
            for (int k = 1; k < nfree; ++k) take(get32(list + 4 * k));
            const uint32_t next = nfree ? get32(list) : 0;
            if (!next || !take(next)) break;
            const uint8_t* b = base + uint64_t(next) * g.blockBytes;
            nfree = int32_t(get32(b));
            list = b + 4;
        }
        if (count != get32(sb + kSvTfree))
            report("The volume counts " + std::to_string(get32(sb + kSvTfree)) + " free blocks; its free list holds " +
                   std::to_string(count) + ".");
        uint64_t lost = 0;
        for (uint32_t a = first; a < g.fragments; ++a) lost += !used[a] && !free[a];
        if (lost) report(std::to_string(lost) + " blocks are neither free nor in use.");
        if (freeInodes != get16(sb + kSvTinode))
            report("The volume counts " + std::to_string(get16(sb + kSvTinode)) + " free inodes; there are " +
                   std::to_string(freeInodes) + ".");
        const int cached = int16_t(get16(sb + kSvNinode));
        for (int k = 0; k < cached && k < kSvInodeCache; ++k) {
            const uint32_t n = get16(sb + kSvInode + 2 * k);
            if (n == 0 || n > last || allocated[n])
                report("The free inode list names inode " + std::to_string(n) + ", which is not free.");
        }
        return out;
    }

    // each cylinder group's map and counts against the files
    const uint8_t* sums = base + uint64_t(g.summaryAddress) * g.fragmentBytes;
    const uint64_t sumFrom = g.summaryAddress,
                   sumTo = g.summaryAddress + (uint64_t(g.summaryBytes) + g.fragmentBytes - 1) / g.fragmentBytes;
    for (uint32_t c = 0; c < g.groups; ++c) {
        const uint8_t* cg = base + (unixGroupBase(c) + g.groupBlock) * g.fragmentBytes;
        const uint64_t groupBase = uint64_t(g.fragmentsPerGroup) * c;
        const uint32_t fragments = std::min(get32(cg + kCgNdblk), g.fragmentsPerGroup);
        // superblock copy, group block and inodes; group 0 from the boot blocks
        const uint64_t metaFrom = c == 0 ? 0 : unixGroupBase(c) + g.superblockBlock;
        const uint64_t metaTo = unixGroupBase(c) + g.dataBlock;
        uint32_t wrong = 0;
        for (uint32_t k = 0; k < fragments; ++k) {
            const uint64_t a = groupBase + k;
            const bool inUse = (a < g.fragments && used[a]) || (a >= metaFrom && a < metaTo) || (a >= sumFrom && a < sumTo);
            wrong += inUse == fragmentFree(cg, k);
        }
        if (wrong)
            report("Cylinder group " + std::to_string(c) + ": " + std::to_string(wrong) +
                   " fragments are marked wrongly in its map.");
        uint32_t counted[kCsumFields] = {}, frsum[kMaxFrag + 1] = {}, btot[kMaxCpg] = {};
        uint32_t rotational[kMaxCpg][kRotationalPositions] = {};
        for (uint32_t block = 0; block + g.fragmentsPerBlock <= fragments; block += g.fragmentsPerBlock) {
            uint32_t free = 0;
            for (uint32_t k = 0; k < g.fragmentsPerBlock; ++k) free += fragmentFree(cg, block + k);
            if (free == g.fragmentsPerBlock) {
                ++counted[kCsNbfree / 4];
                const uint32_t cylinder = block * g.sectorsPerFragment / g.sectorsPerCylinder;
                const uint32_t position =
                    block * g.sectorsPerFragment % g.sectorsPerTrack * kRotationalPositions / g.sectorsPerTrack;
                if (cylinder < kMaxCpg) {
                    ++btot[cylinder];
                    ++rotational[cylinder][position];
                }
                continue;
            }
            counted[kCsNffree / 4] += free;
            for (uint32_t k = 0, run = 0; k <= g.fragmentsPerBlock; ++k) {
                if (k < g.fragmentsPerBlock && fragmentFree(cg, block + k)) { ++run; continue; }
                if (run) ++frsum[run];
                run = 0;
            }
        }
        for (uint32_t k = 0; k < g.inodesPerGroup; ++k) {
            const uint32_t n = c * g.inodesPerGroup + k;
            const bool on = inodeUsed(cg, k);
            if (!on) ++counted[kCsNifree / 4];
            if (n >= kRootInode && n <= last && on != bool(allocated[n]))
                report("Inode " + std::to_string(n) + " is marked wrongly in its group's map.");
            if (n <= last && allocated[n] == 2)
                ++counted[kCsNdir / 4];
        }
        bool same = true;
        for (unsigned k = 0; k < kCsumFields; ++k)
            same = same && get32(cg + kCgCs + 4 * k) == counted[k] && get32(sums + c * kCsumBytes + 4 * k) == counted[k];
        for (uint32_t k = 1; k < g.fragmentsPerBlock; ++k) same = same && get32(cg + kCgFrsum + 4 * k) == frsum[k];
        for (uint32_t y = 0; y < kMaxCpg; ++y) {
            same = same && get32(cg + kCgBtot + 4 * y) == btot[y];
            for (uint32_t p = 0; p < kRotationalPositions; ++p)
                same = same && get16(cg + kCgB + 2 * (y * kRotationalPositions + p)) == rotational[y][p];
        }
        if (!same) report("Cylinder group " + std::to_string(c) + "'s counts disagree with its map.");
    }
    return out;
}

}  // namespace happymac::hfs
