// mc68030_mmu.cpp - the mc68030's memory management unit
// references: MC68030 User's Manual sec. 9, 11.7 ("UM"); M68000PRM ("PRM")

#include "happymac/cpu/m68k/mc68030_mmu.hpp"

namespace happymac {
namespace {

// descriptor status bits, low in the first long (figures 9-10 to 9-14)
constexpr uint32_t kDtMask = 3u;
constexpr uint32_t kDtInvalid = 0u;
constexpr uint32_t kDtPage = 1u;
constexpr uint32_t kDtShort = 2u;      ///< "VALID 4 BYTE"
constexpr uint32_t kWp = 1u << 2;
constexpr uint32_t kUsed = 1u << 3;
constexpr uint32_t kModified = 1u << 4;
constexpr uint32_t kCi = 1u << 6;
constexpr uint32_t kSupervisorOnly = 1u << 8;   ///< long formats only
constexpr uint32_t kLowerLimit = 1u << 31;      ///< L/U, long formats
constexpr uint32_t kTableAddress = 0xFFFFFFF0u; ///< "bits 31-4"
constexpr uint32_t kPageAddress = 0xFFFFFF00u;  ///< "24-bit field"
constexpr uint32_t kDescriptorAddress = 0xFFFFFFFCu; ///< "30-bit field"

// root pointers, figure 9-35; bits 3-0 ignored
constexpr uint32_t kRootUpperImplemented = 0xFFFF0003u;
constexpr uint32_t kRootLowerImplemented = 0xFFFFFFF0u;

unsigned limitOf(uint32_t upper) { return (upper >> 16) & 0x7FFFu; }

// L/U set: lower limit; clear: upper limit (9.5.2)
bool outOfBounds(uint32_t upper, uint32_t index) {
    const uint32_t limit = limitOf(upper);
    return (upper & kLowerLimit) ? index < limit : index > limit;
}

}  // namespace

bool Mc68030Mmu::ttMatches(uint32_t tt, Address logical, unsigned fc,
                           Access access) {
    // transparent translation, masked bits ignored (9.3)
    if ((tt & kTtEnable) == 0) return false;
    const unsigned fcBase = (tt >> 4) & 7u;
    const unsigned fcMask = tt & 7u;
    if (((fc ^ fcBase) & ~fcMask & 7u) != 0) return false;
    const uint32_t base = tt >> 24;
    const uint32_t mask = (tt >> 16) & 0xFFu;
    if ((((logical >> 24) ^ base) & ~mask & 0xFFu) != 0) return false;
    // RWM must be set for read-modify-write cycles
    if (tt & kTtRwMask) return true;
    if (access == Access::ReadModifyWrite) return false;
    const bool readsOnly = (tt & kTtRead) != 0;
    return readsOnly == (access == Access::Read);
}

bool Mc68030Mmu::transparent(Address logical, unsigned fc, Access access,
                             bool& cacheInhibit) const {
    // both match: the CI bits are ORed
    const bool m0 = ttMatches(r_.tt0, logical, fc, access);
    const bool m1 = ttMatches(r_.tt1, logical, fc, access);
    cacheInhibit = (m0 && (r_.tt0 & kTtCacheInhibit)) ||
                   (m1 && (r_.tt1 & kTtCacheInhibit));
    return m0 || m1;
}

Mc68030Mmu::AtcEntry* Mc68030Mmu::lookup(Address logical, unsigned fc) {
    // ATC tag: fc and the page number (9.4)
    const uint32_t page = logical >> pageShift();
    // a tag is in one entry at most, so the last hit answers exactly
    uint8_t& hint = lastHit_[fc & 7u];
    AtcEntry& last = atc_[hint];
    if (last.valid && last.fc == fc && last.logicalPage == page) return &last;
    for (size_t i = 0; i < atc_.size(); ++i) {
        AtcEntry& e = atc_[i];
        if (e.valid && e.fc == fc && e.logicalPage == page) {
            hint = uint8_t(i);
            return &e;
        }
    }
    return nullptr;
}

void Mc68030Mmu::invalidate(Address logical, unsigned fc) {
    if (AtcEntry* e = lookup(logical, fc)) e->valid = false;
}

void Mc68030Mmu::insert(Address logical, unsigned fc, const Search& s) {
    invalidate(logical, fc);
    // an invalid entry first, else pseudo-lru; exact algorithm unknown
    AtcEntry* slot = nullptr;
    for (AtcEntry& e : atc_)
        if (!e.valid) { slot = &e; break; }
    if (slot == nullptr) {
        for (AtcEntry& e : atc_)
            if (!e.history) { slot = &e; break; }
        if (slot == nullptr) {
            for (AtcEntry& e : atc_) e.history = false;
            slot = &atc_[0];
        }
    }
    const unsigned shift = pageShift();
    slot->valid = true;
    slot->fc = fc;
    slot->logicalPage = logical >> shift;
    slot->physicalPage = s.physical >> shift;
    // B set for any fault during the search
    slot->busError = s.invalid || s.busError || s.limit ||
                     s.supervisorViolation;
    slot->cacheInhibit = s.cacheInhibit;
    slot->writeProtect = s.writeProtect;
    slot->modified = s.modified;
    slot->history = true;
}

Mc68030Mmu::Search Mc68030Mmu::search(Address logical, unsigned fc,
                                      bool write, bool updateHistory,
                                      unsigned maxLevels) {
    Search s;
    const uint32_t tc = r_.tc;
    const unsigned is = (tc >> 16) & 0xFu;
    const unsigned ps = (tc >> 20) & 0xFu;
    const unsigned ti[4] = {(tc >> 12) & 0xFu, (tc >> 8) & 0xFu,
                            (tc >> 4) & 0xFu, tc & 0xFu};
    // a zero TIx ends the levels
    unsigned levels = 0;
    while (levels < 4 && ti[levels] != 0) ++levels;

    // level k's index, below the initial shift
    auto consumedBefore = [&](unsigned k) {
        unsigned n = is;
        for (unsigned i = 0; i < k; ++i) n += ti[i];
        return n;
    };
    auto indexAt = [&](unsigned k) -> uint32_t {
        const unsigned top = consumedBefore(k);
        const unsigned width = ti[k];
        if (width == 0 || top + width > 32) return 0;
        return (logical >> (32u - top - width)) & ((1u << width) - 1u);
    };
    // early termination adds the unused page bits (9.5.3.1)
    // figure 9-21's caption disagrees; the prose and sum agree
    auto offsetAfter = [&](unsigned consumedLevels) -> uint32_t {
        const unsigned top = consumedBefore(consumedLevels);
        if (top >= 32) return 0;
        return logical & (0xFFFFFFFFu >> top);
    };
    (void)ps;

    const bool supervisorSpace = (fc & 4u) != 0;
    // SRP only with SRE and FC2 (table 9-2)
    const uint64_t root = ((tc & kTcSre) && supervisorSpace) ? r_.srp : r_.crp;
    const uint32_t rootUpper = static_cast<uint32_t>(root >> 32);
    const uint32_t rootLower = static_cast<uint32_t>(root);
    const uint32_t rootDt = rootUpper & kDtMask;

    if (rootDt == kDtPage) {
        // root DT $1: limit-checked; PTEST returns $0 (9.7.1)
        if (levels > 0 && outOfBounds(rootUpper, indexAt(0))) {
            s.limit = s.invalid = true;
            return s;
        }
        s.physical = (rootLower & kTableAddress) + offsetAfter(0);
        s.earlyTermination = true;
        return s;
    }

    uint32_t table = rootLower & kTableAddress;
    unsigned size = (rootDt == kDtShort) ? 4u : 8u;
    // the root is long: its limit applies to the first index
    bool parentLong = true;
    uint32_t parentUpper = rootUpper;
    bool fromRoot = true;

    // fetch one descriptor, update history, accrue status (figure 9-29)
    uint32_t upper = 0, lower = 0;
    auto fetch = [&](Address at, unsigned bytes, bool isPageLevel,
                     bool indirect = false) -> bool {
        uint32_t first = 0, second = 0;
        if (indirect) (bytes == 8 ? s.longIndirect : s.shortIndirect) = true;
        else if (bytes == 8) ++s.longDescriptors;
        else ++s.shortDescriptors;
        if (!readTable(at, first)) {
            s.busError = s.invalid = true;
            return false;
        }
        if (bytes == 8) {
            if (!readTable(at + 4, second)) {
                s.busError = s.invalid = true;
                return false;
            }
        }
        // the address of the first long is returned
        s.lastDescriptor = at;
        ++s.levels;
        upper = first;
        lower = second;
        const uint32_t dt = first & kDtMask;
        if (dt == kDtInvalid) {
            s.invalid = true;
            return false;
        }
        const bool isPage = dt == kDtPage || isPageLevel;
        s.writeProtect = s.writeProtect || (first & kWp);
        if (bytes == 8 && (first & kSupervisorOnly) && !supervisorSpace)
            s.supervisorViolation = true;

        if (updateHistory) {
            uint32_t updated = first | kUsed;
            if (dt == kDtPage && write && !s.writeProtect &&
                !s.supervisorViolation)
                updated |= kModified;
            // U is set before access, never cleared; no write if already set
            if (updated != first) {
                if (dt == kDtPage) s.pageHistoryWrite = true;
                else ++s.pointerUsedWrites;
                if (!bus_.writeLong(at, updated)) {
                    s.busError = s.invalid = true;
                    return false;
                }
                first = updated;
                upper = updated;
            }
        }
        if (dt == kDtPage) {
            s.cacheInhibit = (first & kCi) != 0;
            s.modified = (first & kModified) != 0;
            s.longPage = bytes == 8;
        }
        (void)isPage;
        // an S bit on a user search ends it (9.5.5.3)
        return !s.supervisorViolation;
    };

    auto pageBase = [&](unsigned bytes) -> uint32_t {
        return (bytes == 8 ? lower : upper) & kPageAddress;
    };

    // --- the function code level (tc.fcl) ---
    if (tc & kTcFcl) {
        s.functionCodeLookup = true;
        if (s.levels >= maxLevels) return s;
        // the fc level has no limit check (figure 9-28)
        if (!fetch(table + fc * size, size, false)) return s;
        const uint32_t dt = upper & kDtMask;
        if (dt == kDtPage) {
            s.physical = pageBase(size) + offsetAfter(0);
            s.earlyTermination = true;
            return s;
        }
        parentLong = size == 8;
        parentUpper = upper;
        table = (size == 8 ? lower : upper) & kTableAddress;
        size = (dt == kDtShort) ? 4u : 8u;
        fromRoot = false;
    }
    (void)fromRoot;

    // --- the address levels, a to d ---
    for (unsigned k = 0; k < levels; ++k) {
        if (s.levels >= maxLevels) return s;
        const uint32_t index = indexAt(k);
        // only a long parent has a limit
        if (parentLong && outOfBounds(parentUpper, index)) {
            s.limit = s.invalid = true;
            return s;
        }
        const unsigned bytes = size;
        const bool bottom = k + 1 == levels;
        if (!fetch(table + index * bytes, bytes, bottom)) return s;
        const uint32_t dt = upper & kDtMask;

        if (dt == kDtPage) {
            if (bottom) {
                const uint32_t pageMask = (1u << ((r_.tc >> 20) & 0xFu)) - 1u;
                s.physical = (pageBase(bytes) & ~pageMask) | (logical & pageMask);
            } else {
                // a long early termination limits the next index
                if (bytes == 8 && outOfBounds(upper, indexAt(k + 1))) {
                    s.limit = s.invalid = true;
                    return s;
                }
                s.physical = pageBase(bytes) + offsetAfter(k + 1);
                s.earlyTermination = true;
            }
            return s;
        }

        if (bottom) {
            // indirect: points to a page descriptor (9.5.3.2)
            const Address target = (bytes == 8 ? lower : upper) &
                                   kDescriptorAddress;
            const unsigned targetBytes = (dt == kDtShort) ? 4u : 8u;
            if (s.levels >= maxLevels) return s;
            if (!fetch(target, targetBytes, true, true)) return s;
            if ((upper & kDtMask) != kDtPage) {
                s.invalid = true;
                return s;
            }
            const uint32_t pageMask = (1u << ((r_.tc >> 20) & 0xFu)) - 1u;
            s.physical = (pageBase(targetBytes) & ~pageMask) |
                         (logical & pageMask);
            return s;
        }

        parentLong = bytes == 8;
        parentUpper = upper;
        table = (bytes == 8 ? lower : upper) & kTableAddress;
        size = (dt == kDtShort) ? 4u : 8u;
    }
    return s;
}

unsigned Mc68030Mmu::searchClocks(const Search& s) {
    // section 11.7's script, two-clock bus cycles
    constexpr unsigned kBus = 2;
    constexpr unsigned kCough = 7;        // "6 to 9 clocks ... use 7 as average"
    constexpr unsigned kStartup = 8;      // "4 boxes of startup, when no FCL"
    constexpr unsigned kTermination = 8;  // "4 boxes of termination"
    unsigned clocks = kCough + (s.functionCodeLookup ? kStartup - 2 : kStartup) +
                      kTermination;
    // "long page is one box less than long pointer"
    unsigned longClocks = s.longDescriptors * (6 + kBus);
    if (s.longPage && longClocks >= 2) longClocks -= 2;
    clocks += longClocks;
    clocks += s.shortDescriptors * (3 + kBus);
    clocks += s.pointerUsedWrites * 4;               // "4 + max(bus-3,0)"
    clocks += s.pageHistoryWrite ? 2u : 0u;          // "2 + max(bus-3,0)"
    if (s.longIndirect) clocks += 2 + 2 * kBus;
    else if (s.shortIndirect) clocks += 3 + kBus;
    if (s.earlyTermination) clocks += 3;             // "et_delay=3"
    return clocks;
}

Mc68030Mmu::Translation Mc68030Mmu::translate(Address logical, unsigned fc,
                                              Access access) {
    Translation t;
    t.physical = logical;
    // cpu space is physical (9.2.1)
    if (fc == 7u) return t;
    // TTx ignore TC's E bit
    bool ci = false;
    if (transparent(logical, fc, access, ci)) {
        t.cacheInhibit = ci;
        return t;
    }
    if ((r_.tc & kTcEnable) == 0) return t;
    const bool writes = access != Access::Read;
    // miss, write with M clear: search and retry; three passes (figure 9-8)
    for (int pass = 0; pass < 3; ++pass) {
        AtcEntry* e = lookup(logical, fc);
        if (e == nullptr) {
            const Search found = search(logical, fc, writes, true, 7);
            searchCycles_ += searchClocks(found);
            totalSearchClocks_ += searchClocks(found);
            insert(logical, fc, found);
            continue;
        }
        e->history = true;
        if (e->busError) { t.fault = true; return t; }
        if (writes && e->writeProtect) { t.fault = true; return t; }
        if (writes && !e->modified && pass < 2) {
            const Search found = search(logical, fc, true, true, 7);
            searchCycles_ += searchClocks(found);
            totalSearchClocks_ += searchClocks(found);
            insert(logical, fc, found);
            continue;
        }
        const unsigned shift = pageShift();
        const uint32_t pageMask = (shift >= 32) ? 0xFFFFFFFFu
                                                : ((1u << shift) - 1u);
        t.physical = (e->physicalPage << shift) | (logical & pageMask);
        t.cacheInhibit = e->cacheInhibit;
        return t;
    }
    t.fault = true;
    return t;
}

bool Mc68030Mmu::peek(Address logical, unsigned fc,
                      const std::function<bool(Address, uint32_t&)>& read,
                      Address& physical) {
    physical = logical;
    if (fc == 7u) return true;
    bool ci = false;
    if (transparent(logical, fc, Access::Read, ci)) return true;
    if ((r_.tc & kTcEnable) == 0) return true;
    const unsigned shift = pageShift();
    const uint32_t pageMask = (shift >= 32) ? 0xFFFFFFFFu : ((1u << shift) - 1u);
    // what the processor would use: a resident entry, untouched
    const uint32_t page = logical >> shift;
    for (const AtcEntry& e : atc_) {
        if (e.valid && e.fc == fc && e.logicalPage == page) {
            if (e.busError) return false;
            physical = (e.physicalPage << shift) | (logical & pageMask);
            return true;
        }
    }
    peekRead_ = &read;
    const Search s = search(logical, fc, false, false, 7);
    peekRead_ = nullptr;
    if (s.invalid || s.busError || s.limit || s.supervisorViolation) return false;
    physical = s.physical;
    return true;
}

bool Mc68030Mmu::loadTc(uint32_t value, bool flushAtc) {
    r_.tc = value & kTcImplemented;
    if (flushAtc) flushAll();
    if ((r_.tc & kTcEnable) == 0) return true;
    // TIx + PS + IS must be 32; PS $0-$7 reserved (9.7.2, 9.7.5.3)
    const unsigned ps = (r_.tc >> 20) & 0xFu;
    unsigned sum = ps + ((r_.tc >> 16) & 0xFu);
    for (int shift = 12; shift >= 0; shift -= 4) {
        const unsigned field = (r_.tc >> shift) & 0xFu;
        if (field == 0) break;
        sum += field;
    }
    if (ps < 8u || sum != 32u) {
        r_.tc &= ~kTcEnable;
        return false;
    }
    return true;
}

bool Mc68030Mmu::loadCrp(uint64_t value, bool flushAtc) {
    const uint64_t masked =
        (uint64_t(uint32_t(value >> 32) & kRootUpperImplemented) << 32) |
        (uint32_t(value) & kRootLowerImplemented);
    r_.crp = masked;
    if (flushAtc) flushAll();
    return ((masked >> 32) & kDtMask) != kDtInvalid;
}

bool Mc68030Mmu::loadSrp(uint64_t value, bool flushAtc) {
    const uint64_t masked =
        (uint64_t(uint32_t(value >> 32) & kRootUpperImplemented) << 32) |
        (uint32_t(value) & kRootLowerImplemented);
    r_.srp = masked;
    if (flushAtc) flushAll();
    return ((masked >> 32) & kDtMask) != kDtInvalid;
}

void Mc68030Mmu::loadTt(unsigned which, uint32_t value, bool flushAtc) {
    (which == 0 ? r_.tt0 : r_.tt1) = value & kTtImplemented;
    if (flushAtc) flushAll();
}

void Mc68030Mmu::flushAll() {
    for (AtcEntry& e : atc_) e.valid = false;
}

void Mc68030Mmu::flush(unsigned fc, unsigned mask) {
    for (AtcEntry& e : atc_)
        if (e.valid && ((e.fc ^ fc) & mask & 7u) == 0) e.valid = false;
}

void Mc68030Mmu::flush(unsigned fc, unsigned mask, Address logical) {
    const uint32_t page = logical >> pageShift();
    for (AtcEntry& e : atc_)
        if (e.valid && ((e.fc ^ fc) & mask & 7u) == 0 && e.logicalPage == page)
            e.valid = false;
}

void Mc68030Mmu::load(Address logical, unsigned fc, bool write) {
    // PLOAD: as an access; its time is the search
    const Search found = search(logical, fc, write, true, 7);
    searchCycles_ += searchClocks(found);
            totalSearchClocks_ += searchClocks(found);
    insert(logical, fc, found);
}

Address Mc68030Mmu::test(Address logical, unsigned fc, bool write,
                         unsigned level) {
    uint16_t sr = 0;
    Address last = 0;
    if (level == 0) {
        // T in MMUSR: the rest undefined (table 9-3)
        bool ci = false;
        if (transparent(logical, fc, write ? Access::Write : Access::Read, ci)) {
            sr = kSrTransparent;
        } else if (const AtcEntry* e = lookup(logical, fc)) {
            if (e->busError) sr |= kSrBusError | kSrInvalid;
            if (e->writeProtect) sr |= kSrWriteProtect;
            if (e->modified) sr |= kSrModified;
        } else {
            sr = kSrInvalid;
        }
    } else {
        const Search s = search(logical, fc, write, false, level);
        if (s.busError) sr |= kSrBusError;
        if (s.limit) sr |= kSrLimit;
        if (s.supervisorViolation) sr |= kSrSupervisor;
        if (s.writeProtect) sr |= kSrWriteProtect;
        // I: invalid descriptor, or B or L set
        if (s.invalid || s.busError || s.limit) sr |= kSrInvalid;
        if (s.modified) sr |= kSrModified;
        sr |= static_cast<uint16_t>(s.levels & kSrLevels);
        last = s.lastDescriptor;
    }
    r_.mmusr = sr;
    return last;
}

unsigned Mc68030Mmu::validEntries() const {
    unsigned n = 0;
    for (const AtcEntry& e : atc_) n += e.valid ? 1u : 0u;
    return n;
}

}  // namespace happymac
