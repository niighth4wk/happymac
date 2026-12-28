// mc68040_mmu.cpp - the mc68040's memory management units
// references: M68040 User's Manual sec. 3, 8 ("UM"); M68000PRM ("PRM")

#include "happymac/cpu/m68k/mc68040_mmu.hpp"

namespace happymac {
namespace {

// table descriptors, figure 3-11
constexpr uint32_t kUdtResident = 1u << 1;      ///< "10 or 11 = Resident"
constexpr uint32_t kWriteProtect = 1u << 2;     ///< W
constexpr uint32_t kUsed = 1u << 3;             ///< U
// page descriptors, figure 3-12
constexpr uint32_t kModified = 1u << 4;         ///< M
constexpr uint32_t kSupervisorOnly = 1u << 7;   ///< S
constexpr uint32_t kGlobal = 1u << 10;          ///< G
constexpr unsigned kCmShift = 5;
constexpr unsigned kUpaShift = 8;
constexpr uint32_t kPdtMask = 3u;
constexpr uint32_t kPdtInvalid = 0u;            ///< "00 = Invalid"
constexpr uint32_t kPdtIndirect = 2u;           ///< "10 = Indirect"

// table address fields (UM 3.2.1)
constexpr uint32_t kRootTableAddress = 0xFFFFFE00u;
constexpr uint32_t kPointerTableAddress = 0xFFFFFE00u;
constexpr uint32_t kPageTableAddress4K = 0xFFFFFF00u;
constexpr uint32_t kPageTableAddress8K = 0xFFFFFF80u;
constexpr uint32_t kIndirectAddress = 0xFFFFFFFCu;

}  // namespace

bool Mc68040Mmu::ttMatches(uint32_t tt, Address logical, bool supervisor) {
    // TTR match: base, mask, S field (UM 3.1.3, 3.4)
    if ((tt & kTtEnable) == 0) return false;
    const unsigned s = (tt >> kTtSShift) & 3u;
    if (s == 0u && supervisor) return false;
    if (s == 1u && !supervisor) return false;
    const uint32_t base = tt >> 24;
    const uint32_t mask = (tt >> 16) & 0xFFu;
    return (((logical >> 24) ^ base) & ~mask & 0xFFu) == 0;
}

bool Mc68040Mmu::transparent(Address logical, bool supervisor, Unit unit,
                             uint32_t& matched) const {
    // both match: TT0 wins; each unit has its own pair
    const uint32_t tt0 = unit == Unit::Instruction ? r_.itt0 : r_.dtt0;
    const uint32_t tt1 = unit == Unit::Instruction ? r_.itt1 : r_.dtt1;
    if (ttMatches(tt0, logical, supervisor)) { matched = tt0; return true; }
    if (ttMatches(tt1, logical, supervisor)) { matched = tt1; return true; }
    return false;
}

Mc68040Mmu::AtcEntry* Mc68040Mmu::lookup(Atc& atc, Address logical,
                                         bool supervisor) {
    // ATC index: four bits above the page offset (UM 3.3)
    const uint32_t page = logical >> pageShift();
    // a tag is in one way at most, so the last hit answers exactly
    const unsigned index = page & (kAtcSets - 1u);
    auto& set = atc.sets[index];
    AtcEntry& last = set[atc.hint[index]];
    if (last.valid && last.supervisor == supervisor && last.logicalPage == page)
        return &last;
    for (unsigned w = 0; w < kAtcWays; ++w) {
        AtcEntry& e = set[w];
        if (e.valid && e.supervisor == supervisor && e.logicalPage == page) {
            atc.hint[index] = uint8_t(w);
            return &e;
        }
    }
    return nullptr;
}

Mc68040Mmu::AtcEntry& Mc68040Mmu::insert(Atc& atc, Address logical,
                                         bool supervisor, const Search& s) {
    // invalid entry first, else a 2-bit counter (UM 3.3)
    const uint32_t page = logical >> pageShift();
    auto& set = atc.sets[page & (kAtcSets - 1u)];
    AtcEntry* slot = nullptr;
    for (AtcEntry& e : set)
        if (!e.valid) { slot = &e; break; }
    if (slot == nullptr) slot = &set[atc.counter & (kAtcWays - 1u)];
    if (slot->valid) forgetPage(atc, slot->logicalPage);
    forgetPage(atc, page);
    AtcEntry& e = *slot;
    e.valid = true;
    e.supervisor = supervisor;
    e.logicalPage = page;
    e.global = s.global;
    e.physicalPage = s.physicalPage;
    e.resident = s.resident && !s.busError;
    e.supervisorOnly = s.supervisorOnly;
    e.writeProtect = s.writeProtect;
    e.modified = s.modified;
    e.cacheMode = s.cacheMode;
    e.userAttributes = s.userAttributes;
    return e;
}

Mc68040Mmu::Search Mc68040Mmu::search(Address logical, bool supervisor,
                                      Access access) {
    ++tableSearches_;
    Search s;
    // read-modify-write counts as a write (8.4.6.7)
    const bool write = access != Access::Read;
    bool wp = false;

    const uint32_t ri = logical >> 25;
    const uint32_t pi = (logical >> 18) & 0x7Fu;
    const uint32_t pgi = page8K() ? (logical >> 13) & 0x1Fu
                                  : (logical >> 12) & 0x3Fu;

    // a pointer U write follows the next level's read (figure 3-10)
    bool scheduled = false;
    Address scheduledAt = 0;
    uint32_t scheduledValue = 0;
    auto runScheduled = [&]() {
        if (!scheduled) return true;
        scheduled = false;
        return bus_.writeLong(scheduledAt, scheduledValue, false);
    };

    // FC2 picks URP or SRP (figure 3-9)
    const Address rootAddress =
        ((supervisor ? r_.srp : r_.urp) & kRootTableAddress) + ri * 4u;
    uint32_t root = 0;
    if (!bus_.readLong(rootAddress, root)) { s.busError = true; return s; }
    // UDT 00 or 01 is invalid: nonresident
    if ((root & kUdtResident) == 0) return s;
    wp = wp || (root & kWriteProtect) != 0;
    s.writeProtect = wp;  // MMUSR W: any descriptor encountered
    if ((root & kUsed) == 0) {
        scheduled = true;
        scheduledAt = rootAddress;
        scheduledValue = root | kUsed;
    }

    const Address pointerAddress = (root & kPointerTableAddress) + pi * 4u;
    uint32_t pointer = 0;
    if (!bus_.readLong(pointerAddress, pointer)) { s.busError = true; return s; }
    if (!runScheduled()) { s.busError = true; return s; }
    if ((pointer & kUdtResident) == 0) return s;
    wp = wp || (pointer & kWriteProtect) != 0;
    s.writeProtect = wp;  // MMUSR W: any descriptor encountered
    if ((pointer & kUsed) == 0) {
        scheduled = true;
        scheduledAt = pointerAddress;
        scheduledValue = pointer | kUsed;
    }

    Address pageAddress =
        (pointer & (page8K() ? kPageTableAddress8K : kPageTableAddress4K)) +
        pgi * 4u;
    uint32_t page = 0;
    if (!bus_.readLong(pageAddress, page)) { s.busError = true; return s; }
    if (!runScheduled()) { s.busError = true; return s; }

    if ((page & kPdtMask) == kPdtInvalid) return s;
    if ((page & kPdtMask) == kPdtIndirect) {
        // an indirect target must not be indirect (3.2.4.1)
        pageAddress = page & kIndirectAddress;
        if (!bus_.readLong(pageAddress, page)) { s.busError = true; return s; }
        const uint32_t pdt = page & kPdtMask;
        if (pdt == kPdtInvalid || pdt == kPdtIndirect) return s;
    }

    wp = wp || (page & kWriteProtect) != 0;
    s.supervisorOnly = (page & kSupervisorOnly) != 0;
    const bool used = (page & kUsed) != 0;
    const bool modified = (page & kModified) != 0;
    // M set before a write, unless a violation (3.2.2.3)
    const bool violation = s.supervisorOnly && !supervisor;
    bool ok = true;
    // table 3-1, U and M updates
    if (!write || wp || violation) {
        if (!used) ok = bus_.writeLong(pageAddress, page | kUsed, true);
        s.modified = modified;
    } else if (!used && !modified) {
        ok = bus_.writeLong(pageAddress, page | kUsed | kModified, false);
        s.modified = true;
    } else if (!used) {
        ok = bus_.writeLong(pageAddress, page | kUsed, true);
        s.modified = true;
    } else if (!modified) {
        ok = bus_.writeLong(pageAddress, page | kModified, false);
        s.modified = true;
    } else {
        s.modified = true;
    }
    if (!ok) { s.busError = true; return s; }

    s.resident = true;
    s.writeProtect = wp;
    s.global = (page & kGlobal) != 0;
    s.cacheMode = static_cast<CacheMode>((page >> kCmShift) & 3u);
    s.userAttributes = (page >> kUpaShift) & 3u;
    s.physicalPage = page >> pageShift();
    return s;
}

bool Mc68040Mmu::peek(Address logical, bool supervisor, Unit unit,
                      const std::function<uint32_t(Address)>& readPhysical,
                      Address& physical) const {
    physical = logical;
    uint32_t matched = 0;
    if (transparent(logical, supervisor, unit, matched)) return true;
    if ((r_.tc & kTcEnable) == 0) return true;
    const uint32_t ri = logical >> 25;
    const uint32_t pi = (logical >> 18) & 0x7Fu;
    const uint32_t pgi = page8K() ? (logical >> 13) & 0x1Fu : (logical >> 12) & 0x3Fu;
    const uint32_t root = readPhysical(((supervisor ? r_.srp : r_.urp) & kRootTableAddress) + ri * 4u);
    if ((root & kUdtResident) == 0) return false;
    const uint32_t pointer = readPhysical((root & kPointerTableAddress) + pi * 4u);
    if ((pointer & kUdtResident) == 0) return false;
    uint32_t page = readPhysical((pointer & (page8K() ? kPageTableAddress8K : kPageTableAddress4K)) + pgi * 4u);
    if ((page & kPdtMask) == kPdtInvalid) return false;
    if ((page & kPdtMask) == kPdtIndirect) {
        page = readPhysical(page & kIndirectAddress);
        if ((page & kPdtMask) == kPdtInvalid || (page & kPdtMask) == kPdtIndirect) return false;
    }
    const Address offsetMask = (Address(1) << pageShift()) - 1u;
    physical = ((page >> pageShift()) << pageShift()) | (logical & offsetMask);
    return true;
}

Mc68040Mmu::Translation Mc68040Mmu::translateUncached(Address logical,
                                                      bool supervisor,
                                                      Access access, Unit unit) {
    Translation t;
    t.physical = logical;
    const bool write = access != Access::Read;
    const unsigned shift = pageShift();
    const Address offset = logical & ((Address(1) << shift) - 1u);
    Memo& memo = memoFor(unit, logical >> shift);
    // a page that maps to itself, remembered without the atc
    auto rememberIdentity = [&](bool writable) {
        memo.generation = generation_;
        memo.number = ++memosWritten_;
        memo.logicalPage = logical >> shift;
        memo.physicalPage = logical >> shift;
        memo.supervisor = supervisor;
        memo.writable = writable;
        memo.throughAtc = false;
        memo.cacheMode = t.cacheMode;
        memo.userAttributes = t.userAttributes;
    };

    // TTRs first, independent of E (UM 3.5, 3.1.3)
    // a TTR matches on bits 31-24, so a whole page matches or none of it
    uint32_t tt = 0;
    if (transparent(logical, supervisor, unit, tt)) {
        // TTR W: writes aborted as nonresident
        if ((tt & kTtWriteProtect) && write) t.fault = true;
        t.cacheMode = static_cast<CacheMode>((tt >> kTtCmShift) & 3u);
        t.userAttributes = (tt >> kTtUShift) & 3u;
        if (!t.fault) rememberIdentity((tt & kTtWriteProtect) == 0u);
        return t;
    }
    // translation off: physical, write-through (UM 3.1.2)
    if ((r_.tc & kTcEnable) == 0) {
        rememberIdentity(true);
        return t;
    }

    Atc& atc = atcFor(unit);
    atc.counter = (atc.counter + 1u) & (kAtcWays - 1u);
    AtcEntry* e = lookup(atc, logical, supervisor);
    if (e == nullptr) {
        e = &insert(atc, logical, supervisor, search(logical, supervisor, access));
    } else if (write && e->resident && !e->modified && !e->writeProtect &&
               !(e->supervisorOnly && !supervisor)) {
        // a write with M clear searches again (UM 3.3)
        const Search s = search(logical, supervisor, access);
        e->valid = false;
        e = &insert(atc, logical, supervisor, s);
    }

    // abort: not resident, write-protected, or S (figure 3-22)
    if (!e->resident || (e->writeProtect && write) ||
        (e->supervisorOnly && !supervisor)) {
        t.fault = true;
        return t;
    }
    t.physical = (e->physicalPage << shift) | offset;
    t.cacheMode = e->cacheMode;
    t.userAttributes = e->userAttributes;
    memo.generation = generation_;
    memo.number = ++memosWritten_;
    memo.logicalPage = logical >> shift;
    memo.physicalPage = e->physicalPage;
    memo.supervisor = supervisor;
    memo.writable = e->modified && !e->writeProtect;
    memo.throughAtc = true;
    memo.cacheMode = e->cacheMode;
    memo.userAttributes = e->userAttributes;
    return t;
}

void Mc68040Mmu::flushPage(Address logical, bool supervisor,
                           bool nonGlobalOnly) {
    // PFLUSH by address and fc; PFLUSHN nonglobal only
    for (Atc* atc : {&iatc_, &datc_}) {
        AtcEntry* e = lookup(*atc, logical, supervisor);
        if (e != nullptr && !(nonGlobalOnly && e->global)) e->valid = false;
    }
    ++generation_;
}

void Mc68040Mmu::flushAll(bool nonGlobalOnly) {
    for (Atc* atc : {&iatc_, &datc_})
        for (auto& set : atc->sets)
            for (AtcEntry& e : set)
                if (!(nonGlobalOnly && e.global)) e.valid = false;
    ++generation_;
}

void Mc68040Mmu::test(Address logical, unsigned fc, bool write) {
    // PTEST: fc from DFC; ATC by program or data space
    const bool supervisor = (fc & 4u) != 0;
    const Unit unit = (fc & 3u) == 2u ? Unit::Instruction : Unit::Data;

    // a TTR match: T and R set, the rest zero
    uint32_t tt = 0;
    if (transparent(logical, supervisor, unit, tt)) {
        r_.mmusr = kSrTransparent | kSrResident;
        return;
    }

    // PTEST flushes then makes an entry; W sets M
    Atc& atc = atcFor(unit);
    if (AtcEntry* e = lookup(atc, logical, supervisor)) e->valid = false;
    ++generation_;
    const Search s =
        search(logical, supervisor, write ? Access::Write : Access::Read);
    insert(atc, logical, supervisor, s);

    // B set: all other bits zero
    if (s.busError) { r_.mmusr = kSrBusError; return; }
    uint32_t sr = 0;
    if (s.resident) {
        sr |= (s.physicalPage << pageShift()) & 0xFFFFF000u;
        if (s.global) sr |= kSrGlobal;
        sr |= s.userAttributes << kSrUShift;
        if (s.supervisorOnly) sr |= kSrSupervisor;
        sr |= static_cast<uint32_t>(s.cacheMode) << kSrCmShift;
        if (s.modified) sr |= kSrModified;
        sr |= kSrResident;
    }
    if (s.writeProtect) sr |= kSrWriteProtect;
    r_.mmusr = sr;
}

unsigned Mc68040Mmu::validEntries(Unit unit) const {
    const Atc& atc = unit == Unit::Instruction ? iatc_ : datc_;
    unsigned n = 0;
    for (const auto& set : atc.sets)
        for (const AtcEntry& e : set)
            if (e.valid) ++n;
    return n;
}

}  // namespace happymac
