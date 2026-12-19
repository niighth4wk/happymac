// hfs_icons.cpp - resource forks and finder icons
// references: Inside Macintosh I-128, III-10 to III-13, VI 9-9 to 9-27

#include "happymac/hfs/hfs_icons.hpp"

#include <algorithm>
#include <cstring>

namespace happymac::hfs {

namespace {

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

std::optional<Icon> iconFrom(const std::optional<std::vector<uint8_t>>& r) {
    if (!r || r->size() < 256) return std::nullopt;
    Icon icon;
    std::memcpy(icon.data(), r->data(), 256);
    return icon;
}

// the family of an 'ICN#'; nothing without one
std::optional<IconFamily> familyFrom(const ResourceFork& fork, int16_t id) {
    auto icn = iconFrom(fork.find("ICN#", id));
    if (!icn) return std::nullopt;
    IconFamily f;
    f.icn = *icn;
    if (auto c = fork.find("icl8", id); c && c->size() >= 1024) {
        f.icl8.emplace();
        std::memcpy(f.icl8->data(), c->data(), 1024);
    }
    if (auto c = fork.find("icl4", id); c && c->size() >= 512) {
        f.icl4.emplace();
        std::memcpy(f.icl4->data(), c->data(), 512);
    }
    if (auto c = fork.find("ics#", id); c && c->size() >= 64) {
        f.ics.emplace();
        std::memcpy(f.ics->data(), c->data(), 64);
        // small colour icons only with their mask
        if (auto s = fork.find("ics8", id); s && s->size() >= 256) {
            f.ics8.emplace();
            std::memcpy(f.ics8->data(), s->data(), 256);
        }
        if (auto s = fork.find("ics4", id); s && s->size() >= 128) {
            f.ics4.emplace();
            std::memcpy(f.ics4->data(), s->data(), 128);
        }
    }
    return f;
}

}  // namespace

const std::array<uint32_t, 256> kStandardColors8 = {
    0xFFFFFF, 0xFFFFCC, 0xFFFF99, 0xFFFF66, 0xFFFF33, 0xFFFF00, 0xFFCCFF, 0xFFCCCC,
    0xFFCC99, 0xFFCC66, 0xFFCC33, 0xFFCC00, 0xFF99FF, 0xFF99CC, 0xFF9999, 0xFF9966,
    0xFF9933, 0xFF9900, 0xFF66FF, 0xFF66CC, 0xFF6699, 0xFF6666, 0xFF6633, 0xFF6600,
    0xFF33FF, 0xFF33CC, 0xFF3399, 0xFF3366, 0xFF3333, 0xFF3300, 0xFF00FF, 0xFF00CC,
    0xFF0099, 0xFF0066, 0xFF0033, 0xFF0000, 0xCCFFFF, 0xCCFFCC, 0xCCFF99, 0xCCFF66,
    0xCCFF33, 0xCCFF00, 0xCCCCFF, 0xCCCCCC, 0xCCCC99, 0xCCCC66, 0xCCCC33, 0xCCCC00,
    0xCC99FF, 0xCC99CC, 0xCC9999, 0xCC9966, 0xCC9933, 0xCC9900, 0xCC66FF, 0xCC66CC,
    0xCC6699, 0xCC6666, 0xCC6633, 0xCC6600, 0xCC33FF, 0xCC33CC, 0xCC3399, 0xCC3366,
    0xCC3333, 0xCC3300, 0xCC00FF, 0xCC00CC, 0xCC0099, 0xCC0066, 0xCC0033, 0xCC0000,
    0x99FFFF, 0x99FFCC, 0x99FF99, 0x99FF66, 0x99FF33, 0x99FF00, 0x99CCFF, 0x99CCCC,
    0x99CC99, 0x99CC66, 0x99CC33, 0x99CC00, 0x9999FF, 0x9999CC, 0x999999, 0x999966,
    0x999933, 0x999900, 0x9966FF, 0x9966CC, 0x996699, 0x996666, 0x996633, 0x996600,
    0x9933FF, 0x9933CC, 0x993399, 0x993366, 0x993333, 0x993300, 0x9900FF, 0x9900CC,
    0x990099, 0x990066, 0x990033, 0x990000, 0x66FFFF, 0x66FFCC, 0x66FF99, 0x66FF66,
    0x66FF33, 0x66FF00, 0x66CCFF, 0x66CCCC, 0x66CC99, 0x66CC66, 0x66CC33, 0x66CC00,
    0x6699FF, 0x6699CC, 0x669999, 0x669966, 0x669933, 0x669900, 0x6666FF, 0x6666CC,
    0x666699, 0x666666, 0x666633, 0x666600, 0x6633FF, 0x6633CC, 0x663399, 0x663366,
    0x663333, 0x663300, 0x6600FF, 0x6600CC, 0x660099, 0x660066, 0x660033, 0x660000,
    0x33FFFF, 0x33FFCC, 0x33FF99, 0x33FF66, 0x33FF33, 0x33FF00, 0x33CCFF, 0x33CCCC,
    0x33CC99, 0x33CC66, 0x33CC33, 0x33CC00, 0x3399FF, 0x3399CC, 0x339999, 0x339966,
    0x339933, 0x339900, 0x3366FF, 0x3366CC, 0x336699, 0x336666, 0x336633, 0x336600,
    0x3333FF, 0x3333CC, 0x333399, 0x333366, 0x333333, 0x333300, 0x3300FF, 0x3300CC,
    0x330099, 0x330066, 0x330033, 0x330000, 0x00FFFF, 0x00FFCC, 0x00FF99, 0x00FF66,
    0x00FF33, 0x00FF00, 0x00CCFF, 0x00CCCC, 0x00CC99, 0x00CC66, 0x00CC33, 0x00CC00,
    0x0099FF, 0x0099CC, 0x009999, 0x009966, 0x009933, 0x009900, 0x0066FF, 0x0066CC,
    0x006699, 0x006666, 0x006633, 0x006600, 0x0033FF, 0x0033CC, 0x003399, 0x003366,
    0x003333, 0x003300, 0x0000FF, 0x0000CC, 0x000099, 0x000066, 0x000033, 0xEE0000,
    0xDD0000, 0xBB0000, 0xAA0000, 0x880000, 0x770000, 0x550000, 0x440000, 0x220000,
    0x110000, 0x00EE00, 0x00DD00, 0x00BB00, 0x00AA00, 0x008800, 0x007700, 0x005500,
    0x004400, 0x002200, 0x001100, 0x0000EE, 0x0000DD, 0x0000BB, 0x0000AA, 0x000088,
    0x000077, 0x000055, 0x000044, 0x000022, 0x000011, 0xEEEEEE, 0xDDDDDD, 0xBBBBBB,
    0xAAAAAA, 0x888888, 0x777777, 0x555555, 0x444444, 0x222222, 0x111111, 0x000000,
};
const std::array<uint32_t, 16> kStandardColors4 = {
    0xFFFFFF, 0xFCF305, 0xFF6402, 0xDD0806, 0xF20884, 0x4600A5, 0x0000D4, 0x02ABEA,
    0x1FB714, 0x006411, 0x562C05, 0x90713A, 0xC0C0C0, 0x808080, 0x404040, 0x000000,
};

ResourceFork::ResourceFork(const std::vector<uint8_t>& f, const Decompressors* decompressors)
    : decompressors_(decompressors) {
    if (f.size() < 16) return;
    const uint32_t dataAt = get32(&f[0]), mapAt = get32(&f[4]), mapLength = get32(&f[12]);
    if (size_t(mapAt) + 30 > f.size() || size_t(mapAt) + mapLength > f.size()) return;
    const uint8_t* map = &f[mapAt];
    const uint32_t typeListAt = mapAt + get16(map + 24);
    const uint32_t nameListAt = mapAt + get16(map + 26);
    if (size_t(typeListAt) + 2 > f.size()) return;
    if (get16(&f[typeListAt]) == 0xFFFF) return;  // "minus 1": no types
    const unsigned types = get16(&f[typeListAt]) + 1u;
    for (unsigned t = 0; t < types; ++t) {
        const size_t at = typeListAt + 2 + 8 * size_t(t);
        if (at + 8 > f.size()) return;
        const std::string type(reinterpret_cast<const char*>(&f[at]), 4);
        const unsigned count = get16(&f[at + 4]) + 1u;
        const size_t refs = typeListAt + get16(&f[at + 6]);
        for (unsigned i = 0; i < count; ++i) {
            const size_t r = refs + 12 * size_t(i);
            if (r + 12 > f.size()) return;
            const int16_t id = int16_t(get16(&f[r]));
            const uint32_t offset = get32(&f[r + 4]) & 0x00FFFFFF;
            const size_t d = size_t(dataAt) + offset;
            if (d + 4 > f.size()) continue;
            const uint32_t length = get32(&f[d]);
            if (d + 4 + length > f.size()) continue;
            resources_[{type, id}] = std::vector<uint8_t>(&f[d + 4], &f[d + 4] + length);
            attributes_[{type, id}] = f[r + 4];
            const int16_t nameAt = int16_t(get16(&f[r + 2]));
            const size_t n = size_t(nameListAt) + size_t(uint16_t(nameAt));
            if (nameAt != -1 && n < f.size() && n + 1 + f[n] <= f.size())
                names_[{type, id}] = std::string(reinterpret_cast<const char*>(&f[n + 1]), f[n]);
        }
    }
}

std::optional<std::vector<uint8_t>> ResourceFork::find(const std::string& type, int16_t id) const {
    auto it = resources_.find({type, id});
    if (it == resources_.end()) return std::nullopt;
    if (!isCompressed(attributes_.at({type, id}), it->second)) return it->second;
    const Decompressors& d =
        decompressors_ && !decompressors_->empty() ? *decompressors_ : Decompressors::seen();
    return d.unpack(it->second);
}

// --- writing ---

namespace {

void put16(std::vector<uint8_t>& v, size_t at, uint16_t x) { v[at] = uint8_t(x >> 8); v[at + 1] = uint8_t(x); }
void put32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
    for (int i = 0; i < 4; ++i) v[at + i] = uint8_t(x >> (24 - 8 * i));
}

// one resource as the fork holds it: its bytes as stored, compressed or not
struct RawResource {
    std::string type;
    int16_t id;
    uint8_t attributes;
    std::optional<std::string> name;
    std::vector<uint8_t> bytes;
};

}  // namespace

std::optional<std::vector<uint8_t>> withResource(const std::vector<uint8_t>& f, const std::string& type, int16_t id,
                                                 const std::optional<std::vector<uint8_t>>& data, uint8_t attributes) {
    constexpr size_t kHeader = 256;     // the header and its reserved bytes (I-128)
    constexpr size_t kMapHeader = 28;   // header copy, handle, file, attributes, list offsets
    std::vector<RawResource> all;
    std::vector<uint8_t> head(kHeader, 0);
    uint16_t mapAttributes = 0;
    if (!f.empty()) {
        if (f.size() < kHeader) return std::nullopt;
        const uint32_t dataAt = get32(&f[0]), mapAt = get32(&f[4]), mapLength = get32(&f[12]);
        if (size_t(mapAt) + kMapHeader > f.size() || size_t(mapAt) + mapLength > f.size()) return std::nullopt;
        std::copy(f.begin(), f.begin() + kHeader, head.begin());
        mapAttributes = get16(&f[mapAt + 22]);
        const uint32_t typeListAt = mapAt + get16(&f[mapAt + 24]);
        const uint32_t nameListAt = mapAt + get16(&f[mapAt + 26]);
        if (size_t(typeListAt) + 2 > f.size()) return std::nullopt;
        const unsigned types = uint16_t(get16(&f[typeListAt]) + 1u);  // minus one: none
        for (unsigned t = 0; t < types; ++t) {
            const size_t at = typeListAt + 2 + 8 * size_t(t);
            if (at + 8 > f.size()) return std::nullopt;
            const std::string name(reinterpret_cast<const char*>(&f[at]), 4);
            const unsigned count = get16(&f[at + 4]) + 1u;
            const size_t refs = typeListAt + get16(&f[at + 6]);
            for (unsigned i = 0; i < count; ++i) {
                const size_t r = refs + 12 * size_t(i);
                if (r + 12 > f.size()) return std::nullopt;
                const size_t d = size_t(dataAt) + (get32(&f[r + 4]) & 0x00FFFFFF);
                if (d + 4 > f.size() || d + 4 + get32(&f[d]) > f.size()) return std::nullopt;
                RawResource res{name, int16_t(get16(&f[r])), f[r + 4], std::nullopt,
                                std::vector<uint8_t>(&f[d + 4], &f[d + 4] + get32(&f[d]))};
                const int16_t nameAt = int16_t(get16(&f[r + 2]));
                const size_t n = size_t(nameListAt) + size_t(uint16_t(nameAt));
                if (nameAt != -1 && n < f.size() && n + 1 + f[n] <= f.size())
                    res.name = std::string(reinterpret_cast<const char*>(&f[n + 1]), f[n]);
                all.push_back(std::move(res));
            }
        }
    }
    auto same = [&](const RawResource& r) { return r.type == type && r.id == id; };
    auto it = std::find_if(all.begin(), all.end(), same);
    if (data) {
        if (it != all.end()) it->bytes = *data;
        else all.push_back({type, id, attributes, std::nullopt, *data});
    } else if (it != all.end()) {
        all.erase(it);
    }

    // the data, then the map: types in the order first met, each type's references together
    std::vector<std::string> order;
    for (const auto& r : all)
        if (std::find(order.begin(), order.end(), r.type) == order.end()) order.push_back(r.type);
    std::vector<uint8_t> body;
    std::vector<uint32_t> offsets(all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        offsets[i] = uint32_t(body.size());
        body.resize(body.size() + 4);
        put32(body, offsets[i], uint32_t(all[i].bytes.size()));
        body.insert(body.end(), all[i].bytes.begin(), all[i].bytes.end());
    }
    const size_t typeList = kMapHeader, typeBytes = 2 + 8 * order.size();
    std::vector<uint8_t> map(kMapHeader + typeBytes + 12 * all.size(), 0);
    std::vector<uint8_t> names;
    put16(map, 22, mapAttributes);
    put16(map, 24, uint16_t(typeList));
    put16(map, 26, uint16_t(map.size()));  // the names follow the references
    put16(map, typeList, uint16_t(order.size() - 1));
    size_t ref = typeList + typeBytes;
    for (size_t t = 0; t < order.size(); ++t) {
        const size_t entry = typeList + 2 + 8 * t;
        std::copy(order[t].begin(), order[t].end(), map.begin() + entry);
        unsigned count = 0;
        put16(map, entry + 6, uint16_t(ref - typeList));
        for (size_t i = 0; i < all.size(); ++i) {
            if (all[i].type != order[t]) continue;
            put16(map, ref, uint16_t(all[i].id));
            if (all[i].name) {
                put16(map, ref + 2, uint16_t(names.size()));
                names.push_back(uint8_t(all[i].name->size()));
                names.insert(names.end(), all[i].name->begin(), all[i].name->end());
            } else {
                put16(map, ref + 2, 0xFFFF);
            }
            put32(map, ref + 4, offsets[i] & 0x00FFFFFF);
            map[ref + 4] = all[i].attributes;
            ref += 12;
            ++count;
        }
        put16(map, entry + 4, uint16_t(count - 1));
    }
    map.insert(map.end(), names.begin(), names.end());

    std::vector<uint8_t> out = head;
    put32(out, 0, uint32_t(kHeader));
    put32(out, 4, uint32_t(kHeader + body.size()));
    put32(out, 8, uint32_t(body.size()));
    put32(out, 12, uint32_t(map.size()));
    std::copy(out.begin(), out.begin() + 16, map.begin());  // the map's copy of the header
    out.insert(out.end(), body.begin(), body.end());
    out.insert(out.end(), map.begin(), map.end());
    return out;
}

Decompressors systemDecompressors(const Volume& volume) {
    Decompressors found;
    const uint32_t folder = volume.blessedFolder();
    if (!folder) return found;
    const auto system = volume.find(folder, std::string("System"));
    if (!system || system->folder) return found;
    const ResourceFork fork(volume.readFork(system->id, Fork::Resource), &found);
    for (int16_t id : fork.ids("dcmp"))
        if (auto code = fork.find("dcmp", id)) {
            found.add(id, *code);
            Decompressors::seen().add(id, *code);  // the first system file's stays
        }
    return found;
}

std::string ResourceFork::name(const std::string& type, int16_t id) const {
    auto it = names_.find({type, id});
    return it == names_.end() ? std::string() : it->second;
}

std::vector<int16_t> ResourceFork::ids(const std::string& type) const {
    std::vector<int16_t> out;
    for (const auto& [key, bytes] : resources_)
        if (key.first == type) out.push_back(key.second);
    return out;
}

VolumeIcons::VolumeIcons(const Volume& volume)
    : volume_(&volume), decompressors_(systemDecompressors(volume)),
      system_(systemIconsOf(volume, &decompressors_)) {
    for (uint32_t id : volume.descendants(kRootFolderId)) {
        const auto e = volume.entry(id);
        if (!e || e->folder || !(e->finderFlags() & kFinderHasBundle) || !e->resourceLength) continue;
        const ResourceFork fork(volume.readFork(id, Fork::Resource), &decompressors_);
        for (int16_t bundleId : fork.ids("BNDL")) {
            const auto b = fork.find("BNDL", bundleId);
            if (!b || b->size() < 8) continue;
            const std::string signature(reinterpret_cast<const char*>(b->data()), 4);
            // local id to resource id, per type
            std::map<int16_t, int16_t> icons, frefs;
            size_t at = 8;
            const unsigned types = get16(b->data() + 6) + 1u;
            for (unsigned t = 0; t < types && at + 6 <= b->size(); ++t) {
                const std::string type(reinterpret_cast<const char*>(b->data() + at), 4);
                const unsigned n = get16(b->data() + at + 4) + 1u;
                at += 6;
                for (unsigned i = 0; i < n && at + 4 <= b->size(); ++i, at += 4) {
                    const int16_t local = int16_t(get16(b->data() + at));
                    const int16_t actual = int16_t(get16(b->data() + at + 2));
                    if (type == "ICN#") icons[local] = actual;
                    else if (type == "FREF") frefs[local] = actual;
                }
            }
            for (const auto& [local, frefId] : frefs) {
                const auto fref = fork.find("FREF", frefId);
                if (!fref || fref->size() < 6) continue;
                const std::string fileType(reinterpret_cast<const char*>(fref->data()), 4);
                auto icon = icons.find(int16_t(get16(fref->data() + 4)));
                if (icon == icons.end()) continue;
                if (auto family = familyFrom(fork, icon->second))
                    bundled_.emplace(std::make_pair(signature, fileType), *family);
            }
        }
    }
}

std::optional<Icon> VolumeIcons::iconFor(const Entry& e) const {
    auto f = familyFor(e);
    if (!f) return std::nullopt;
    return f->icn;
}

std::optional<IconFamily> VolumeIcons::familyFor(const Entry& e) const {
    if (e.finderFlags() & kFinderHasCustomIcon) {
        uint32_t holder = 0;
        if (!e.folder) holder = e.id;
        else if (auto icon = volume_->find(e.id, std::string("Icon\r"))) holder = icon->id;
        if (holder)
            if (auto f = familyFrom(ResourceFork(volume_->readFork(holder, Fork::Resource), &decompressors_),
                                    kCustomIconResource))
                return f;
    }
    if (e.folder) return std::nullopt;
    auto it = bundled_.find({e.creator(), e.type()});
    if (it == bundled_.end()) return std::nullopt;
    return it->second;
}

// --- the system file's icons ---

namespace {

// the special folders' icons by folder type (IM VI 13-12)
const std::map<std::string, int16_t>& folderTypeIcons() {
    static const std::map<std::string, int16_t> icons = {
        {"amnu", kAppleMenuFolderIcon},  {"strt", kStartupFolderIcon},
        {"ctrl", kControlPanelFolderIcon}, {"prnt", kPrintMonitorFolderIcon},
        {"pref", kPreferencesFolderIcon}, {"extn", kExtensionsFolderIcon},
        {"font", kFontsFolderIcon},
        // 7.5's shutdown items show the startup items' icon (measured)
        {"shdf", kStartupFolderIcon},
    };
    return icons;
}

// the defaults by file type (IM VI 9-7, 13-11)
const std::map<std::string, int16_t>& fileTypeIcons() {
    static const std::map<std::string, int16_t> icons = {
        {"APPL", kGenericApplicationIcon}, {"dfil", kGenericDeskAccessoryIcon},
        {"edtp", kGenericEditionFileIcon}, {"edts", kGenericEditionFileIcon},
        {"edtt", kGenericEditionFileIcon}, {"pref", kGenericPreferencesIcon},
        {"qery", kGenericQueryDocumentIcon}, {"INIT", kGenericExtensionIcon},
        {"FFIL", kGenericSuitcaseIcon},    {"DFIL", kGenericSuitcaseIcon},
    };
    return icons;
}

}  // namespace

SystemIcons& SystemIcons::seen() {
    static SystemIcons all;
    return all;
}

SystemIcons systemIconsOf(const Volume& volume, const Decompressors* decompressors) {
    SystemIcons found;
    const uint32_t folder = volume.blessedFolder();
    if (!folder) return found;
    const auto system = volume.find(folder, std::string("System"));
    if (!system || system->folder) return found;
    const ResourceFork fork(volume.readFork(system->id, Fork::Resource), decompressors);
    for (int16_t id : fork.ids("ICN#"))
        if (id < 0)
            if (auto f = familyFrom(fork, id)) found.families.emplace(id, *f);
    // 'fld#' 0: folder type, version word, then a pascal-less name, padded even
    if (auto list = fork.find("fld#", 0)) {
        const std::vector<uint8_t>& d = *list;
        for (size_t at = 0; at + 8 <= d.size();) {
            const std::string type(reinterpret_cast<const char*>(&d[at]), 4);
            const size_t length = get16(&d[at + 6]);
            if (at + 8 + length > d.size()) break;
            found.folderTypes[std::string(reinterpret_cast<const char*>(&d[at + 8]), length)] = type;
            at += 8 + length;
            at += at & 1;
        }
    }
    if (SystemIcons::seen().empty() && !found.empty()) SystemIcons::seen() = found;
    return found;
}

std::optional<IconFamily> VolumeIcons::systemFamily(int16_t id) const {
    auto it = system().families.find(id);
    if (it == system().families.end()) return std::nullopt;
    return it->second;
}

std::optional<IconFamily> VolumeIcons::genericFor(const Entry& e) const {
    if (e.folder) {
        const uint32_t blessed = volume_->blessedFolder();
        if (blessed && e.id == blessed) return systemFamily(kSystemFolderIcon);
        if (blessed && e.parent == blessed) {
            auto type = system().folderTypes.find(e.name);
            if (type != system().folderTypes.end()) {
                auto icon = folderTypeIcons().find(type->second);
                if (icon != folderTypeIcons().end()) return systemFamily(icon->second);
            }
        }
        return systemFamily(kGenericFolderIcon);
    }
    if (e.finderFlags() & kFinderIsStationery) return systemFamily(kGenericStationeryIcon);
    auto icon = fileTypeIcons().find(e.type());
    return systemFamily(icon != fileTypeIcons().end() ? icon->second : kGenericDocumentIcon);
}

}  // namespace happymac::hfs
