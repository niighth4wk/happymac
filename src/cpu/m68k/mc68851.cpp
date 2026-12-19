// mc68851.cpp - the mc68851 paged memory management unit
// references: MC68851 PMMU User's Manual, 3rd ed. 1988 (MC68851UM/AD), sec. 5-7, 10, 11

#include "happymac/cpu/m68k/mc68851.hpp"

namespace happymac {
namespace {

// descriptor fields, low in the first long (figures 5-12 to 5-20)
constexpr uint32_t kDtMask = 3u;
constexpr uint32_t kDtInvalid = 0u;
constexpr uint32_t kDtPage = 1u;
constexpr uint32_t kDtShort = 2u;      // "valid 4 byte"
constexpr uint32_t kWp = 1u << 2;
constexpr uint32_t kUsed = 1u << 3;
constexpr uint32_t kModified = 1u << 4;
constexpr uint32_t kLock = 1u << 5;
constexpr uint32_t kCi = 1u << 6;
constexpr uint32_t kGate = 1u << 7;
constexpr uint32_t kSupervisorOnly = 1u << 8;   // long formats only
constexpr uint32_t kShared = 1u << 9;           // long formats and root pointers
// a long descriptor's ral, bits 47-45, and wal, 44-42 (5.1.5.3.3-4)
constexpr unsigned kRalShift = 13;
constexpr unsigned kWalShift = 10;
constexpr uint32_t kLevelField = 7u;
constexpr uint32_t kLowerLimit = 1u << 31;      // l/u
constexpr uint32_t kTableAddress = 0xFFFFFFF0u; // "bits [31-4]"
constexpr uint32_t kPageAddress = 0xFFFFFF00u;  // "bits [31-8]"
constexpr uint32_t kIndirectAddress = 0xFFFFFFFCu; // "bits [31-2]"

// root pointers, figure 6-1
constexpr uint32_t kRootUpperImplemented = 0xFFFF0203u;
constexpr uint32_t kRootLowerImplemented = 0xFFFFFFF0u;
// a crp's "address field and l/u bit" pick its rpt slot (5.3.1)
constexpr uint64_t kRootAddressAndBound = (uint64_t(kLowerLimit) << 32) | kRootLowerImplemented;

// fc3 is the dma space, fc2 supervisor (5.1.4.2)
constexpr unsigned kFcDma = 8u;
constexpr unsigned kFcSupervisor = 4u;
constexpr unsigned kCpuSpace = 7u;

// the lw flag: "all entries in the atc but one have been locked" (6.1.2.3)
constexpr unsigned kMostLocked = Mc68851::kAtcEntries - 1u;
// a cpu access searches at most every level
constexpr unsigned kAllLevels = 7u;

// the alcrs, a6-a0 (table 10-1); a7-a15 must be zero
constexpr Address kAlcrSelect = 0x7Fu;
constexpr Address kAlcrCurrentLevel = 0x00u;
constexpr Address kAlcrAccessStatus = 0x04u;
constexpr Address kAlcrIncreaseLevel = 0x08u;
constexpr Address kAlcrDecreaseLevel = 0x0Cu;
constexpr Address kAlcrDescriptorBase = 0x40u;   // one long per function code
constexpr Address kAlcrDescriptorEnd = 0x60u;
// a write-only register, or none, reads as all ones (10.1.2)
constexpr uint8_t kNullValue = 0xFFu;
// mds 1-3: 16, 32 or 64 bytes (6.1.7.3)
constexpr unsigned kDescriptorAlignmentBase = 3u;

uint32_t limitOf(uint32_t upper) { return (upper >> 16) & 0x7FFFu; }

// l/u set: a lower limit; clear: an upper (5.1.5.3.1)
bool outOfBounds(uint32_t upper, uint32_t index) {
    const uint32_t limit = limitOf(upper);
    return (upper & kLowerLimit) ? index < limit : index > limit;
}

uint64_t maskRoot(uint64_t value) {
    return (uint64_t(uint32_t(value >> 32) & kRootUpperImplemented) << 32) |
           (uint32_t(value) & kRootLowerImplemented);
}

}  // namespace

// --- reset and registers ---

void Mc68851::reset() {
    r_.tc &= ~kTcEnable;
    for (uint16_t& b : r_.bac) b &= ~kBacEnable;
    r_.ac &= ~kAcLevelControl;
}

void Mc68851::loadAc(uint16_t v) { r_.ac = v & kAcImplemented; }

void Mc68851::loadBac(unsigned n, uint16_t v) {
    r_.bac[n & 7u] = v & kBacImplemented;
}

std::optional<uint16_t> Mc68851::breakpointAcknowledge(unsigned n) {
    uint16_t& bac = r_.bac[n & 7u];
    if ((bac & kBacEnable) == 0 || (bac & kBacSkipCount) == 0) return std::nullopt;
    bac = uint16_t(bac - 1u);
    return r_.bad[n & 7u];
}

bool Mc68851::breakpointsEnabled() const {
    for (uint16_t b : r_.bac)
        if (b & kBacEnable) return true;
    return false;
}

// --- the access level control interface (sec. 10) ---

uint32_t Mc68851::readAccessLevelControl(Address offset, unsigned bytes) {
    uint32_t v = 0;
    for (unsigned i = 0; i < bytes; ++i)
        v = (v << 8) | ((offset & ~kAlcrSelect) ? kNullValue : readAlcrByte(offset + i));
    return v;
}

void Mc68851::writeAccessLevelControl(Address offset, unsigned bytes, uint32_t value) {
    // above the map: ignored (10.1.1)
    if (offset & ~kAlcrSelect) return;
    unsigned touched = 0;
    for (unsigned i = 0; i < bytes; ++i) {
        const Address at = offset + i;
        writeAlcrByte(at, uint8_t(value >> (8u * (bytes - 1u - i))));
        if (at >= kAlcrDescriptorBase && at < kAlcrDescriptorEnd)
            touched |= 1u << ((at - kAlcrDescriptorBase) >> 2);
    }
    // a descriptor address is checked once written (10.1.2.5)
    for (unsigned fc = 0; fc < 8; ++fc)
        if (touched & (1u << fc)) checkModuleDescriptor(fc);
}

uint8_t Mc68851::readAlcrByte(Address offset) const {
    switch (offset) {
        // cal's level in bits 7-5, val's in 3-1 (10.1.2.1)
        case kAlcrCurrentLevel:
            return uint8_t((r_.cal & kLevelBits) | ((r_.val & kLevelBits) >> 4));
        // mc clear: every read is the illegal code (6.1.7.1)
        case kAlcrAccessStatus:
            return (r_.ac & kAcModuleControl) ? accessStatus_ : kStatusInvalid;
        default:
            return kNullValue;
    }
}

void Mc68851::writeAlcrByte(Address offset, uint8_t value) {
    if (offset >= kAlcrDescriptorBase && offset < kAlcrDescriptorEnd) {
        uint32_t& reg = descriptorAddress_[(offset - kAlcrDescriptorBase) >> 2];
        const unsigned shift = 8u * (3u - (offset & 3u));
        reg = (reg & ~(0xFFu << shift)) | (uint32_t(value) << shift);
        return;
    }
    // mc clear: ial and dal change nothing (6.1.7.1)
    if ((r_.ac & kAcModuleControl) == 0) return;
    if (offset == kAlcrIncreaseLevel) {
        // a call: to the same or a more privileged level (figure 10-4)
        const unsigned n = registerLevel(value);
        const unsigned m = registerLevel(r_.cal);
        if (!callStatus_ || n > m) {
            accessStatus_ = kStatusInvalid;
            return;
        }
        r_.val = r_.cal;
        r_.cal = value & kLevelBits;
        if (n == m) {
            accessStatus_ = kStatusNoChange;
            return;
        }
        // a stack change if any scc bit n to m is set
        bool changeStack = false;
        for (unsigned k = n; k <= m; ++k) changeStack = changeStack || ((r_.scc >> k) & 1u);
        accessStatus_ = changeStack ? kStatusChangeStack : kStatusChange;
    } else if (offset == kAlcrDecreaseLevel) {
        // a return: to the same or a less privileged level (10.1.2.4)
        if (registerLevel(value) < registerLevel(r_.cal)) {
            accessStatus_ = kStatusInvalid;
            return;
        }
        r_.cal = value & kLevelBits;
        r_.val = uint8_t((value << 4) & kLevelBits);
        accessStatus_ = kStatusNoChange;
    }
}

void Mc68851::checkModuleDescriptor(unsigned fc) {
    // module operations on, a valid size, a gate page, aligned (10.1.2.5)
    callStatus_ = false;
    const unsigned mds = r_.ac & kAcDescriptorSize;
    if ((r_.ac & kAcModuleControl) == 0 || mds == 0) return;
    // translation off: no page descriptor, so no g bit
    if (!enabled()) return;
    const Address a = descriptorAddress_[fc & 7u];
    AtcEntry* e = lookup(a, fc);
    if (e == nullptr) {
        // the table search makes the entry (figure 10-3)
        const Search found = search(a, fc, false, true, kAllLevels);
        searchCycles_ += searchClocks(found);
        insert(a, fc, found);
        e = lookup(a, fc);
    }
    if (e == nullptr || e->busError || !e->gate) return;
    e->history = true;
    const Address alignment = (Address(1) << (kDescriptorAlignmentBase + mds)) - 1u;
    callStatus_ = (a & alignment) == 0;
}

bool Mc68851::loadTc(uint32_t value) {
    const bool wasEnabled = (r_.tc & kTcEnable) != 0;
    r_.tc = value & kTcImplemented;
    // e clear flushes the whole atc (6.1.3)
    if ((r_.tc & kTcEnable) == 0) {
        flushAll();
        return true;
    }
    // the check runs only when e goes from clear to set (appendix a, pmove)
    if (wasEnabled) return true;
    // tix + ps + is = 32, and ps bit 3 set (6.1.3, 6.1.3.4)
    const unsigned ps = pageShift();
    unsigned sum = ps + ((r_.tc >> 16) & 0xFu);
    for (int shift = 12; shift >= 0; shift -= 4) sum += (r_.tc >> shift) & 0xFu;
    if ((ps & 8u) == 0 || sum != 32u) {
        // loaded with e cleared
        r_.tc &= ~kTcEnable;
        return false;
    }
    return true;
}

bool Mc68851::loadRoot(Root which, uint64_t value) {
    const uint64_t masked = maskRoot(value);
    // dt 0 is not allowed in a root pointer (5.1.4.1.4): loaded, and refused
    if (((masked >> 32) & kDtMask) == kDtInvalid) {
        (which == Root::Crp ? r_.crp : which == Root::Srp ? r_.srp : r_.drp) = masked;
        return false;
    }
    if (which == Root::Srp) {
        // flushes the supervisor entries, shared ones too (6.1.1)
        r_.srp = masked;
        for (AtcEntry& e : atc_)
            if (e.valid && (e.fc & (kFcDma | kFcSupervisor)) == kFcSupervisor) e.valid = false;
        updateLockWarning();
        return true;
    }
    if (which == Root::Drp) {
        r_.drp = masked;
        for (AtcEntry& e : atc_)
            if (e.valid && (e.fc & kFcDma)) e.valid = false;
        updateLockWarning();
        return true;
    }

    // the crp: the root pointer table (5.3.1)
    r_.crp = masked;
    for (unsigned i = 0; i < kRptEntries; ++i) {
        RptEntry& e = rpt_[i];
        if (e.valid && e.value == masked) {
            currentTa_ = uint8_t(i);
            e.history = true;
            r_.pcsr = uint16_t((r_.pcsr & kPcsrLockWarning) | i);
            return true;
        }
    }
    int slot = -1;
    // the same address and l/u, a new limit or dt: that slot
    for (unsigned i = 0; i < kRptEntries && slot < 0; ++i)
        if (rpt_[i].valid && ((rpt_[i].value ^ masked) & kRootAddressAndBound) == 0) slot = int(i);
    // else an invalid slot, else pseudo-lru as the atc
    for (unsigned i = 0; i < kRptEntries && slot < 0; ++i)
        if (!rpt_[i].valid) slot = int(i);
    if (slot < 0) {
        for (unsigned i = 0; i < kRptEntries && slot < 0; ++i)
            if (!rpt_[i].history) slot = int(i);
        if (slot < 0) {
            for (RptEntry& e : rpt_) e.history = false;
            slot = 0;
        }
    }
    RptEntry& e = rpt_[unsigned(slot)];
    const bool reused = e.valid;
    e.valid = true;
    e.value = masked;
    e.history = true;
    currentTa_ = uint8_t(slot);
    // a slot taken from another task loses that task's entries
    if (reused) invalidateTask(currentTa_);
    r_.pcsr = uint16_t((r_.pcsr & kPcsrLockWarning) | kPcsrFlush | unsigned(slot));
    return true;
}

// --- the atc ---

Mc68851::AtcEntry* Mc68851::lookup(Address logical, unsigned fc) {
    const uint32_t page = logical >> pageShift();
    uint8_t& hint = lastHit_[fc & 15u];
    if (matches(atc_[hint], fc, page)) return &atc_[hint];
    for (unsigned i = 0; i < kAtcEntries; ++i) {
        if (matches(atc_[i], fc, page)) {
            hint = uint8_t(i);
            return &atc_[i];
        }
    }
    return nullptr;
}

void Mc68851::invalidateTask(uint8_t ta) {
    // shared entries belong to no task (5.2.1.1)
    for (AtcEntry& e : atc_)
        if (e.valid && !e.shared && e.ta == ta) e.valid = false;
    updateLockWarning();
}

void Mc68851::updateLockWarning() {
    unsigned locked = 0;
    for (const AtcEntry& e : atc_) locked += (e.valid && e.locked) ? 1u : 0u;
    if (locked >= kMostLocked) r_.pcsr |= kPcsrLockWarning;
    else r_.pcsr &= ~kPcsrLockWarning;
}

void Mc68851::insert(Address logical, unsigned fc, const Search& s) {
    if (AtcEntry* old = lookup(logical, fc)) old->valid = false;
    // an invalid entry, else pseudo-lru among the unlocked (5.2.1.3)
    AtcEntry* slot = nullptr;
    for (AtcEntry& e : atc_)
        if (!e.valid) { slot = &e; break; }
    if (slot == nullptr) {
        for (AtcEntry& e : atc_)
            if (!e.locked && !e.history) { slot = &e; break; }
        if (slot == nullptr) {
            for (AtcEntry& e : atc_)
                if (!e.locked) e.history = false;
            for (AtcEntry& e : atc_)
                if (!e.locked) { slot = &e; break; }
        }
    }
    unsigned locked = 0;
    for (const AtcEntry& e : atc_) locked += (e.valid && e.locked) ? 1u : 0u;
    const unsigned shift = pageShift();
    slot->valid = true;
    slot->fc = fc;
    slot->ta = currentTa_;
    slot->shared = s.shared;
    slot->logicalPage = logical >> shift;
    slot->physicalPage = s.physical >> shift;
    // no translation, or denied: b set (5.2.1.2); past ral too, past wal wp (7.2.2)
    slot->busError = s.invalid || s.busError || s.limit || s.supervisorViolation ||
                     s.readLevelViolation;
    slot->writeProtect = s.writeProtect || s.writeLevelViolation;
    slot->modified = s.modified;
    slot->cacheInhibit = s.cacheInhibit;
    slot->gate = s.gate;
    // l is ignored once 63 entries are locked (5.1.5.3.9)
    slot->locked = s.locked && locked < kMostLocked;
    slot->history = true;
    updateLockWarning();
}

void Mc68851::flushAll() {
    for (AtcEntry& e : atc_) e.valid = false;
    updateLockWarning();
}

void Mc68851::flush(unsigned fc, unsigned mask, bool shared) {
    // (atc fc & mask) = (fc & mask), this task's entries; sg only with pflushs
    for (AtcEntry& e : atc_) {
        if (!e.valid || ((e.fc ^ fc) & mask & 15u) != 0) continue;
        if (e.shared ? shared : e.ta == currentTa_) e.valid = false;
    }
    updateLockWarning();
}

void Mc68851::flush(unsigned fc, unsigned mask, bool shared, Address logical) {
    const uint32_t page = logical >> pageShift();
    for (AtcEntry& e : atc_) {
        if (!e.valid || ((e.fc ^ fc) & mask & 15u) != 0 || e.logicalPage != page) continue;
        if (e.shared ? shared : e.ta == currentTa_) e.valid = false;
    }
    updateLockWarning();
}

void Mc68851::flushRoot(uint64_t value) {
    // no matching rpt entry: nothing is flushed (6.2.5.2)
    const uint64_t masked = maskRoot(value);
    for (unsigned i = 0; i < kRptEntries; ++i) {
        if (rpt_[i].valid && rpt_[i].value == masked) {
            rpt_[i].valid = false;
            invalidateTask(uint8_t(i));
            return;
        }
    }
}

unsigned Mc68851::validEntries() const {
    unsigned n = 0;
    for (const AtcEntry& e : atc_) n += e.valid ? 1u : 0u;
    return n;
}

// --- the table search (5.1, figures 5-23 to 5-27) ---

Mc68851::Search Mc68851::search(Address logical, unsigned fc, bool write,
                                bool updateHistory, unsigned maxLevels) {
    Search s;
    s.write = write;
    const uint32_t tc = r_.tc;
    const unsigned is = (tc >> 16) & 0xFu;
    const unsigned ps = pageShift();
    const unsigned ti[4] = {(tc >> 12) & 0xFu, (tc >> 8) & 0xFu,
                            (tc >> 4) & 0xFu, tc & 0xFu};
    unsigned levels = 0;
    while (levels < 4 && ti[levels] != 0) ++levels;
    const uint32_t pageMask = (ps >= 32) ? 0xFFFFFFFFu : ((1u << ps) - 1u);

    auto consumedBefore = [&](unsigned k) {
        unsigned n = is;
        for (unsigned i = 0; i < k; ++i) n += ti[i];
        return n;
    };
    auto indexAt = [&](unsigned k) -> uint32_t {
        if (k >= levels) return 0;
        const unsigned top = consumedBefore(k);
        const unsigned width = ti[k];
        if (top + width > 32) return 0;
        return (logical >> (32u - top - width)) & ((1u << width) - 1u);
    };
    // the logical page bits not yet used, as an offset (5.1.2.1)
    auto unusedPageBits = [&](unsigned consumedLevels) -> uint32_t {
        const unsigned top = consumedBefore(consumedLevels);
        if (top >= 32) return 0;
        return logical & (0xFFFFFFFFu >> top) & ~pageMask;
    };
    // a page frame: its address, then the bits this page lies at
    auto frame = [&](uint32_t base, unsigned consumedLevels) {
        return ((base & ~pageMask) + unusedPageBits(consumedLevels)) | (logical & pageMask);
    };

    const bool supervisorSpace = (fc & (kFcDma | kFcSupervisor)) == kFcSupervisor;
    // ral and wal against the address's level; not for the supervisor (7.2.2)
    const bool checkLevels = levelBits() != 0 && !supervisorSpace;
    const unsigned level = addressLevel(logical);
    // fc3: drp; sre and fc2: srp; else crp (5.1.4.2)
    const bool dma = (fc & kFcDma) != 0;
    const uint64_t root = dma ? r_.drp
                        : ((tc & kTcSre) && (fc & kFcSupervisor)) ? r_.srp : r_.crp;
    const uint32_t rootUpper = uint32_t(root >> 32);
    const uint32_t rootLower = uint32_t(root);
    const uint32_t rootDt = rootUpper & kDtMask;
    s.shared = (rootUpper & kShared) != 0;
    // the drp always looks up by fc (6.1.3.3)
    const bool fcLookup = dma || (tc & kTcFcl);
    s.functionCodeLookup = fcLookup;

    if (rootDt == kDtPage) {
        // a constant offset, limit-checked whatever fcl says (5.1.4.1.4)
        if (outOfBounds(rootUpper, indexAt(0))) {
            s.limit = s.invalid = true;
            return s;
        }
        s.physical = frame(rootLower & kTableAddress, 0);
        s.earlyTermination = true;
        s.found = true;
        return s;
    }
    if (rootDt == kDtInvalid) {
        s.invalid = true;
        return s;
    }

    uint32_t table = rootLower & kTableAddress;
    unsigned size = (rootDt == kDtShort) ? 4u : 8u;
    // the root's limit is ignored under a function code lookup
    bool limitApplies = !fcLookup;
    uint32_t limitUpper = rootUpper;
    bool previousShort = false;

    uint32_t upper = 0, lower = 0;
    // fetch one descriptor and update its history (figure 5-27)
    auto fetch = [&](Address at, unsigned bytes, bool pageLevel, bool indirect) -> bool {
        if (indirect) (bytes == 8 ? s.longIndirect : s.shortIndirect) = true;
        else if (bytes == 8) {
            ++s.longDescriptors;
            if (previousShort) ++s.shortToLong;
        } else {
            ++s.shortDescriptors;
        }
        previousShort = bytes == 4;
        uint32_t first = 0, second = 0;
        if (!readTable(at, first) || (bytes == 8 && !readTable(at + 4, second))) {
            s.busError = s.invalid = true;
            return false;
        }
        s.lastDescriptor = at;
        ++s.levels;
        upper = first;
        lower = second;
        const uint32_t dt = first & kDtMask;
        if (dt == kDtInvalid) {
            s.invalid = true;
            return false;
        }
        const bool page = dt == kDtPage;
        // an indirect descriptor must reach a page or invalid one (5.1.2.2)
        if (indirect && !page) {
            s.invalid = true;
            return false;
        }
        s.writeProtect = s.writeProtect || (first & kWp);
        if (bytes == 8) {
            s.shared = s.shared || (first & kShared);
            if ((first & kSupervisorOnly) && !supervisorSpace) s.supervisorViolation = true;
            if (checkLevels && level > ((first >> kRalShift) & kLevelField))
                s.readLevelViolation = true;
            if (checkLevels && level > ((first >> kWalShift) & kLevelField))
                s.writeLevelViolation = true;
        }
        if (page) {
            s.pageUsedWasSet = (first & kUsed) != 0;
            s.pageModifiedWasSet = (first & kModified) != 0;
            s.longPage = bytes == 8;
        }
        (void)pageLevel;
        if (updateHistory) {
            // u set before access; m on a permitted write (5.1.5.3.11)
            uint32_t updated = first | kUsed;
            if (page && write && !s.writeProtect && !s.supervisorViolation &&
                !s.readLevelViolation && !s.writeLevelViolation)
                updated |= kModified;
            if (updated != first) {
                if (!page) ++(bytes == 8 ? s.longPointerUsedWrites : s.shortPointerUsedWrites);
                if (!bus_.writeLong(at, updated)) {
                    s.busError = s.invalid = true;
                    return false;
                }
                first = updated;
                upper = updated;
            }
        }
        if (page) {
            s.cacheInhibit = (first & kCi) != 0;
            s.modified = (first & kModified) != 0;
            s.gate = (first & kGate) != 0;
            s.locked = (first & kLock) != 0;
        }
        // a user search ends at an s bit
        return !s.supervisorViolation;
    };
    auto baseOf = [&](unsigned bytes) { return bytes == 8 ? lower : upper; };

    // --- the function code level ---
    if (fcLookup) {
        if (s.levels >= maxLevels) return s;
        if (!fetch(table + (fc & 7u) * size, size, false, false)) return s;
        const uint32_t dt = upper & kDtMask;
        if (dt == kDtPage) {
            // a long one limits the a index
            if (size == 8 && outOfBounds(upper, indexAt(0))) {
                s.limit = s.invalid = true;
                return s;
            }
            s.physical = frame(baseOf(size) & kPageAddress, 0);
            s.earlyTermination = s.found = true;
            return s;
        }
        limitApplies = size == 8;
        limitUpper = upper;
        table = baseOf(size) & kTableAddress;
        size = (dt == kDtShort) ? 4u : 8u;
    }

    // --- the address levels, a to d ---
    for (unsigned k = 0; k < levels; ++k) {
        if (s.levels >= maxLevels) return s;
        const uint32_t index = indexAt(k);
        // figure 5-26: only after a long descriptor
        if (limitApplies && outOfBounds(limitUpper, index)) {
            s.limit = s.invalid = true;
            return s;
        }
        const unsigned bytes = size;
        const bool bottom = k + 1 == levels;
        if (!fetch(table + index * bytes, bytes, bottom, false)) return s;
        const uint32_t dt = upper & kDtMask;

        if (dt == kDtPage) {
            if (bottom) {
                s.physical = frame(baseOf(bytes) & kPageAddress, levels);
            } else {
                // a type-2 page descriptor; a long one limits the next index
                if (bytes == 8 && outOfBounds(upper, indexAt(k + 1))) {
                    s.limit = s.invalid = true;
                    return s;
                }
                s.physical = frame(baseOf(bytes) & kPageAddress, k + 1);
                s.earlyTermination = true;
            }
            s.found = true;
            return s;
        }

        if (bottom) {
            // indirect: the address of a page descriptor (5.1.2.2)
            const Address target = baseOf(bytes) & kIndirectAddress;
            const unsigned targetBytes = (dt == kDtShort) ? 4u : 8u;
            if (s.levels >= maxLevels) return s;
            if (!fetch(target, targetBytes, true, true)) return s;
            s.physical = frame(baseOf(targetBytes) & kPageAddress, levels);
            s.found = true;
            return s;
        }

        limitApplies = bytes == 8;
        limitUpper = upper;
        table = baseOf(bytes) & kTableAddress;
        size = (dt == kDtShort) ? 4u : 8u;
    }
    return s;
}

unsigned Mc68851::searchClocks(const Search& s) {
    // section 11.2's script: its defaults, a 3-clock bus cycle, arbitration
    // overlapping startup
    constexpr unsigned kBus = 3;
    constexpr unsigned kBusArbitration = 7;   // "minimum is 7"
    constexpr unsigned kCough = 4;
    constexpr unsigned kTermination = 6;
    constexpr unsigned kPostArbitration = 4;
    // "bus accesses begin sooner if fcl - no limit check"
    const unsigned startup = s.functionCodeLookup ? 4u : 6u;
    unsigned overhead = kCough + startup + kTermination;
    if (kBusArbitration > startup + kCough) overhead = kBusArbitration + kTermination;
    overhead += kPostArbitration;

    const unsigned longIndirect = s.longIndirect ? 1u : 0u;
    const unsigned shortIndirect = s.shortIndirect ? 1u : 0u;
    const unsigned accesses = s.longDescriptors * 2u + s.shortDescriptors +
                              longIndirect * 2u + shortIndirect;
    // "if the page is et, the startup + termination equals 14"
    if (accesses == 0) return overhead - (startup + kTermination) + 14u;

    const unsigned shortToLongPenalty = kBus < 4 ? 4u - kBus : 0u;
    const unsigned longPointerDelay = (kBus < 4 ? (4u - kBus) * 2u : 2u) - 2u;
    const unsigned earlyDelay = s.longPage ? (kBus < 8 ? 8u - kBus : 0u) : 8u;
    // "the walk occurred due to a write to an unmodified page"
    const unsigned unmod = (s.write && s.found && !s.pageModifiedWasSet) ? 1u : 0u;
    const bool u = s.pageUsedWasSet;
    const bool m = s.pageModifiedWasSet;
    const unsigned writePage =
        ((!u && !(!m && unmod == 0)) || (u && !m && unmod == 1)) ? 1u : 0u;
    const unsigned rmcPage = (!u && !m && unmod == 0) ? 1u : 0u;
    const unsigned early = s.earlyTermination ? 1u : 0u;

    return overhead + s.longDescriptors * (2u + 2u * kBus) +
           s.shortDescriptors * (2u + kBus) + s.shortToLong * shortToLongPenalty +
           longIndirect * (5u + 2u * kBus + unmod * 2u) +
           shortIndirect * (5u + kBus + unmod * 2u) +
           s.longPointerUsedWrites * (longPointerDelay + kBus) +
           s.shortPointerUsedWrites * (4u + kBus) +
           rmcPage * (3u + 2u * kBus + unmod * 2u) +
           writePage * (4u + kBus + unmod * 2u) +
           early * (earlyDelay + unmod * 2u) + unmod * 8u;
}

// --- translation (5.2.2) ---

Mc68851::Translation Mc68851::translate(Address logical, unsigned fc, Access access) {
    Translation t;
    t.physical = logical;
    // cpu space goes through untranslated (5.2.2.1)
    if ((fc & 7u) == kCpuSpace && (fc & kFcDma) == 0) return t;
    // a user cycle's level above the task's: aborted (7.2.2, 6.3.1.4)
    const bool userCycle = (fc & (kFcDma | kFcSupervisor)) == 0;
    if (userCycle && levelBits() != 0 && addressLevel(logical) < registerLevel(r_.cal)) {
        t.fault = true;
        return t;
    }
    // disabled: logical to physical directly (6.1.3.1)
    if ((r_.tc & kTcEnable) == 0) return t;
    const bool writes = access != Access::Read;
    const bool locked = access == Access::ReadModifyWrite;
    // a miss, or a write with m clear: search and retry
    for (int pass = 0; pass < 3; ++pass) {
        AtcEntry* e = lookup(logical, fc);
        // an rmc cycle needs an entry with m set: berr alone, no search (6.3.1.7)
        if (locked && (e == nullptr || !e->modified)) {
            t.fault = true;
            return t;
        }
        if (e == nullptr) {
            const Search found = search(logical, fc, writes, true, kAllLevels);
            searchCycles_ += searchClocks(found);
            insert(logical, fc, found);
            continue;
        }
        e->history = true;
        if (e->busError || (writes && e->writeProtect)) {
            t.fault = true;
            return t;
        }
        if (writes && !e->modified && pass < 2) {
            const Search found = search(logical, fc, true, true, kAllLevels);
            searchCycles_ += searchClocks(found);
            insert(logical, fc, found);
            continue;
        }
        const unsigned shift = pageShift();
        const uint32_t pageMask = (1u << shift) - 1u;
        t.physical = (e->physicalPage << shift) | (logical & pageMask);
        t.cacheInhibit = e->cacheInhibit;
        return t;
    }
    t.fault = true;
    return t;
}

bool Mc68851::peek(Address logical, unsigned fc,
                   const std::function<bool(Address, uint32_t&)>& read, Address& physical) {
    physical = logical;
    if ((fc & 7u) == kCpuSpace && (fc & kFcDma) == 0) return true;
    if ((r_.tc & kTcEnable) == 0) return true;
    const unsigned shift = pageShift();
    const uint32_t page = logical >> shift;
    // what the processor would use: a resident entry, untouched
    for (const AtcEntry& e : atc_) {
        if (matches(e, fc, page)) {
            if (e.busError) return false;
            physical = (e.physicalPage << shift) | (logical & ((1u << shift) - 1u));
            return true;
        }
    }
    peekRead_ = &read;
    const Search s = search(logical, fc, false, false, kAllLevels);
    peekRead_ = nullptr;
    if (!s.found || s.invalid || s.busError || s.limit || s.supervisorViolation) return false;
    physical = s.physical;
    return true;
}

// --- the instructions ---

bool Mc68851::load(Address logical, unsigned fc, bool write) {
    if ((r_.tc & kTcEnable) == 0) return false;
    // as if a bus master had run the cycle (appendix a, pload)
    const Search found = search(logical, fc, write, true, kAllLevels);
    searchCycles_ += searchClocks(found);
    insert(logical, fc, found);
    return true;
}

bool Mc68851::test(Address logical, unsigned fc, bool write, unsigned level, Address& last) {
    last = 0;
    if ((r_.tc & kTcEnable) == 0) return false;
    uint16_t sr = 0;
    if (level == 0) {
        // the atc alone (6.1.8)
        if (const AtcEntry* e = lookup(logical, fc)) {
            if (e->busError) sr |= kPsrBusError | kPsrInvalid;
            if (e->writeProtect) sr |= kPsrWriteProtect;
            if (e->modified) sr |= kPsrModified;
            if (e->gate) sr |= kPsrGate;
            if (e->shared) sr |= kPsrShared;
        } else {
            sr = kPsrInvalid;
        }
    } else {
        // u and m are not modified (appendix a, ptest)
        const Search s = search(logical, fc, write, false, level);
        searchCycles_ += searchClocks(s);
        if (s.busError) sr |= kPsrBusError;
        if (s.limit) sr |= kPsrLimit;
        if (s.supervisorViolation) sr |= kPsrSupervisor;
        // a: past ral, or for ptestw past wal too; w: wp or past wal (6.1.8.4-5)
        if (s.readLevelViolation || (write && s.writeLevelViolation)) sr |= kPsrAccessLevel;
        if (s.writeProtect || s.writeLevelViolation) sr |= kPsrWriteProtect;
        if (s.invalid || s.busError || s.limit) sr |= kPsrInvalid;
        if (s.found && s.modified) sr |= kPsrModified;
        if (s.found && s.gate) sr |= kPsrGate;
        if (s.found && s.shared) sr |= kPsrShared;
        sr |= uint16_t(s.levels & kPsrLevels);
        last = s.lastDescriptor;
    }
    r_.psr = sr;
    return true;
}

bool Mc68851::validate(uint32_t source, Address destination) const {
    // mc clear: always the exception (appendix a, pvalid)
    if ((r_.ac & kAcModuleControl) == 0) return false;
    // alc: 0, 1, 2 or 3 upper address bits (6.1.7.2)
    const unsigned bits = (r_.ac & kAcLevelControl) >> 4;
    if (bits == 0) return true;
    return (source >> (32u - bits)) <= (destination >> (32u - bits));
}

bool Mc68851::condition(unsigned cc, bool& result) const {
    // b, l, s, a, w, i, g, c set then clear; the rest undefined (appendix a)
    static constexpr uint16_t kBits[8] = {kPsrBusError, kPsrLimit, kPsrSupervisor,
                                          kPsrAccessLevel, kPsrWriteProtect,
                                          kPsrInvalid, kPsrGate, kPsrShared};
    if ((cc & 0x22u) != 0) return false;
    const bool set = (r_.psr & kBits[(cc >> 2) & 7u]) != 0;
    result = (cc & 1u) ? !set : set;
    return true;
}

}  // namespace happymac
