// ppc60x_memory.hpp - the 603's and 604's two mmus, two caches and data accesses
// references: MPC603e & EC603e RISC Microprocessors User's Manual (MPC603EUM/AD, "603UM"), ch. 3,
// 5 and appendix C; PowerPC 604 RISC Microprocessor User's Manual ("604UM"), ch. 3, 5; PowerPC Microprocessor Family: The Programming Environments (32-bit) ("PEM") ch. 7

#pragma once

#include "happymac/cpu/ppc/ppc60x.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

#include "ppc60x_internal.hpp"

namespace happymac {

using namespace ppc;

namespace {
constexpr unsigned kLineShift = 5, kTagShift = 12;  // a20-a26 the set, pa0-pa19 the tag (603UM C.1.5); the 604e's set takes a19 too
constexpr unsigned kBeatBytes = 8, kBeats = 4;
constexpr uint32_t wimgOf(uint32_t word) { return (word >> 3) & 15u; }
// segment descriptor bits (PEM 7.5.2.1)
constexpr uint32_t kSegmentN = 1u << 28;
// srr1 for an instruction storage exception (PEM table 6-8)
constexpr uint32_t kIsiNoExecute = 1u << 28, kIsiProtection = 1u << 27;
// dsisr (603UM table 4-11)
constexpr uint32_t kDsiProtection = 1u << 27, kDsiDirectStore = 1u << 26, kDsiDirectStoreError = 1u << 31, kDsiBreakpoint = 1u << 22;
// both: no page table entry found (604UM table 4-2)
constexpr uint32_t kNotFound = 1u << 30;
// dabr: translation, stores, loads (PEM table 2-20)
constexpr uint32_t kDabrBt = 4, kDabrDw = 2, kDabrDr = 1;
// srr1 for a tlb miss (603UM table 4-16)
constexpr uint32_t kMissInstruction = 1u << 18, kMissLoad = 1u << 16;
constexpr unsigned kMissWayShift = 17;


// 1, 2, 4 or 8 big-endian bytes
template <class T> T hostOrder(T v) {
    if constexpr (std::endian::native == std::endian::big || sizeof(T) == 1) return v;
    else if constexpr (sizeof(T) == 2) return __builtin_bswap16(v);
    else if constexpr (sizeof(T) == 4) return __builtin_bswap32(v);
    else return __builtin_bswap64(v);
}
template <class T> uint64_t get(const uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return hostOrder(v);
}
template <class T> void put(uint8_t* p, uint64_t v) {
    const T t = hostOrder(T(v));
    std::memcpy(p, &t, sizeof t);
}
inline uint64_t bytesAt(const uint8_t* p, unsigned n) {
    switch (n) {
    case 1: return *p;
    case 2: return get<uint16_t>(p);
    case 4: return get<uint32_t>(p);
    default: return get<uint64_t>(p);
    }
}
inline void putBytes(uint8_t* p, unsigned n, uint64_t v) {
    switch (n) {
    case 1: *p = uint8_t(v); return;
    case 2: put<uint16_t>(p, v); return;
    case 4: put<uint32_t>(p, v); return;
    default: put<uint64_t>(p, v); return;
    }
}
// pp with its key: 0 none, 1 read, 2 read and write (PEM table 7-9)
unsigned allowed(bool key, uint32_t pp) {
    if (pp == 3) return 1;
    if (pp == 2 || !key) return 2;
    return pp == 1 ? 1 : 0;
}
}  // namespace

// --- the caches ---

template <class Model>
void Ppc60x<Model>::Cache::invalidate() {
    for (auto& set : sets)
        for (Line& line : set) line.state = Mei::I;
    oldest.fill(kWays == 4 ? 0xE4 : 0);  // way 0 the oldest, then 1, 2 and 3
}

template <class Model>
uint64_t Ppc60x<Model>::busRead(uint32_t physical, unsigned bytes) {
    reachBoard();
    uint64_t v = 0;
    beginTransfer(Bus::Transfer::SingleRead, physical);
    if (!bus_.read || !bus_.read(physical, bytes, v)) transferError();
    if (bus_.end) bus_.end(Bus::Transfer::SingleRead, physical);
    return v;
}

template <class Model>
void Ppc60x<Model>::busWrite(uint32_t physical, unsigned bytes, uint64_t v) {
    reachBoard();
    beginTransfer(Bus::Transfer::SingleWrite, physical);
    if (!bus_.write || !bus_.write(physical, bytes, v)) transferError();
    if (bus_.end) bus_.end(Bus::Transfer::SingleWrite, physical);
}

// four beats, the double word asked for first (603UM 3.2.2)
template <class Model>
void Ppc60x<Model>::fillLine(Line& line, uint32_t physical, bool fetch) {
    if constexpr (k750) {
        if (fetch ? l2_.servesFetches() : l2_.on()) {
            const uint32_t base = physical & ~kLineMask;
            const BacksideCache::Place p = l2_.find(base);
            if (p.valid) {
                ++(fetch ? notes_.fetchMisses : notes_.dataMisses);
                ++notes_.l2Hits;
                if (inBlock_) leaveBlock();
                std::memcpy(line.data.data(), l2_.data(p), kLineBytes);
                line.tag = physical >> kTagShift;
                line.state = Mei::E;
                l2_.use(p);
                // a processor clock, three of the sram's and another (750UM 6.3.2.4)
                l2Wait_ += 2 + (3 * l2_.halfClocks() + 1) / 2;
                return;
            }
            ++(fetch ? notes_.l2FetchMisses : notes_.l2DataMisses);
            fillFromBoard(line, physical, fetch);
            l2_.write(base, line.data.data(), false, [this](uint32_t at, const uint8_t* bytes) {
                Line out;
                std::memcpy(out.data.data(), bytes, kLineBytes);
                ++notes_.l2Castouts;
                pushLine(out, at);
            });
            return;
        }
    }
    fillFromBoard(line, physical, fetch);
}

// a modified block replaced: to the 750's second level where that is on
template <class Model>
void Ppc60x<Model>::castOut(const Line& line, uint32_t base) {
    if constexpr (k750) {
        ++notes_.castOuts;
        if (l2_.on()) {
            l2_.write(base, line.data.data(), !l2_.writeThrough(), [this](uint32_t at, const uint8_t* bytes) {
                Line out;
                std::memcpy(out.data.data(), bytes, kLineBytes);
                ++notes_.l2Castouts;
                pushLine(out, at);
            });
            if (!l2_.writeThrough()) return;
        }
    }
    pushLine(line, base);
}

// dcbf, dcbst and dcbi past the first level: a modified sector is written, and none is left (750UM 9.1.1)
template <class Model>
void Ppc60x<Model>::flushBeyond([[maybe_unused]] uint32_t base, [[maybe_unused]] bool keep) {
    if constexpr (k750) {
        if (!l2_.on()) return;
        const BacksideCache::Place p = l2_.find(base);
        if (!p.valid) return;
        if (p.modified && keep) {
            Line out;
            std::memcpy(out.data.data(), l2_.data(p), kLineBytes);
            pushLine(out, base);
        }
        l2_.mark(p, false, false);
        ++idleChanges_;
    }
}

template <class Model>
void Ppc60x<Model>::fillFromBoard(Line& line, uint32_t physical, bool fetch) {
    const uint32_t base = physical & ~kLineMask;
    reachBoard();
    ++(fetch ? notes_.fetchMisses : notes_.dataMisses);
    if (!fetch && pace_) expectCode(*nodes_[pace_->node].code);
    const uint8_t* board = bus_.sectorRead ? bus_.sectorRead(base, fetch) : nullptr;
    beginTransfer(Bus::Transfer::BurstRead, physical);
    if (!board && bus_.readBlock) board = bus_.readBlock(base);
    if (!board && bus_.readPage)
        if (const uint8_t* page = bus_.readPage(base & ~kPageOffset)) board = page + (base & kPageOffset);
    if (board) {
        std::memcpy(line.data.data(), board, kLineBytes);
    } else {
        for (unsigned k = 0; k < kBeats; ++k) {
            const unsigned beat = ((physical >> 3) + k) % kBeats;
            uint64_t v = 0;
            if (!bus_.read || !bus_.read(base + beat * kBeatBytes, kBeatBytes, v)) {
                line.state = Mei::I;
                ++idleChanges_;
                transferError();
            }
            putBytes(line.data.data() + beat * kBeatBytes, kBeatBytes, v);
        }
    }
    if (bus_.end) bus_.end(Bus::Transfer::BurstRead, physical);
    line.tag = physical >> kTagShift;
    line.state = Mei::E;
    if (idle_.phase == IdlePhase::Recording && !idle_.pass().proven) idleFilled(base, line.data.data());
}

template <class Model>
void Ppc60x<Model>::pushLine(const Line& line, uint32_t base) {
    reachBoard();
    beginTransfer(Bus::Transfer::BurstWrite, base);
    ++pushes_;
    if (uint8_t* p = bus_.snoopMemory ? bus_.snoopMemory(base, kLineBytes) : nullptr) {
        if (idle_.phase == IdlePhase::Recording && !idle_.pass().proven) idlePushed(base, p);
        std::memcpy(p, line.data.data(), kLineBytes);
    } else {
        ++idleChanges_;
        for (unsigned beat = 0; beat < kBeats; ++beat)
            if (!bus_.write ||
                !bus_.write(base + beat * kBeatBytes, kBeatBytes, bytesAt(line.data.data() + beat * kBeatBytes, kBeatBytes)))
                transferError();
    }
    if (bus_.end) bus_.end(Bus::Transfer::BurstWrite, base);
}

// an inhibited access that hits: the block is pushed if modified, and dropped (603UM 6.5.3)
template <class Model>
void Ppc60x<Model>::leaveCache(uint32_t physical) {
    unsigned way = 0;
    Line* line = dcache_.find(physical, way);
    if (!line) return;
    ++idleChanges_;
    const Mei was = line->state;
    line->state = Mei::I;
    if (was == Mei::M) pushLine(*line, physical & ~kLineMask);
}

template <class Model>
uint64_t Ppc60x<Model>::readData(Where at, unsigned bytes) {
    if (direct_) {
        const uint8_t* p = (at.wimg & kI) ? nullptr : plainBytes(at.physical, bytes);
        return p ? bytesAt(p, bytes) : busRead(at.physical, bytes);
    }
    if ((at.wimg & kI) || !(hid0_ & kDce)) {
        if (hid0_ & kDce) leaveCache(at.physical);
        return busRead(at.physical, bytes);
    }
    unsigned way = 0;
    const unsigned set = setOf(at.physical);
    Line* line = dcache_.find(at.physical, way);
    if (!line) {
        // a locked cache's miss is an inhibited access (603UM 3.2.3.3)
        if (hid0_ & kDlock) return busRead(at.physical, bytes);
        way = dcache_.victim(set);
        line = &dcache_.sets[set][way];
        const Line cast = *line;
        line->state = Mei::I;
        const uint64_t asked = t_.clock;
        fillLine(*line, at.physical, false);
        ++notes_.missed;
        notes_.missClocks += uint32_t(t_.clock - asked);
        // the cast-out waits in its buffer behind the read (603UM 3.9)
        if (cast.state == Mei::M) castOut(cast, cast.tag << kTagShift | set << kLineShift);
    }
    dcache_.use(set, way);
    return bytesAt(line->data.data() + (at.physical & kLineMask), bytes);
}

template <class Model>
void Ppc60x<Model>::writeData(Where at, unsigned bytes, uint64_t v) {
    if (direct_) {
        uint8_t* p = (at.wimg & kI) ? nullptr : plainMemory(at.physical, bytes);
        p ? putBytes(p, bytes, v) : busWrite(at.physical, bytes, v);
        return;
    }
    if ((at.wimg & kI) || !(hid0_ & kDce)) {
        if (hid0_ & kDce) leaveCache(at.physical);
        busWrite(at.physical, bytes, v);
        return;
    }
    unsigned way = 0;
    const unsigned set = setOf(at.physical);
    Line* line = dcache_.find(at.physical, way);
    if (!line) {
        // write-through stores do not allocate, nor does a locked cache (603UM 6.5.2)
        if ((at.wimg & kW) || (hid0_ & kDlock)) {
            busWrite(at.physical, bytes, v);
            return;
        }
        way = dcache_.victim(set);
        line = &dcache_.sets[set][way];
        const Line cast = *line;
        line->state = Mei::I;
        const uint64_t asked = t_.clock;
        fillLine(*line, at.physical, false);
        ++notes_.missed;
        notes_.missClocks += uint32_t(t_.clock - asked);
        if (cast.state == Mei::M) castOut(cast, cast.tag << kTagShift | set << kLineShift);
    }
    dcache_.use(set, way);
    uint8_t* const p = line->data.data() + (at.physical & kLineMask);
    if constexpr (k604) {
        // the first store to a shared block takes it from the others (604UM table 3-4)
        if (line->state == Mei::S && !(at.wimg & kW)) announce(at.physical & ~kLineMask);
    }
    const uint64_t was = bytesAt(p, bytes);
    putBytes(p, bytes, v);
    if (line->state != Mei::M || bytesAt(p, bytes) != was) ++contents_;
    if (at.wimg & kW) {
        if constexpr (k750)
            if (l2_.on())
                if (const BacksideCache::Place held = l2_.find(at.physical & ~kLineMask); held.valid) {
                    uint8_t b[8];
                    putBytes(b, bytes, v);
                    l2_.merge(held, at.physical & kLineMask, b, bytes, false);
                }
        busWrite(at.physical, bytes, v);
    } else {
        line->state = Mei::M;
    }
}

template <class Model>
void Ppc60x<Model>::snoop(uint32_t physical, unsigned bytes, bool write) {
    const uint32_t last = physical + (bytes ? bytes - 1 : 0);
    ++notes_.snoops;
    if (write) ++memoryWrites_;
    for (uint32_t base = physical & ~kLineMask;; base += kLineBytes) {
        if (direct_ && write) codeChanged(base);
        unsigned way = 0;
        [[maybe_unused]] bool pushed = false;  // the first level's copy has gone out, the newest
        if (Line* line = (hid0_ & kDce) ? dcache_.find(base, way) : nullptr) {
            ++notes_.snoopHits;
            if (line->state == Mei::M && bus_.snoopMemory)
                if (uint8_t* p = bus_.snoopMemory(base, kLineBytes)) {
                    std::memcpy(p, line->data.data(), kLineBytes);
                    pushed = true;
                }
            // a read leaves it exclusive, on the 604 shared; a write takes it (603UM 3.6, 604UM table 3-4)
            const Mei now = write ? Mei::I : k604 ? Mei::S : Mei::E;
            if (line->state != now) ++idleChanges_;
            line->state = now;
        }
        if constexpr (k750)
            if (l2_.on())
                if (const BacksideCache::Place p = l2_.find(base); p.valid) {
                    if (uint8_t* m = bus_.snoopMemory ? bus_.snoopMemory(base, kLineBytes) : nullptr) {
                        if (pushed) l2_.merge(p, 0, m, kLineBytes, false);
                        else if (p.modified) std::memcpy(m, l2_.data(p), kLineBytes);
                    }
                    if (write || p.modified) l2_.mark(p, !write, false), ++idleChanges_;
                }
        if (write && reserved_ && base == reservedLine_) reserved_ = false;
        if (base == (last & ~kLineMask)) break;
    }
}

// --- translation (603UM 5.1.6, 5.4) ---

template <class Model>
bool Ppc60x<Model>::matchBat(const std::array<uint32_t, 8>& bats, uint32_t ea, bool user, uint32_t& physical, uint32_t& lower) {
    for (unsigned i = 0; i < 8; i += 2) {
        const uint32_t upper = bats[i];
        if (!(upper & (user ? 1u : 2u))) continue;
        // bl masks bits 4-14 of the address (PEM table 7-11)
        const uint32_t span = ((upper >> 2) & 0x7FFu) << 17 | 0x1FFFFu;
        if ((ea ^ upper) & ~span) continue;
        lower = bats[i + 1];
        physical = (lower & 0xFFFE0000u & ~span) | (ea & span);
        return true;
    }
    return false;
}

template <class Model>
uint32_t Ppc60x<Model>::hashAddress(uint32_t vsid, uint32_t ea, bool secondary) const {
    uint32_t hash = (vsid & kHashMask) ^ ((ea >> kPageShift) & kPageIndexMask);
    if (secondary) hash = ~hash & kHashMask;
    const uint32_t high = ((hash >> kHashLowBits) & (sdr1_ & kHtabMask)) | ((sdr1_ >> kSdr1MaskableShift) & kHtabMask);
    return (sdr1_ & kHtabBase) | high << kSdr1MaskableShift | (hash & 0x3FFu) << kPtegShift;
}

// the registers the search software reads, then its vector (603UM 5.5.2)
template <class Model>
void Ppc60x<Model>::tlbMiss(uint32_t ea, bool fetch, bool isLoad, unsigned way) {
    const uint32_t vsid = sr_[ea >> kSegmentShift] & kSegmentVsid;
    const uint32_t compare = kPteValid | vsid << kPteVsidShift | ((ea >> 22) & 0x3Fu);
    if (fetch) {
        imiss_ = ea;
        icmp_ = compare;
    } else {
        dmiss_ = ea;
        dcmp_ = compare;
    }
    hash1_ = hashAddress(vsid, ea, false);
    hash2_ = hashAddress(vsid, ea, true);
    const uint32_t bits = (cr_ & 0xF0000000u) | (fetch ? kMissInstruction : 0u) | uint32_t(way) << kMissWayShift |
                          (isLoad ? kMissLoad : 0u);
    leave(fetch ? Ppc60xVector::InstructionTlbMiss
                : isLoad ? Ppc60xVector::DataLoadTlbMiss : Ppc60xVector::DataStoreTlbMiss,
          pc_, bits);
}

// tlbld and tlbli: the way srr1 names (603UM 5.5.2.1.4)
template <class Model>
void Ppc60x<Model>::loadTlb(Tlb& tlb, uint32_t ea, uint32_t compare) {
    TlbEntry& e = tlb.sets[tlbSet(ea)][(srr1_ >> kMissWayShift) & 1u];
    e.valid = (compare & kPteValid) != 0;
    e.vsid = (compare >> kPteVsidShift) & kSegmentVsid;
    e.tag = tlbTag(ea);
    e.word1 = rpa_;
    tlbChanged(tlb, tlbSet(ea));
}

// the 604's own table search, through the data cache (604UM 5.4.5); kTlbWays if nothing is found
template <class Model>
unsigned Ppc60x<Model>::searchTable(Tlb& tlb, uint32_t ea, bool store) {
    if (!direct_) reachBoard();
    const uint32_t sr = sr_[ea >> kSegmentShift], vsid = sr & kSegmentVsid;
    const bool key = (sr & ((msr_ & msr60x::kPR) ? kSegmentKu : kSegmentKs)) != 0;
    unsigned reads = 0;
    for (unsigned secondary = 0; secondary < 2; ++secondary) {
        const uint32_t group = hashAddress(vsid, ea, secondary != 0);
        const uint32_t want = kPteValid | vsid << kPteVsidShift | (secondary ? kPteH : 0u) | ((ea >> 22) & 0x3Fu);
        for (uint32_t at = group; at < group + kPtegBytes; at += kPteBytes) {
            ++reads;
            const uint64_t pte = readData({at, kM}, kPteBytes);
            if (uint32_t(pte >> 32) != want) continue;
            uint32_t word1 = uint32_t(pte);
            // r always, c for a store the page allows; each by a byte write (604UM 5.4.1)
            if (!(word1 & kPteR)) {
                word1 |= kPteR;
                writeData({at + 6, kW | kM}, 1, (word1 >> 8) & 0xFFu);
            }
            if (store && !(word1 & kPteC) && allowed(key, word1 & kPtePp) == 2) {
                word1 |= kPteC;
                writeData({at + 7, kW | kM}, 1, word1 & 0xFFu);
            }
            // the entry itself when only c was missing, else an invalid one, else the oldest (604UM 5.4.3.1)
            const unsigned set = tlbSet(ea);
            auto& entries = tlb.sets[set];
            unsigned way = tlb.oldest[set];
            for (unsigned i = 0; i < kTlbWays; ++i)
                if (!entries[i].valid) way = i;
            for (unsigned i = 0; i < kTlbWays; ++i)
                if (entries[i].valid && entries[i].tag == tlbTag(ea) && entries[i].vsid == vsid) way = i;
            entries[way] = TlbEntry{true, vsid, tlbTag(ea), word1};
            tlbChanged(tlb, set);
            settle(t_.clock + reads);
            return way;
        }
    }
    settle(t_.clock + reads);
    return kTlbWays;
}

template <class Model>
uint32_t Ppc60x<Model>::translateFetch(uint32_t ea, uint32_t& wimg) {
    if (!(msr_ & msr60x::kIR)) {
        wimg = kG;  // 0001 (603UM 5.2)
        return ea;
    }
    if (fetchPageValid_ && (ea >> kPageShift) == fetchPage_) {
        if (fetchPaged_) itlb_.oldest[fetchSet_] = uint8_t(fetchWay_ ^ 1u);
        wimg = fetchWimg_;
        return fetchPhysical_ | (ea & kPageOffset);
    }
    if (recallFetchPage()) {
        wimg = fetchWimg_;
        return fetchPhysical_ | (ea & kPageOffset);
    }
    const bool user = (msr_ & msr60x::kPR) != 0;
    uint32_t physical = 0, lower = 0;
    bool paged = false;
    if (matchBat(ibat_, ea, user, physical, lower)) {
        if ((lower & kPtePp) == 0) raise(Ppc60xVector::InstructionStorage, pc_, kIsiProtection);
        if (wimgOf(lower) & kG) raise(Ppc60xVector::InstructionStorage, pc_, kIsiNoExecute);
    } else {
        const uint32_t sr = sr_[ea >> kSegmentShift];
        // no fetch from a direct-store or no-execute segment (603UM 4.5.4)
        if (ioControllerSegment(sr) || (sr & kSegmentN)) raise(Ppc60xVector::InstructionStorage, pc_, kIsiNoExecute);
        const unsigned set = tlbSet(ea);
        unsigned way = 0;
        for (; way < kTlbWays; ++way) {
            const TlbEntry& e = itlb_.sets[set][way];
            if (e.valid && e.tag == tlbTag(ea) && e.vsid == (sr & kSegmentVsid)) break;
        }
        if (way == kTlbWays) {
            if constexpr (!kSearches) {
                tlbMiss(ea, true, false, itlb_.oldest[set]);
                return 0;
            }
            ++notes_.itlbMisses;
            way = searchTable(itlb_, ea, false);
            if (way == kTlbWays) raise(Ppc60xVector::InstructionStorage, pc_, kNotFound);
        }
        lower = itlb_.sets[set][way].word1;
        itlb_.oldest[set] = uint8_t(way ^ 1u);
        if (!allowed((sr & (user ? kSegmentKu : kSegmentKs)) != 0, lower & kPtePp))
            raise(Ppc60xVector::InstructionStorage, pc_, kIsiProtection);
        if (wimgOf(lower) & kG) raise(Ppc60xVector::InstructionStorage, pc_, kIsiNoExecute);
        physical = (lower & kPtePpnMask) | (ea & kPageOffset);
        fetchSet_ = uint8_t(set);
        fetchWay_ = uint8_t(way);
        paged = true;
    }
    wimg = wimgOf(lower);
    fetchPageValid_ = true;
    fetchPaged_ = paged;
    fetchPage_ = ea >> kPageShift;
    fetchPhysical_ = physical & ~kPageOffset;
    fetchWimg_ = wimg;
    fetchPages_[fetchPage_ & (kFetchPages - 1)] =
        Page{fetchPage_, translations_, itlb_.stamps[paged ? fetchSet_ : kNoSet], fetchPhysical_, uint8_t(wimg),
             paged ? fetchSet_ : kNoSet, fetchWay_, true, false, paged};
    return physical;
}

// the page pc is in, if it was fetched from since any translation changed
template <class Model>
bool Ppc60x<Model>::recallFetchPage() {
    const uint32_t page = pc_ >> kPageShift;
    const Page& p = fetchPages_[page & (kFetchPages - 1)];
    if (p.page != page || p.translations != translations_ || p.stamp != itlb_.stamps[p.set]) return false;
    fetchPageValid_ = true;
    fetchPaged_ = p.paged;
    fetchPage_ = page;
    fetchPhysical_ = p.physical;
    fetchWimg_ = p.wimg;
    fetchSet_ = p.set;
    fetchWay_ = p.way;
    if (p.paged) itlb_.oldest[p.set] = uint8_t(p.way ^ 1u);
    return true;
}

template <class Model>
template <bool Quiet>
typename Ppc60x<Model>::Where Ppc60x<Model>::translateData(uint32_t ea, Access access) {
    if (!(msr_ & msr60x::kDR) && (k603e || !ioControllerSegment(sr_[ea >> kSegmentShift]))) {
        if constexpr (kSearches) {
            if (accessesWatched_) checkDataBreakpoint(ea, access);
        }
        return {ea, kM | kG};  // 0011 (603UM 5.2)
    }
    if constexpr (kSearches) {
        if (accessesWatched_) checkDataBreakpoint(ea, access);
    }
    // the emulator's own: a page's outcome, kept while no translation changes
    const Page& p = pages_[(ea >> kPageShift) & (kPages - 1)];
    if (p.page == ea >> kPageShift && p.translations == translations_ && p.stamp == dtlb_.stamps[p.set] && (access == Access::Load ? p.loads : p.stores)) {
        if (p.paged) dtlb_.oldest[p.set] = uint8_t(p.way ^ 1u);
        return {p.physical | (ea & kPageOffset), p.wimg};
    }
    return translateDataSlowly<Quiet>(ea, access);
}

// a data address breakpoint match (PEM 2.3.14)
template <class Model>
void Ppc60x<Model>::checkDataBreakpoint(uint32_t ea, Access access) {
    const bool store = access == Access::Store;
    operand_ = ea;
    if ((ea ^ dabr_) & ~7u) return;
    if (((dabr_ & kDabrBt) != 0) != ((msr_ & msr60x::kDR) != 0)) return;
    if (dabr_ & (store ? kDabrDw : kDabrDr)) dataStorage(ea, kDsiBreakpoint, store);
}

template <class Model>
template <bool Quiet>
typename Ppc60x<Model>::Where Ppc60x<Model>::translateDataSlowly(uint32_t ea, Access access) {
    const bool store = access == Access::Store;
    auto miss = [&](bool isLoad, unsigned way) {
        tlbMiss(ea, false, isLoad, way);
        if constexpr (!Quiet) {
            left_ = false;
            throw Abort{};
        }
        return Where{};
    };
    auto fault = [&](uint32_t bits) {
        if constexpr (!Quiet) dataStorage(ea, bits, store);
        noteDataStorage(ea, bits, store);
        leave(Ppc60xVector::DataStorage, pc_, 0);
        return Where{};
    };
    const bool user = (msr_ & msr60x::kPR) != 0;
    Page& keep = pages_[(ea >> kPageShift) & (kPages - 1)];
    uint32_t physical = 0, lower = 0;
    const uint32_t sr = sr_[ea >> kSegmentShift];
    if ((msr_ & msr60x::kDR) && matchBat(dbat_, ea, user, physical, lower)) {
        const uint32_t pp = lower & kPtePp;
        if (pp == 0 || (store && pp != 2)) return fault(kDsiProtection);
        keep = Page{ea >> kPageShift, translations_, dtlb_.stamps[kNoSet], physical & ~kPageOffset, uint8_t(wimgOf(lower)),
                    kNoSet, 0, true, pp == 2, false};
        return {physical, wimgOf(lower)};
    }
    if (ioControllerSegment(sr)) {
        // the 603e has no such bus: a dsi (603UM 3.4.3, table 4-10)
        if constexpr (k603e) dataStorage(ea, kDsiDirectStoreError, store);
        directStore(ea, 4);
    }
    const unsigned set = tlbSet(ea);
    unsigned way = 0;
    for (; way < kTlbWays; ++way) {
        const TlbEntry& e = dtlb_.sets[set][way];
        if (e.valid && e.tag == tlbTag(ea) && e.vsid == (sr & kSegmentVsid)) break;
    }
    if (way == kTlbWays) {
        if constexpr (!kSearches) return miss(!store, dtlb_.oldest[set]);
        ++notes_.dtlbMisses;
        const uint32_t missed = notes_.missed, clocks = notes_.missClocks;
        way = searchTable(dtlb_, ea, store);
        notes_.missed = missed, notes_.missClocks = clocks;
        if (way == kTlbWays) return fault(kNotFound);
    }
    lower = dtlb_.sets[set][way].word1;
    const unsigned can = allowed((sr & (user ? kSegmentKu : kSegmentKs)) != 0, lower & kPtePp);
    if (can == 0 || (store && can != 2)) return fault(kDsiProtection);
    // a store to an unchanged page: the search sets c, in the entry that matched
    if (store && !(lower & kPteC)) {
        if constexpr (!kSearches) return miss(false, way);
        way = searchTable(dtlb_, ea, true);
        if (way == kTlbWays) return fault(kNotFound);
        lower = dtlb_.sets[set][way].word1;
    }
    dtlb_.oldest[set] = uint8_t(way ^ 1u);
    physical = (lower & kPtePpnMask) | (ea & kPageOffset);
    keep = Page{ea >> kPageShift, translations_, dtlb_.stamps[set], physical & ~kPageOffset, uint8_t(wimgOf(lower)), uint8_t(set),
                uint8_t(way), true, can == 2 && (lower & kPteC), true};
    return {physical, wimgOf(lower)};
}

// a direct-store access: a reply, or TEA (603UM C.2.1.2)
template <class Model>
void Ppc60x<Model>::directStore(uint32_t ea, unsigned bytes) {
    if (!bus_.extendedTransfer) notBuilt("a direct-store access with nothing to answer it");
    touchBoard();
    if (!bus_.extendedTransfer(sr_[ea >> kSegmentShift], ea, bytes)) transferError();
    notBuilt("a direct-store reply");
}

// lwarx, stwcx., eciwx and ecowx to one: a dsi (603UM C.2.1.3)
template <class Model>
void Ppc60x<Model>::refuseDirectStore(uint32_t ea, bool write) {
    uint32_t physical = 0, lower = 0;
    if (!ioControllerSegment(sr_[ea >> kSegmentShift])) return;
    if (k603e && !(msr_ & msr60x::kDR)) return;
    if ((msr_ & msr60x::kDR) && matchBat(dbat_, ea, (msr_ & msr60x::kPR) != 0, physical, lower)) return;
    dataStorage(ea, kDsiDirectStore, write);
}

template <class Model>
bool Ppc60x<Model>::lookUp(uint32_t ea, uint32_t& physical, bool translated) {
    if (!translated && !(msr_ & msr60x::kDR)) {
        physical = ea;
        return true;
    }
    uint32_t lower = 0;
    const bool user = (msr_ & msr60x::kPR) != 0;
    if (matchBat(dbat_, ea, user, physical, lower)) return true;
    const uint32_t sr = sr_[ea >> kSegmentShift];
    if (ioControllerSegment(sr)) return false;
    for (const Tlb* tlb : {&dtlb_, &itlb_})
        for (const TlbEntry& e : tlb->sets[tlbSet(ea)])
            if (e.valid && e.tag == tlbTag(ea) && e.vsid == (sr & kSegmentVsid)) {
                physical = (e.word1 & kPtePpnMask) | (ea & kPageOffset);
                return true;
            }
    // the page table as the search software would read it, in memory and the data cache
    if (!sdr1_ || !bus_.snoopMemory) return false;
    const uint32_t vsid = sr & kSegmentVsid;
    for (unsigned secondary = 0; secondary < 2; ++secondary) {
        const uint32_t group = hashAddress(vsid, ea, secondary != 0);
        const uint32_t want = kPteValid | vsid << kPteVsidShift | (secondary ? kPteH : 0u) | ((ea >> 22) & 0x3Fu);
        for (uint32_t at = group; at < group + kPtegBytes; at += kPteBytes) {
            const uint8_t* p = bus_.snoopMemory(at, kPteBytes);
            if (!p) return false;
            uint8_t b[kPteBytes];
            std::memcpy(b, p, kPteBytes);
            overlayCache(at, kPteBytes, b);
            if (uint32_t(bytesAt(b, 4)) != want) continue;
            physical = (uint32_t(bytesAt(b + 4, 4)) & kPtePpnMask) | (ea & kPageOffset);
            return true;
        }
    }
    return false;
}

template <class Model>
void Ppc60x<Model>::overlayCache(uint32_t physical, unsigned count, uint8_t* bytes) const {
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t a = physical + i;
        bool held = false;
        for (const Line& line : dcache_.sets[setOf(a)])
            if (line.state != Mei::I && line.tag == a >> kTagShift) bytes[i] = line.data[a & kLineMask], held = true;
        if constexpr (k750)
            if (!held && l2_.on())
                if (const BacksideCache::Place p = l2_.find(a & ~kLineMask); p.modified) bytes[i] = const_cast<BacksideCache&>(l2_).data(p)[a & kLineMask];
        (void)held;
    }
}

template <class Model>
void Ppc60x<Model>::memoryWritten(uint32_t physical, unsigned bytes) {
    // an instrument's poke is seen by both caches
    ++idleChanges_;
    if (direct_ && bytes)
        for (uint32_t a = physical & ~kLineMask; a < physical + bytes; a += kLineBytes) codeChanged(a);
    for (uint32_t a = physical; a < physical + bytes; ++a)
        for (Cache* cache : {&icache_, &dcache_}) {
            unsigned way = 0;
            Line* line = cache->find(a, way);
            uint64_t v = 0;
            if (line && bus_.snoopMemory)
                if (const uint8_t* p = bus_.snoopMemory(a, 1)) v = *p, line->data[a & kLineMask] = uint8_t(v);
            if constexpr (k750)
                if (l2_.on() && bus_.snoopMemory)
                    if (const BacksideCache::Place p = l2_.find(a & ~kLineMask); p.valid)
                        if (const uint8_t* m = bus_.snoopMemory(a, 1)) l2_.merge(p, a & kLineMask, m, 1, false);
            if (line && cache == &icache_) lineStamps_[setOf(a)][way] = 0, fetchLine_ = nullptr;
        }
}

// --- instruction fetch ---

template <class Model>
uint32_t Ppc60x<Model>::fetch() {
    if (fetchLine_ && (pc_ & ~kLineMask) == fetchLineAt_)
        return uint32_t(bytesAt(fetchLine_ + ((pc_ & kLineMask) ^ (littleEndian() ? 4u : 0u)), 4));
    uint32_t wimg = 0;
    const uint32_t physical = translateFetch(pc_, wimg) ^ (littleEndian() ? 4u : 0u);
    if (left_) return 0;
    return fetchSlowly(physical, wimg);
}

// the word at pc and its decode, kept with its cache block
template <class Model>
const typename Ppc60x<Model>::Op& Ppc60x<Model>::fetchOp(uint32_t& w) {
    w = fetch();
    if (!fetchLine_) return opFor(w);
    return opAt(*fetchCode_, (pc_ & kLineMask) / 4);
}

template <class Model>
uint32_t Ppc60x<Model>::fetchSlowly(uint32_t physical, uint32_t wimg) {
    fetchLine_ = nullptr;
    if (direct_) {
        const uint8_t* p = plainBytes(physical, 4);
        return uint32_t(p ? bytesAt(p, 4) : busRead(physical, 4));
    }
    const bool off = !(hid0_ & kIce) || (wimg & kI);
    unsigned way = 0;
    const unsigned set = setOf(physical);
    Line* line = off ? nullptr : icache_.find(physical, way);
    if (!line) {
        if (off || (hid0_ & kIlock)) return uint32_t(busRead(physical, 4));
        way = icache_.victim(set);
        line = &icache_.sets[set][way];
        line->state = Mei::I;
        lineStamps_[set][way] = 0;
        if (!codes_.empty()) {
            const uint32_t base = (physical & ~kLineMask) | uint32_t(littleEndian());
            const size_t places = codePlaces(base);
            for (unsigned k = 0; k < kCodeWays; ++k) {
                if (codeTags_[places + k] != base) continue;
                const Code& code = codes_[places + k];
                __builtin_prefetch(&code);
                __builtin_prefetch(&code.nodes);
                __builtin_prefetch(&code.ops[(physical & kLineMask) / 4]);
            }
        }
        fillLine(*line, physical, true);
    }
    icache_.use(set, way);
    holdLine(*line, physical, set, way);
    return uint32_t(bytesAt(line->data.data() + (physical & kLineMask), 4));
}

// --- loads and stores ---

template <class Model>
bool Ppc60x<Model>::loadWord(uint32_t ea, unsigned bytes, uint32_t& v) {
    if (ea & (bytes - 1)) {
        v = load(ea, bytes);
        return true;
    }
    Where at = translateData<true>(ea, Access::Load);
    if (left_) return false;
    if (littleEndian()) at.physical ^= 8 - bytes;
    v = uint32_t(readData(at, bytes));
    return true;
}

template <class Model>
bool Ppc60x<Model>::storeWord(uint32_t ea, unsigned bytes, uint32_t v) {
    if (ea & (bytes - 1)) {
        store(ea, bytes, v);
        return true;
    }
    Where at = translateData<true>(ea, Access::Store);
    if (left_) return false;
    if (littleEndian()) at.physical ^= 8 - bytes;
    writeData(at, bytes, v);
    return true;
}

template <class Model>
uint32_t Ppc60x<Model>::load(uint32_t ea, unsigned bytes) {
    if ((ea & (bytes - 1)) == 0) {
        Where at = translateData(ea, Access::Load);
        if (littleEndian()) at.physical ^= 8 - bytes;
        return uint32_t(readData(at, bytes));
    }
    // in aligned pieces, the lowest address first
    uint32_t v = 0;
    if (littleEndian() && !kMisalignedLittle) alignment(ea);  // 603UM 4.5.6
    for (unsigned left = bytes; left;) {
        const unsigned n = (ea & 1) || left < 2 ? 1 : (ea & 2) || left < 4 ? 2 : 4;
        if (littleEndian()) {
            // the lowest address holds the least significant byte
            v |= load(ea, n) << (8 * (bytes - left));
            ea += n;
            left -= n;
            continue;
        }
        v = (n == 4 ? 0 : v << (8 * n)) | uint32_t(readData(translateData(ea, Access::Load), n));
        ea += n;
        left -= n;
    }
    return v;
}

template <class Model>
void Ppc60x<Model>::store(uint32_t ea, unsigned bytes, uint32_t v) {
    if ((ea & (bytes - 1)) == 0) {
        Where at = translateData(ea, Access::Store);
        if (littleEndian()) at.physical ^= 8 - bytes;
        writeData(at, bytes, v);
        return;
    }
    if (littleEndian() && !kMisalignedLittle) alignment(ea);
    for (unsigned left = bytes; left;) {
        const unsigned n = (ea & 1) || left < 2 ? 1 : (ea & 2) || left < 4 ? 2 : 4;
        if (littleEndian()) {
            store(ea, n, (v >> (8 * (bytes - left))) & ((1u << (8 * n)) - 1));
            ea += n;
            left -= n;
            continue;
        }
        left -= n;
        const uint32_t piece = v >> (8 * left);
        writeData(translateData(ea, Access::Store), n, n == 4 ? piece : piece & ((1u << (8 * n)) - 1));
        ea += n;
    }
}

// fp operands: word-aligned, on the 603 a double not across a page, never direct-store
// (603UM 4.5.6, C.2.1.1, 604UM 4.5.6)
template <class Model>
void Ppc60x<Model>::checkFloatAccess(uint32_t ea, unsigned bytes) {
    if (ea & 3) alignment(ea);
    if (littleEndian() && !kMisalignedLittle && (ea & (bytes - 1))) alignment(ea);
    uint32_t physical = 0, lower = 0;
    if (ioControllerSegment(sr_[ea >> kSegmentShift]) &&
        !((msr_ & msr60x::kDR) && matchBat(dbat_, ea, (msr_ & msr60x::kPR) != 0, physical, lower)))
        alignment(ea);
    if (!kSearches && bytes == 8 && (msr_ & msr60x::kDR) && (ea & kPageOffset) > 0xFF8u) alignment(ea);
}

template <class Model>
uint64_t Ppc60x<Model>::loadDouble(uint32_t ea) {
    checkFloatAccess(ea, 8);
    if ((ea & 7) == 0) return readData(translateData(ea, Access::Load), 8);
    if (littleEndian()) {
        const uint64_t low = load(ea, 4);
        return low | uint64_t(load(ea + 4, 4)) << 32;
    }
    const uint64_t high = load(ea, 4);
    return high << 32 | load(ea + 4, 4);
}

template <class Model>
void Ppc60x<Model>::storeDouble(uint32_t ea, uint64_t v) {
    checkFloatAccess(ea, 8);
    if ((ea & 7) == 0) {
        writeData(translateData(ea, Access::Store), 8, v);
        return;
    }
    store(ea, 4, uint32_t(littleEndian() ? v : v >> 32));
    store(ea + 4, 4, uint32_t(littleEndian() ? v >> 32 : v));
}

template <class Model>
void Ppc60x<Model>::loadString(uint32_t w, uint32_t ea, unsigned count) {
    if (littleEndian()) alignment(ea);
    for (unsigned r = rD(w); count; r = (r + 1) & 31) {
        uint32_t v = 0;
        if (count >= 4) {
            v = load(ea, 4);
            ea += 4;
            count -= 4;
        } else {
            for (unsigned i = 0; i < 4; ++i) {
                v <<= 8;
                if (count) {
                    v |= load(ea++, 1);
                    --count;
                }
            }
        }
        r_[r] = v;
    }
}

template <class Model>
void Ppc60x<Model>::storeString(uint32_t w, uint32_t ea, unsigned count) {
    if (littleEndian()) alignment(ea);
    for (unsigned r = rD(w); count; r = (r + 1) & 31) {
        const uint32_t v = r_[r];
        if (count >= 4) {
            store(ea, 4, v);
            ea += 4;
            count -= 4;
            continue;
        }
        for (unsigned i = 0; count; ++i, --count) store(ea++, 1, (v >> (24 - 8 * i)) & 0xFF);
    }
}

// --- cache control (603UM 3.7, 604UM 3.8) ---

// an address-only transaction
template <class Model>
void Ppc60x<Model>::announce(uint32_t physical) {
    if (direct_) return;
    reachBoard();
    beginTransfer(Bus::Transfer::AddressOnly, physical);
    if (bus_.end) bus_.end(Bus::Transfer::AddressOnly, physical);
}

// the 604's dcbt and dcbtst: a load that raises nothing and searches no table (604UM 3.8.3)
template <class Model>
void Ppc60x<Model>::touchBlock(uint32_t ea) {
    if ((hid0_ & (kDce | kDlock)) != kDce) return;
    const uint32_t sr = sr_[ea >> kSegmentShift];
    const bool user = (msr_ & msr60x::kPR) != 0;
    uint32_t physical = ea, lower = 0;
    if (!(msr_ & msr60x::kDR)) {
        if (ioControllerSegment(sr)) return;
        lower = (kM | kG) << 3;
    } else if (matchBat(dbat_, ea, user, physical, lower)) {
        if (!(lower & kPtePp)) return;
    } else {
        if (ioControllerSegment(sr)) return;
        const unsigned set = tlbSet(ea);
        unsigned way = 0;
        for (; way < kTlbWays; ++way) {
            const TlbEntry& e = dtlb_.sets[set][way];
            if (e.valid && e.tag == tlbTag(ea) && e.vsid == (sr & kSegmentVsid)) break;
        }
        if (way == kTlbWays) return;
        lower = dtlb_.sets[set][way].word1;
        if (!allowed((sr & (user ? kSegmentKu : kSegmentKs)) != 0, lower & kPtePp)) return;
        dtlb_.oldest[set] = uint8_t(way ^ 1u);
        physical = (lower & kPtePpnMask) | (ea & kPageOffset);
    }
    if (!(wimgOf(lower) & kI)) readData({physical & ~kLineMask, wimgOf(lower)}, 4);
}

template <class Model>
void Ppc60x<Model>::cacheControl(uint32_t w, uint32_t ea) {
    const unsigned xo = xo10(w);
    if (xo != 278 && xo != 246 && xo != 54) ++idleChanges_;
    if (direct_ && (xo == 278 || xo == 246)) return;
    if (xo == 278 || xo == 246) {  // dcbt, dcbtst: hints; the 603's touch buffer is not modelled
        if (k604 || (k750 && !(hid0_ & kHid0NoTouch))) touchBlock(ea);
        return;
    }
    if (!k604 && xo == 982) {  // icbi: on the 603 both blocks the address indexes, untranslated
        if (direct_) {  // the page's own blocks, or all where the page is not known
            uint32_t physical = 0;
            return lookUp(ea, physical) ? codeChanged(physical) : allCodeChanged();
        }
        for (Line& line : icache_.sets[setOf(ea)]) line.state = Mei::I;
        lineStamps_[setOf(ea)].fill(0);
        fetchLine_ = nullptr;
        return;
    }
    if (xo == 470) supervisor();  // dcbi
    if (ioControllerSegment(sr_[ea >> kSegmentShift]) && !(k603e && !(msr_ & msr60x::kDR))) {
        uint32_t physical = 0, lower = 0;
        if (!(msr_ & msr60x::kDR) || !matchBat(dbat_, ea, (msr_ & msr60x::kPR) != 0, physical, lower)) return;
    }
    if (k604 && xo == 1014) {
        // refused before the page is marked changed (604UM 5.4.4, 4.5.6)
        const Where to = translateData(ea, Access::Load);
        if ((to.wimg & (kW | kI)) || (hid0_ & (kDce | kDlock)) != kDce) alignment(ea);
    }
    const Where at = translateData(ea, xo == 470 || xo == 1014 ? Access::Store : Access::Load);
    const uint32_t base = at.physical & ~kLineMask;
    if (direct_) {  // nothing is held: only dcbz and icbi do anything
        if (xo == 982) codeChanged(base);
        if (xo == 1014)
            for (unsigned beat = 0; beat < kBeats; ++beat) writeData({base + beat * kBeatBytes, at.wimg}, kBeatBytes, 0);
        return;
    }
    unsigned way = 0;
    Line* line = dcache_.find(at.physical, way);
    if constexpr (k604) {
        // each is broadcast, unless a modified block is written or the block is already its own (604UM table 3-5)
        const bool modified = line && line->state == Mei::M;
        const bool owned = line && line->state != Mei::S;
        if (xo == 1014 ? !owned : xo == 470 || xo == 982 || !modified) announce(base);
        if (xo == 982) {  // the block itself, translated
            if (Line* code = icache_.find(at.physical, way)) {
                code->state = Mei::I;
                lineStamps_[setOf(at.physical)][way] = 0;
            }
            fetchLine_ = nullptr;
            return;
        }
    }
    // these too are broadcast when the 603ev is told to (603UM 3.2.3.4)
    if ((k603ev || k750) && (hid0_ & kHid0Abe) && xo != 1014) announce(base);
    switch (xo) {
    case 54:  // dcbst
        if (line && line->state == Mei::M) {
            pushLine(*line, base);
            line->state = Mei::E;
            ++idleChanges_;
            flushBeyond(base, false);  // what it held is older
            return;
        }
        flushBeyond(base, true);
        return;
    case 86:  // dcbf
        if (line) {
            const Mei was = line->state;
            line->state = Mei::I;
            if (was == Mei::M) {
                if constexpr (k750)
                    if (l2_.on() && l2_.testing()) {  // into the second level alone (750UM table 2-18)
                        l2_.write(base, line->data.data(), false, [](uint32_t, const uint8_t*) {});
                        return;
                    }
                pushLine(*line, base);
                flushBeyond(base, false);
                return;
            }
        }
        flushBeyond(base, true);
        return;
    case 470:  // dcbi
        if (line) line->state = Mei::I;
        flushBeyond(base, false);
        return;
    default:  // dcbz
        if ((at.wimg & (kW | kI)) || (k750 && !(hid0_ & kDce))) alignment(ea);
        if (!line) {
            const unsigned set = setOf(base);
            way = dcache_.victim(set);
            line = &dcache_.sets[set][way];
            const Line cast = *line;
            line->state = Mei::I;
            if (cast.state == Mei::M) castOut(cast, cast.tag << kTagShift | set << kLineShift);
            line->tag = base >> kTagShift;
        }
        line->data.fill(0);
        line->state = Mei::M;
        dcache_.use(setOf(base), way);
        // the kill a global block broadcasts (603UM 3.2.3.4)
        if (!k604 && (at.wimg & kM)) announce(base);
        return;
    }
}

}  // namespace happymac
