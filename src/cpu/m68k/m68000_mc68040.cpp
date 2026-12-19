// m68000_mc68040.cpp - the mc68040's memory path, caches, own instructions
// references: M68040 User's Manual sec. 3, 4, 8 ("UM"); M68000PRM ("PRM") MC68040 pages

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"
#include "happymac/machines/machine.hpp"

#include "m68000_internal.hpp"

namespace happymac {

using namespace m68k;

namespace {

using CacheMode = Mc68040Mmu::CacheMode;

// bytes per format specifier (PRM); 111 out is packed dynamic k
constexpr unsigned kFormatBytesLc040[8] = {4, 4, 12, 12, 2, 8, 1, 12};

// placeholder; the 68040's times come from finish
constexpr unsigned kUntimedCycles = 1;

constexpr Address kLineBytes = 16;
constexpr Address kLineMask = ~Address(kLineBytes - 1u);

bool cachable(CacheMode cm) {
    // cachable: write-through or copyback (UM 4.3.1)
    return cm == CacheMode::WriteThrough || cm == CacheMode::Copyback;
}

// byte i of a right-justified value, 0 first in memory
uint8_t byteOfValue(uint32_t value, unsigned bytes, unsigned i) {
    return static_cast<uint8_t>(value >> (8u * (bytes - 1u - i)));
}

// byte i of a big-endian long, 0 most significant
uint8_t byteOfLong(uint32_t word, unsigned i) {
    return static_cast<uint8_t>(word >> (8u * (3u - i)));
}

uint32_t withByte(uint32_t word, unsigned i, uint8_t b) {
    const unsigned shift = 8u * (3u - i);
    return (word & ~(0xFFu << shift)) | (uint32_t(b) << shift);
}

// alternate function codes are physical (UM 3.2.5)
bool alternateSpace(unsigned fc) {
    fc &= 7u;
    return fc == 0u || fc == 3u || fc == 4u || fc == 7u;
}

// MOVES to program space becomes data (UM 3.2.5)
unsigned dataSpaceOf(unsigned fc) {
    return (fc & 3u) == 2u ? ((fc & 4u) | 1u) : fc;
}

// SIZ1-SIZ0: 00 long, 01 byte, 10 word, 11 line (UM 7.1)
unsigned sizeCode(unsigned bytes) {
    switch (bytes) {
        case 1: return 1u;
        case 2: return 2u;
        case 16: return 3u;
        default: return 0u;
    }
}

}  // namespace

// --- data cache ---

M68000::Cache040::Line* M68000::findLine(Cache040& cache, Address physical) {
    // set from bits 9-4; tag bits 31-10 (UM 4.1)
    const unsigned set = (physical >> 4) & (Cache040::kSets - 1u);
    const uint32_t tag = physical >> 10;
    // a line is in one way at most, so the set's last hit answers exactly
    auto& ways = cache.sets[set];
    Cache040::Line& last = ways[cache.hint[set]];
    if (last.valid && last.tag == tag) return &last;
    for (unsigned w = 0; w < Cache040::kWays; ++w) {
        Cache040::Line& l = ways[w];
        if (l.valid && l.tag == tag) {
            cache.hint[set] = uint8_t(w);
            return &l;
        }
    }
    return nullptr;
}

M68000::Cache040::Line& M68000::victimLine(Cache040& cache, Address physical) {
    // first invalid line, else the counter's (UM 4.1)
    const unsigned set = (physical >> 4) & (Cache040::kSets - 1u);
    for (Cache040::Line& l : cache.sets[set])
        if (!l.valid) return l;
    Cache040::Line& l = cache.sets[set][cache.counter & 3u];
    cache.counter = (cache.counter + 1u) & 3u;
    ++counterVictims040_;
    return l;
}

bool M68000::pushLine(Cache040::Line& line, unsigned set) {
    // one dirty long pushed alone; two or more, the line (4.6.2)
    if (!line.valid || !line.isDirty()) return true;
    const Address base = (Address(line.tag) << 10) | (Address(set) << 4);
    unsigned dirtyCount = 0;
    for (bool d : line.dirty) dirtyCount += d ? 1u : 0u;
    ++pushes040_;
    for (unsigned i = 0; i < 4; ++i) {
        if (dirtyCount == 1u && !line.dirty[i]) continue;
        if (isFault(machine_.write(base + 4u * i, 4, line.data[i]))) {
            // a bus error on a push is taken at once
            fault040_ = {};
            noteBusError(base, false, false, 16, fc::kSupervisorData);
            return false;
        }
    }
    line.dirty.fill(false);
    return true;
}

bool M68000::readLine040(Address physical, std::array<uint32_t, 4>& data,
                         unsigned& failedAt, bool& inhibited) {
    // the requested word first, wrapping; TCI on the first only (4.6.1)
    const Address base = physical & kLineMask;
    const unsigned first = (physical >> 2) & 3u;
    failedAt = 4;
    inhibited = machine_.cacheInhibitIn(base);
    for (unsigned n = 0; n < 4; ++n) {
        const unsigned i = (first + n) & 3u;
        Termination how{};
        data[i] = static_cast<uint32_t>(machine_.read(base + 4u * i, 4, &how));
        if (isFault(how)) { failedAt = i; return false; }
    }
    return true;
}

void M68000::evictForInhibited(Address physical, unsigned bytes) {
    // a resident line is pushed if dirty, else invalidated (4.3.2)
    Address a = physical & kLineMask;
    const Address last = (physical + bytes - 1u) & kLineMask;
    for (;;) {
        if (Cache040::Line* l = findLine(dcache40_, a)) {
            pushLine(*l, (a >> 4) & (Cache040::kSets - 1u));
            l->valid = false;
            l->dirty.fill(false);
        }
        if (a == last) break;
        a += kLineBytes;
    }
}

bool M68000::dataRead040(Address physical, unsigned bytes, CacheMode cm,
                         bool allocate, uint32_t& value) {
    // disabled caches are bypassed, untouched (UM 4.2)
    const bool enabled = (effectiveCacr() & kCacr040DataEnable) != 0u;
    if (!enabled || !cachable(cm)) {
        if (enabled) evictForInhibited(physical, bytes);
        ++dataReadMisses_;
        Termination how{};
        value = static_cast<uint32_t>(machine_.read(physical, bytes, &how));
        return !isFault(how);
    }

    // an operand across two lines: two accesses
    value = 0;
    Address a = physical;
    unsigned left = bytes;
    while (left != 0) {
        const unsigned inLine =
            std::min<unsigned>(left, kLineBytes - (a & (kLineBytes - 1u)));
        // the counter counts half-lines read
        const unsigned halves = ((a & 8u) + inLine > 8u) ? 2u : 1u;
        dcache40_.counter = (dcache40_.counter + halves) & 3u;

        Cache040::Line* l = findLine(dcache40_, a);
        std::array<uint32_t, 4> data{};
        if (l != nullptr && (a & 3u) + inLine <= 4u) {
            // a hit inside one long: its bytes at once
            const uint32_t field = l->data[(a >> 2) & 3u] >> (8u * (4u - (a & 3u) - inLine));
            value = inLine == 4u ? field
                                 : (value << (8u * inLine)) | (field & ((1u << (8u * inLine)) - 1u));
            a += inLine;
            left -= inLine;
            continue;
        }
        if (l != nullptr) {
            data = l->data;
        } else if (!allocate) {
            ++dataReadMisses_;
            // no allocation; hits as normal (UM 4.3.3)
            Termination how{};
            const uint32_t v =
                static_cast<uint32_t>(machine_.read(a, inLine, &how));
            if (isFault(how)) return false;
            for (unsigned i = 0; i < inLine; ++i)
                value = (value << 8) | byteOfValue(v, inLine, i);
            a += inLine;
            left -= inLine;
            continue;
        } else {
            ++dataReadMisses_;
            unsigned failedAt = 4;
            bool inhibited = false;
            const bool ok = readLine040(a, data, failedAt, inhibited);
            // a later burst word's error only if the operand needs it (8.2.1)
            if (!ok) {
                // words before the failure in burst order are good
                const unsigned first = (a >> 2) & 3u;
                const unsigned span = (((a + inLine - 1u) >> 2) - (a >> 2)) + 1u;
                const unsigned position = (failedAt - first) & 3u;
                if (position < span) return false;
            } else if (!inhibited) {
                // the dirty victim is pushed after the fill (4.6.2)
                Cache040::Line& victim = victimLine(dcache40_, a);
                Cache040::Line pushed = victim;
                victim.tag = a >> 10;
                victim.valid = true;
                victim.data = data;
                victim.dirty.fill(false);
                if (pushed.valid && pushed.isDirty() &&
                    !pushLine(pushed, (a >> 4) & (Cache040::kSets - 1u)))
                    return false;
            }
        }
        for (unsigned i = 0; i < inLine; ++i) {
            const Address b = a + i;
            value = (value << 8) | byteOfLong(data[(b >> 2) & 3u], b & 3u);
        }
        a += inLine;
        left -= inLine;
    }
    return true;
}

bool M68000::dataWrite040(Address physical, unsigned bytes, uint32_t value,
                          CacheMode cm, bool allocate) {
    const bool enabled = (effectiveCacr() & kCacr040DataEnable) != 0u;
    if (!enabled || !cachable(cm)) {
        if (enabled) evictForInhibited(physical, bytes);
        return !isFault(machine_.write(physical, bytes, value));
    }

    Address a = physical;
    unsigned done = 0;
    while (done < bytes) {
        const unsigned inLine = std::min<unsigned>(
            bytes - done, kLineBytes - (a & (kLineBytes - 1u)));
        // the whole operand when it does not split, else its bytes in order
        uint32_t part = 0;
        if (inLine == bytes && bytes <= 4u)
            part = bytes == 4u ? value : value & ((1u << (8u * bytes)) - 1u);
        else
            for (unsigned i = 0; i < inLine; ++i)
                part = (part << 8) | byteOfValue(value, bytes, done + i);

        Cache040::Line* l = findLine(dcache40_, a);
        auto update = [&](Cache040::Line& line, bool dirty) {
            if ((a & 3u) + inLine <= 4u) {
                // inside one long: its bytes at once
                const unsigned w = (a >> 2) & 3u;
                const unsigned shift = 8u * (4u - (a & 3u) - inLine);
                const uint32_t mask = (inLine == 4u ? ~0u : ((1u << (8u * inLine)) - 1u)) << shift;
                line.data[w] = (line.data[w] & ~mask) | ((part << shift) & mask);
                if (dirty) line.dirty[w] = true;
                return;
            }
            for (unsigned i = 0; i < inLine; ++i) {
                const Address b = a + i;
                const unsigned w = (b >> 2) & 3u;
                line.data[w] = withByte(line.data[w], b & 3u,
                                        byteOfValue(part, inLine, i));
                if (dirty) line.dirty[w] = true;
            }
        };

        if (cm == CacheMode::WriteThrough) {
            // write-through: no allocate; the counter counts writes (4.3.1.1)
            dcache40_.counter = (dcache40_.counter + 1u) & 3u;
            if (l != nullptr) update(*l, false);
            if (isFault(machine_.write(a, inLine, part))) return false;
        } else {
            // copyback: a hit sets D bits; a miss fills the line (4.3.1.2)
            dcache40_.counter = (dcache40_.counter + 1u) & 3u;
            if (l == nullptr && allocate) {
                std::array<uint32_t, 4> data{};
                unsigned failedAt = 4;
                bool inhibited = false;
                if (!readLine040(a, data, failedAt, inhibited)) return false;
                if (!inhibited) {
                    Cache040::Line& victim = victimLine(dcache40_, a);
                    Cache040::Line pushed = victim;
                    victim.tag = a >> 10;
                    victim.valid = true;
                    victim.data = data;
                    victim.dirty.fill(false);
                    if (pushed.valid && pushed.isDirty() &&
                        !pushLine(pushed, (a >> 4) & (Cache040::kSets - 1u)))
                        return false;
                    l = &victim;
                }
                // an inhibited fill: the write goes through (4.6.1)
            }
            if (l != nullptr) {
                update(*l, true);
            } else if (isFault(machine_.write(a, inLine, part))) {
                return false;
            }
        }
        a += inLine;
        done += inLine;
    }
    return true;
}

void M68000::snoopWrite040(Address physical, unsigned bytes, uint32_t value,
                           bool invalidate) {
    // snooped writes: invalidate, or sink into a dirty line (tables 4-3, 4-4)
    Address a = physical & kLineMask;
    const Address last = (physical + bytes - 1u) & kLineMask;
    for (;;) {
        if (Cache040::Line* l = findLine(icache40_, a)) {
            l->valid = false;
            ++icacheGeneration040_;
        }
        if (Cache040::Line* l = findLine(dcache40_, a)) {
            if (invalidate || !l->isDirty()) {
                l->valid = false;
                l->dirty.fill(false);
            } else {
                for (Address b = std::max(a, physical);
                     b < std::min(a + kLineBytes, physical + bytes); ++b) {
                    const unsigned w = (b >> 2) & 3u;
                    l->data[w] = withByte(l->data[w], b & 3u,
                                          byteOfValue(value, bytes,
                                                      b - physical));
                    l->dirty[w] = true;
                }
            }
        }
        if (a == last) break;
        a += kLineBytes;
    }
    halfLine040_.valid = false;
}

// --- memory path ---

uint32_t M68000::read040(Address a, unsigned bytes, unsigned functionCode,
                         bool locked) {
    functionCode &= 7u;
    // a faulted instruction makes no more accesses
    if (s_.busError) return 0;
    if (alternateSpace(functionCode)) {
        Termination how{};
        const uint32_t v =
            static_cast<uint32_t>(machine_.read(a, bytes, &how));
        if (isFault(how)) {
            fault040_ = {};
            fault040_.transferType = 2;
            fault040_.sizeCode = sizeCode(bytes);
            noteBusError(a, true, false, bytes, functionCode);
        }
        return v;
    }
    const unsigned fc = dataSpaceOf(functionCode);
    const bool supervisorAccess = (fc & 4u) != 0u;
    const auto access = locked ? Mc68040Mmu::Access::ReadModifyWrite
                               : Mc68040Mmu::Access::Read;

    // split at 4 KB pages; FA is the first byte (UM 8.4.6.4)
    uint32_t v = 0;
    Address part = a;
    unsigned left = bytes;
    bool second = false;
    while (left != 0) {
        const unsigned inPage =
            std::min<unsigned>(left, 0x1000u - (part & 0xFFFu));
        const Mc68040Mmu::Translation t = mmu040_->translate(
            part, supervisorAccess, access, Mc68040Mmu::Unit::Data);
        if (t.fault) {
            fault040_ = {};
            fault040_.atc = true;
            fault040_.locked = locked;
            fault040_.misaligned = second;
            fault040_.sizeCode = sizeCode(bytes);
            noteBusError(a, true, false, bytes, fc);
            return 0;
        }
        uint32_t chunk = 0;
        if (!dataRead040(t.physical, inPage, t.cacheMode,
                         !exceptionProcessing040_ && !locked, chunk)) {
            fault040_ = {};
            fault040_.locked = locked;
            fault040_.sizeCode = sizeCode(bytes);
            noteBusError(a, true, false, bytes, fc);
            return 0;
        }
        v = (inPage == 4u) ? chunk : ((v << (8u * inPage)) | chunk);
        part += inPage;
        left -= inPage;
        second = true;
    }
    return v;
}

void M68000::postWriteFault040(Address a, unsigned bytes, uint32_t value,
                               unsigned fc, bool locked, bool atc) {
    if (exceptionProcessing040_) {
        // a fault while stacking: the double fault (UM 8.2.1)
        s_.halted = true;
        return;
    }
    if (movem040_) {
        // a MOVEM's write is not posted; MOVEM restarts
        fault040_ = {};
        fault040_.atc = atc;
        fault040_.locked = locked;
        fault040_.sizeCode = sizeCode(bytes);
        noteBusError(a, false, false, bytes, fc, value);
        return;
    }
    writeFaultPending040_ = true;
    writeFaultAtc040_ = atc;
    faultedWrite040_ = {true, a, value, bytes, fc, 0};
    fault040_ = {};
    fault040_.atc = atc;
    fault040_.locked = locked;
    fault040_.sizeCode = sizeCode(bytes);
}

void M68000::write040(Address a, unsigned bytes, uint32_t value,
                      unsigned functionCode, bool locked) {
    functionCode &= 7u;
    // an aborted instruction writes nothing more
    if (s_.busError) return;
    // later writes wait behind a faulted one, in WB3 (8.4.6.5)
    if (writeFaultPending040_) {
        if (!laterWrite040_.valid)
            laterWrite040_ = {true, a, value, bytes, dataSpaceOf(functionCode), 0};
        return;
    }
    auto postFault = [&](bool atc, unsigned fc) {
        postWriteFault040(a, bytes, value, fc, locked, atc);
    };

    if (alternateSpace(functionCode)) {
        if (isFault(machine_.write(a, bytes, value))) postFault(false, functionCode);
        return;
    }
    const unsigned fc = dataSpaceOf(functionCode);
    const bool supervisorAccess = (fc & 4u) != 0u;
    const auto access = locked ? Mc68040Mmu::Access::ReadModifyWrite
                               : Mc68040Mmu::Access::Write;

    Address part = a;
    unsigned done = 0;
    while (done < bytes) {
        const unsigned inPage =
            std::min<unsigned>(bytes - done, 0x1000u - (part & 0xFFFu));
        const Mc68040Mmu::Translation t = mmu040_->translate(
            part, supervisorAccess, access, Mc68040Mmu::Unit::Data);
        if (t.fault) {
            postFault(true, fc);
            fault040_.misaligned = done != 0;
            return;
        }
        // the whole operand when it does not split, else its bytes in order
        uint32_t chunk = 0;
        if (inPage == bytes && bytes <= 4u)
            chunk = bytes == 4u ? value : value & ((1u << (8u * bytes)) - 1u);
        else
            for (unsigned i = 0; i < inPage; ++i)
                chunk = (chunk << 8) | byteOfValue(value, bytes, done + i);
        if (!dataWrite040(t.physical, inPage, chunk, t.cacheMode,
                          !exceptionProcessing040_ && !locked)) {
            postFault(false, fc);
            return;
        }
        part += inPage;
        done += inPage;
    }
}

uint16_t M68000::fetch040(Address a) {
    fetchFault040_ = false;
    const bool supervisorFetch = supervisor();
    const Address half = a & ~Address(7);
    const unsigned word = (a >> 1) & 3u;
    if (halfLine040_.valid && halfLine040_.logical == half &&
        halfLine040_.supervisor == supervisorFetch)
        return halfLine040_.words[word];

    // a line found before: translate's memo hit and findLine's, done again
    FetchLine040& remembered = fetchLines040_[(a >> 4) & (kFetchLines040 - 1u)];
    const uint32_t cacr = effectiveCacr();
    if (remembered.valid && remembered.logicalLine == (a & kLineMask) &&
        remembered.supervisor == supervisorFetch && remembered.cacr == cacr &&
        remembered.icacheGeneration == icacheGeneration040_ &&
        remembered.mmu == mmu040_->instructionStamp()) {
        if (remembered.throughAtc) mmu040_->stepInstructionAtc();
        icache40_.counter = (icache40_.counter + 1u) & 3u;
        icache40_.hint[remembered.set] = remembered.way;
        ++icacheHits_;
        const uint32_t* words = icache40_.sets[remembered.set][remembered.way].data.data();
        const unsigned halfIndex = (a >> 3) & 1u;
        halfLine040_.valid = true;
        halfLine040_.logical = half;
        halfLine040_.supervisor = supervisorFetch;
        const uint32_t hi = words[halfIndex * 2u];
        const uint32_t lo = words[halfIndex * 2u + 1u];
        halfLine040_.words = {static_cast<uint16_t>(hi >> 16), static_cast<uint16_t>(hi),
                              static_cast<uint16_t>(lo >> 16), static_cast<uint16_t>(lo)};
        return halfLine040_.words[word];
    }

    const Mc68040Mmu::Translation t = mmu040_->translate(
        half, supervisorFetch, Mc68040Mmu::Access::Read,
        Mc68040Mmu::Unit::Instruction);
    if (t.fault) {
        fetchFault040_ = true;
        fetchFaultAtc040_ = true;
        fetchFaultAddress040_ = a;
        return 0;
    }

    std::array<uint32_t, 4> data{};
    // the words come from the line itself on a hit
    const uint32_t* words = data.data();
    const bool enabled = (cacr & kCacr040InstructionEnable) != 0u;
    const unsigned halfIndex = (t.physical >> 3) & 1u;
    bool have = false;
    if (enabled && cachable(t.cacheMode)) {
        // a hit: the half-line by bit 3; the counter counts (4.7.1)
        icache40_.counter = (icache40_.counter + 1u) & 3u;
        if (Cache040::Line* l = findLine(icache40_, t.physical)) {
            ++icacheHits_;
            words = l->data.data();
            have = true;
            // remembered while the memo would answer this page again
            bool throughAtc = false;
            if (mmu040_->instructionMemo(a, supervisorFetch, throughAtc)) {
                const unsigned set = (t.physical >> 4) & (Cache040::kSets - 1u);
                remembered.valid = true;
                remembered.supervisor = supervisorFetch;
                remembered.throughAtc = throughAtc;
                remembered.set = uint8_t(set);
                remembered.way = uint8_t(l - icache40_.sets[set].data());
                remembered.logicalLine = a & kLineMask;
                remembered.cacr = cacr;
                remembered.icacheGeneration = icacheGeneration040_;
                remembered.mmu = mmu040_->instructionStamp();
            }
        } else {
            ++icacheMisses_;
            ++instructionFetchCycles_;
            unsigned failedAt = 4;
            bool inhibited = false;
            if (!readLine040(t.physical, data, failedAt, inhibited)) {
                // a failed fill: usable only if its two words came first
                const unsigned first = (t.physical >> 2) & 3u;
                const bool halfArrived =
                    (first == halfIndex * 2u && failedAt != first &&
                     failedAt != first + 1u);
                if (!halfArrived) {
                    fetchFault040_ = true;
                    fetchFaultAtc040_ = false;
                    fetchFaultAddress040_ = a;
                    return 0;
                }
            } else if (!inhibited) {
                Cache040::Line& victim = victimLine(icache40_, t.physical);
                ++icacheGeneration040_;
                victim.tag = t.physical >> 10;
                victim.valid = true;
                victim.data = data;
            }
            have = true;
        }
    }
    if (!have) {
        // uncached: two long words per half-line
        ++instructionFetchCycles_;
        const Address base = t.physical & ~Address(7);
        for (unsigned i = 0; i < 2; ++i) {
            Termination how{};
            data[halfIndex * 2u + i] = static_cast<uint32_t>(
                machine_.read(base + 4u * i, 4, &how));
            if (isFault(how)) {
                fetchFault040_ = true;
                fetchFaultAtc040_ = false;
                fetchFaultAddress040_ = a;
                return 0;
            }
        }
    }
    halfLine040_.valid = true;
    halfLine040_.logical = half;
    halfLine040_.supervisor = supervisorFetch;
    const uint32_t hi = words[halfIndex * 2u];
    const uint32_t lo = words[halfIndex * 2u + 1u];
    halfLine040_.words = {static_cast<uint16_t>(hi >> 16),
                          static_cast<uint16_t>(hi),
                          static_cast<uint16_t>(lo >> 16),
                          static_cast<uint16_t>(lo)};
    return halfLine040_.words[word];
}

// --- instructions ---

unsigned M68000::executeLineF040(uint16_t opcode) {
    // CPUSH, FMUL and the like are not F-line (UM 9.6.1)
    if ((opcode & 0xFF00u) == 0xF400u) return executeCacheInstruction040(opcode);
    if ((opcode & 0xFF00u) == 0xF500u) return executeMmu040(opcode);
    if ((opcode & 0xFFC0u) == 0xF600u) return executeMove16(opcode);
    const unsigned cpid = (opcode >> 9) & 7u;
    if (cpid == 1u && fpu_ != nullptr) return executeFpu040(opcode);
    // no fpu: the 68LC040
    if (cpid == 1u) return unimplementedFloatingPointLc040(opcode);
    return raiseException(vec::kLineF, true);
}

unsigned M68000::unimplementedFloatingPointLc040(uint16_t opcode) {
    // 68LC040: floating-point instructions take format $4, vector 11 (UM A.5)
    // ea calculated, (An)+ and -(An) not stepped
    const unsigned type = (opcode >> 6) & 7u;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const EaMode eaMode = decodeEaMode(mode, reg);
    auto notFloatingPoint = [&] { return raiseException(vec::kLineF, true); };
    auto alterable = [&] {
        return eaMode != EaMode::PcDisplacement && eaMode != EaMode::PcIndexed &&
               eaMode != EaMode::Immediate && eaMode != EaMode::Invalid;
    };
    // the operand's address, without side effects
    auto operandAddress = [&](unsigned bytes, Address& ea) -> bool {
        ea = 0;
        switch (eaMode) {
            case EaMode::DataRegister:
            case EaMode::AddressRegister:
                return true;
            case EaMode::Indirect:
            case EaMode::PostIncrement:
                ea = s_.a[reg];
                return true;
            case EaMode::PreDecrement:
                ea = s_.a[reg] - ((bytes == 1u && reg == 7u) ? 2u : bytes);
                return true;
            case EaMode::Immediate: {
                // a byte immediate fills a word
                const unsigned words = bytes <= 2u ? 1u : bytes / 2u;
                for (unsigned i = 0; i < words; ++i) fetchWord();
                return !faulted();
            }
            case EaMode::Invalid:
                return false;
            default: {
                const Operand op = resolve(mode, reg, Size::Long);
                if (faulted()) return false;
                ea = op.address;
                return true;
            }
        }
    };

    Address ea = 0;
    switch (type) {
        case 0u: {                                       // cpGEN
            const uint16_t command = fetchWord();
            if (faulted()) return 0;
            const unsigned opclass = command >> 13;
            const unsigned count = [&] {
                unsigned n = 0;
                for (unsigned b = 0; b < 8; ++b) n += (command >> b) & 1u;
                return n;
            }();
            switch (opclass) {
                case 0u:                                 // FPm to FPn
                    break;
                case 2u: {                               // <ea> to FPn
                    const unsigned format = (command >> 10) & 7u;
                    if (format == 7u) break;             // FMOVECR
                    if (eaMode == EaMode::AddressRegister) return notFloatingPoint();
                    if (eaMode == EaMode::DataRegister && kFormatBytesLc040[format] > 4u)
                        return notFloatingPoint();
                    if (!operandAddress(kFormatBytesLc040[format], ea)) {
                        if (faulted()) return 0;
                        return notFloatingPoint();
                    }
                    break;
                }
                case 3u: {                               // FMOVE FPn to <ea>
                    const unsigned format = (command >> 10) & 7u;
                    const unsigned bytes = format == 7u ? 12u : kFormatBytesLc040[format];
                    if (eaMode == EaMode::AddressRegister || !alterable())
                        return notFloatingPoint();
                    if (eaMode == EaMode::DataRegister && bytes > 4u) return notFloatingPoint();
                    if (!operandAddress(bytes, ea)) return faulted() ? 0 : notFloatingPoint();
                    break;
                }
                case 4u:                                 // FMOVE(M) <ea> to control
                case 5u: {                               // FMOVE(M) control to <ea>
                    const unsigned n = ((command >> 10) & 1u) + ((command >> 11) & 1u) +
                                       ((command >> 12) & 1u);
                    if (opclass == 5u && eaMode == EaMode::Immediate) return notFloatingPoint();
                    if (opclass == 5u && !alterable()) return notFloatingPoint();
                    if (!operandAddress(4u * (n == 0u ? 1u : n), ea))
                        return faulted() ? 0 : notFloatingPoint();
                    break;
                }
                case 6u:                                 // FMOVEM <ea> to FPn
                case 7u: {                               // FMOVEM FPn to <ea>
                    if (eaMode == EaMode::DataRegister || eaMode == EaMode::AddressRegister ||
                        eaMode == EaMode::Immediate)
                        return notFloatingPoint();
                    if (opclass == 6u && eaMode == EaMode::PreDecrement) return notFloatingPoint();
                    if (opclass == 7u && (eaMode == EaMode::PostIncrement || !alterable()))
                        return notFloatingPoint();
                    const bool dynamicList = ((command >> 11) & 1u) != 0u;
                    const unsigned n = dynamicList
                        ? [&] {
                              unsigned k = 0;
                              const uint32_t l = s_.d[(command >> 4) & 7u];
                              for (unsigned b = 0; b < 8; ++b) k += (l >> b) & 1u;
                              return k;
                          }()
                        : count;
                    if (!operandAddress(12u * n, ea)) return faulted() ? 0 : notFloatingPoint();
                    break;
                }
                default:                                 // opclass 001
                    return notFloatingPoint();
            }
            break;
        }
        case 1u: {                                       // FScc, FDBcc, FTRAPcc
            fetchWord();  // the condition
            if (faulted()) return 0;
            if (mode == 1u) {                            // FDBcc
                fetchWord();
            } else if (mode == 7u && reg >= 2u && reg <= 4u) {   // FTRAPcc
                if (reg == 2u) fetchWord();
                else if (reg == 3u) fetchLong();
            } else {                                     // FScc
                if (eaMode == EaMode::AddressRegister || !alterable())
                    return notFloatingPoint();
                if (!operandAddress(1u, ea)) return faulted() ? 0 : notFloatingPoint();
            }
            if (faulted()) return 0;
            break;
        }
        case 2u:                                         // FBcc.W
            fetchWord();
            if (faulted()) return 0;
            break;
        case 3u:                                         // FBcc.L
            fetchLong();
            if (faulted()) return 0;
            break;
        case 4u:                                         // FSAVE
        case 5u: {                                       // FRESTORE
            // privileged on every 68040
            if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
            if (eaMode == EaMode::DataRegister || eaMode == EaMode::AddressRegister ||
                eaMode == EaMode::Immediate)
                return notFloatingPoint();
            if (type == 4u && (eaMode == EaMode::PostIncrement || !alterable()))
                return notFloatingPoint();
            if (type == 5u && eaMode == EaMode::PreDecrement) return notFloatingPoint();
            // no frame size: the register's own value
            if (!operandAddress(0u, ea)) return faulted() ? 0 : notFloatingPoint();
            break;
        }
        default:
            return notFloatingPoint();
    }

    ++exceptions_[vec::kLineF];
    if (exceptionObserver_) exceptionObserver_(vec::kLineF, s_.pc, ea);
    exceptionTaken_ = true;
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    // format $4: sr, pc, vector, ea, faulted pc (table 12-1)
    pushLong(s_.instructionStart);
    pushLong(ea);
    pushWord(static_cast<uint16_t>(0x4000u | (vec::kLineF * 4u)));
    pushLong(s_.pc);
    pushWord(savedSr);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    const uint32_t handler = readMemory(vectorAddress(vec::kLineF), Size::Long);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    jumpTo(handler);
    return kTrapCycles;
}

unsigned M68000::executeCacheInstruction040(uint16_t opcode) {
    // CINV, CPUSH: cache and scope fields; scope 00 illegal
    if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
    const unsigned caches = (opcode >> 6) & 3u;
    const bool push = (opcode & 0x0020u) != 0u;
    const unsigned scope = (opcode >> 3) & 3u;
    const unsigned reg = opcode & 7u;
    if (scope == 0u) return raiseException(vec::kIllegalInstruction, true);

    // physical address in An; low bits ignored for a page
    const bool page8K = (mmu040_->registers().tc & Mc68040Mmu::kTcPage8K) != 0u;
    const Address address = s_.a[reg];
    auto selected = [&](Address lineBase) {
        if (scope == 3u) return true;
        if (scope == 1u) return (lineBase & kLineMask) == (address & kLineMask);
        const Address mask = page8K ? ~Address(0x1FFF) : ~Address(0xFFF);
        return (lineBase & mask) == (address & mask);
    };
    auto walk = [&](Cache040& cache, bool isData) {
        for (unsigned set = 0; set < Cache040::kSets; ++set) {
            for (Cache040::Line& l : cache.sets[set]) {
                if (!l.valid) continue;
                const Address base = (Address(l.tag) << 10) | (Address(set) << 4);
                if (!selected(base)) continue;
                // CINV drops dirty data; CPUSH writes it (table 4-4)
                if (isData && push && !pushLine(l, set)) return false;
                l.valid = false;
                l.dirty.fill(false);
            }
        }
        return true;
    };
    if ((caches & 1u) != 0u && !walk(dcache40_, true)) return 0;
    if ((caches & 2u) != 0u) {
        walk(icache40_, false);
        ++icacheGeneration040_;
        // CPUSHA flushes the pipeline too (UM 4.5)
        halfLine040_.valid = false;
        jumpTo(s_.pc);
    }
    return kUntimedCycles;
}

unsigned M68000::executeMmu040(uint16_t opcode) {
    if (!supervisor()) return raiseException(vec::kPrivilegeViolation, true);
    const unsigned reg = opcode & 7u;
    // PFLUSH: opmode 00 N (An), 01 (An), 10 AN, 11 A; fc from DFC
    if ((opcode & 0xFFE0u) == 0xF500u) {
        const unsigned opmode = (opcode >> 3) & 3u;
        const bool nonGlobal = (opmode & 1u) == 0u;
        if (opmode >= 2u)
            mmu040_->flushAll(nonGlobal);
        else
            mmu040_->flushPage(s_.a[reg], (s_.dfc & 4u) != 0u, nonGlobal);
        return kUntimedCycles;
    }
    // PTEST: bit 5 is R/W
    if ((opcode & 0xFFD8u) == 0xF548u) {
        const bool read = (opcode & 0x0020u) != 0u;
        mmu040_->test(s_.a[reg], s_.dfc & 7u, !read);
        return kUntimedCycles;
    }
    // 68030 mmu opcodes: F-line (UM 3.7.4)
    return raiseException(vec::kLineF, true);
}

unsigned M68000::executeMove16(uint16_t opcode) {
    // MOVE16: postincrement or absolute forms (PRM)
    Address source = 0;
    Address destination = 0;
    int incrementSource = -1;
    int incrementDestination = -1;
    if ((opcode & 0xFFF8u) == 0xF620u) {
        const unsigned ax = opcode & 7u;
        const uint16_t ext = fetchWord();
        if (faulted()) return 0;
        if ((ext & 0x8FFFu) != 0x8000u) return raiseException(vec::kLineF, true);
        const unsigned ay = (ext >> 12) & 7u;
        source = s_.a[ax];
        destination = s_.a[ay];
        incrementSource = static_cast<int>(ax);
        incrementDestination = static_cast<int>(ay);
    } else if ((opcode & 0xFFE0u) == 0xF600u) {
        const unsigned opmode = (opcode >> 3) & 3u;
        const unsigned ay = opcode & 7u;
        const Address absolute = fetchLong();
        if (faulted()) return 0;
        const bool registerIsSource = opmode == 0u || opmode == 2u;
        source = registerIsSource ? s_.a[ay] : absolute;
        destination = registerIsSource ? absolute : s_.a[ay];
        if (opmode == 0u) incrementSource = static_cast<int>(ay);
        if (opmode == 1u) incrementDestination = static_cast<int>(ay);
    } else {
        return raiseException(vec::kLineF, true);
    }

    // 16-byte lines; no allocation; write hits invalidate (4.3.3)
    const unsigned fc = dataSpace();
    const bool sup = (fc & 4u) != 0u;
    const Address from = source & kLineMask;
    const Address to = destination & kLineMask;

    const Mc68040Mmu::Translation rt = mmu040_->translate(
        from, sup, Mc68040Mmu::Access::Read, Mc68040Mmu::Unit::Data);
    if (rt.fault) {
        fault040_ = {};
        fault040_.atc = true;
        fault040_.sizeCode = 3;
        fault040_.transferType = 1;
        noteBusError(source, true, false, 16, fc);
        return 0;
    }
    std::array<uint32_t, 4> line{};
    const bool enabled = (effectiveCacr() & kCacr040DataEnable) != 0u;
    Cache040::Line* hit =
        enabled && cachable(rt.cacheMode) ? findLine(dcache40_, rt.physical)
                                          : nullptr;
    if (hit != nullptr) {
        line = hit->data;
    } else {
        if (enabled && !cachable(rt.cacheMode))
            evictForInhibited(rt.physical, 16);
        for (unsigned i = 0; i < 4; ++i) {
            Termination how{};
            line[i] = static_cast<uint32_t>(
                machine_.read(rt.physical + 4u * i, 4, &how));
            if (isFault(how)) {
                fault040_ = {};
                fault040_.sizeCode = 3;
                fault040_.transferType = 1;
                noteBusError(source, true, false, 16, fc);
                return 0;
            }
        }
    }

    const Mc68040Mmu::Translation wt = mmu040_->translate(
        to, sup, Mc68040Mmu::Access::Write, Mc68040Mmu::Unit::Data);
    bool writeFaulted = wt.fault;
    if (!writeFaulted) {
        if (enabled) {
            if (Cache040::Line* l = findLine(dcache40_, wt.physical)) {
                l->valid = false;
                l->dirty.fill(false);
            }
        }
        for (unsigned i = 0; i < 4 && !writeFaulted; ++i)
            writeFaulted = isFault(machine_.write(wt.physical + 4u * i, 4, line[i]));
    }

    // (An)+ steps by 16, once when ax = ay
    if (incrementSource >= 0) s_.a[incrementSource] += 16u;
    if (incrementDestination >= 0 && incrementDestination != incrementSource)
        s_.a[incrementDestination] += 16u;

    if (writeFaulted) {
        // a MOVE16 write fault is posted (8.4.6.7)
        writeFaultPending040_ = true;
        writeFaultAtc040_ = wt.fault;
        faultedWrite040_ = {true, destination, 0, 16, fc, 1};
        move16Data040_ = line;
        fault040_ = {};
        fault040_.atc = wt.fault;
        fault040_.sizeCode = 3;
        fault040_.transferType = 1;
    }
    return kUntimedCycles;
}

bool M68000::movec040(unsigned control, bool toControl, uint32_t& general) {
    // 68040 MOVEC codes (PRM); any other is illegal
    Mc68040Mmu& mmu = *mmu040_;
    const auto& r = mmu.registers();
    switch (control) {
        case 0x002:
            if (toControl) s_.cacr = general & kCacrStored040;
            else general = s_.cacr;
            return true;
        case 0x003:
            if (toControl) mmu.setTc(general); else general = r.tc;
            return true;
        case 0x004:
            if (toControl) mmu.setItt(0, general); else general = r.itt0;
            return true;
        case 0x005:
            if (toControl) mmu.setItt(1, general); else general = r.itt1;
            return true;
        case 0x006:
            if (toControl) mmu.setDtt(0, general); else general = r.dtt0;
            return true;
        case 0x007:
            if (toControl) mmu.setDtt(1, general); else general = r.dtt1;
            return true;
        case 0x803:
        case 0x804: {
            // ISP or MSP by M; the active one is A7 (2.2.2.1)
            uint32_t* stack = stackRegister(control);
            if (toControl) *stack = general; else general = *stack;
            return true;
        }
        case 0x805:
            if (toControl) mmu.setMmusr(general); else general = r.mmusr;
            return true;
        case 0x806:
            if (toControl) mmu.setUrp(general); else general = r.urp;
            return true;
        case 0x807:
            if (toControl) mmu.setSrp(general); else general = r.srp;
            return true;
        default:
            return false;
    }
}

// --- exceptions ---

unsigned M68000::stackAccessError040() {
    // format $7, thirty words (UM 8.4.6)
    // read or prefetch fault: rerun; posted write: the next pc
    const bool posted = writeFaultPending040_;
    uint32_t pc = s_.pc;
    uint16_t savedSr = s_.sr;
    if (!posted) {
        pc = preInstruction_.pc;
        savedSr = preInstruction_.sr;
        s_.d = preInstruction_.d;
        s_.a = preInstruction_.a;
        s_.sr = savedSr;
    }
    const bool pendingTrace = posted && s_.tracingThisInstruction;
    const Address traced = s_.instructionStart;

    const WriteBack040 faulted = faultedWrite040_;
    const WriteBack040 later = laterWrite040_;
    const bool atc = posted ? writeFaultAtc040_ : fault040_.atc;
    const AccessFault040 detail = fault040_;
    const Address faultAddress = posted ? faulted.address : s_.busErrorAddress;
    const unsigned faultFc = posted ? faulted.functionCode
                                    : (s_.busErrorFunctionCode & 7u);
    const bool instruction = !posted && s_.busErrorOnInstruction;
    // a faulted MOVEM: CM and its ea
    const bool movem = !posted && !instruction && movem040_;
    const bool read = !posted && s_.busErrorRead;
    movem040_ = false;
    writeFaultPending040_ = false;
    faultedWrite040_ = {};
    laterWrite040_ = {};
    s_.busError = false;
    s_.tracingThisInstruction = false;

    ++exceptions_[vec::kBusError];
    if (exceptionObserver_) exceptionObserver_(vec::kBusError, pc, faultAddress);
    exceptionTaken_ = true;
    previousTail_ = 0;
    ExceptionScope040 scope(*this);
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);

    // SSW, UM figure 8-7
    uint16_t ssw = 0;
    if (pendingTrace) ssw |= 1u << 13;                        // CT
    if (movem) ssw |= 1u << 12;                               // CM
    if (detail.misaligned) ssw |= 1u << 11;                   // MA
    if (atc) ssw |= 1u << 10;                                 // ATC
    if (detail.locked) ssw |= 1u << 9;                        // LK
    // RW: 0 write, 1 read
    if (read) ssw |= 1u << 8;  // RW
    ssw |= static_cast<uint16_t>((detail.sizeCode & 3u) << 5);
    ssw |= static_cast<uint16_t>((detail.transferType & 3u) << 3);
    // TM: 2 or 6 for instruction faults, else the data fc
    const unsigned tm = instruction ? ((savedSr & sr::kSupervisor) ? 6u : 2u)
                                    : faultFc;
    ssw |= static_cast<uint16_t>(tm & 7u);

    // the write-back slots (8.4.6.3, 8.4.6.5)
    auto status = [](const WriteBack040& w) {
        if (!w.valid) return uint16_t(0);
        return static_cast<uint16_t>(0x80u | (sizeCode(w.bytes) << 5) |
                                     ((w.transferType & 3u) << 3) |
                                     (w.functionCode & 7u));
    };
    // WB1D memory aligned; WB2D, WB3D register aligned
    auto memoryAligned = [](const WriteBack040& w) {
        if (w.bytes >= 4u || w.bytes == 0u) {
            const unsigned r = 8u * (w.address & 3u);
            return r == 0u ? w.data : (w.data >> r) | (w.data << (32u - r));
        }
        const uint32_t left = w.data << (8u * (4u - w.bytes));
        const unsigned r = 8u * (w.address & 3u);
        return r == 0u ? left : (left >> r) | (left << (32u - r));
    };
    WriteBack040 wb1{}, wb2{}, wb3{};
    std::array<uint32_t, 4> pd{};
    if (posted) {
        // physical bus error: WB1; page fault: WB2
        if (atc) wb2 = faulted; else wb1 = faulted;
        if (later.valid) wb3 = later;
        if (faulted.transferType == 1u) pd = move16Data040_;
    }

    const bool ok = [&]() {
        pushLong(pd[3]);                                        // $38 PD3
        pushLong(pd[2]);                                        // $34 PD2
        pushLong(pd[1]);                                        // $30 PD1
        pushLong(wb1.valid ? (faulted.transferType == 1u ? pd[0]
                                                         : memoryAligned(wb1))
                           : pd[0]);                             // $2C WB1D/PD0
        pushLong(wb1.valid ? wb1.address : 0u);                  // $28 WB1A
        pushLong(wb2.valid ? wb2.data : 0u);                     // $24 WB2D
        pushLong(wb2.valid ? wb2.address : 0u);                  // $20 WB2A
        pushLong(wb3.valid ? wb3.data : 0u);                     // $1C WB3D
        pushLong(wb3.valid ? wb3.address : 0u);                  // $18 WB3A
        pushLong(faultAddress);                                  // $14 FA
        pushWord(status(wb1));                                   // $12 WB1S
        pushWord(status(wb2));                                   // $10 WB2S
        pushWord(status(wb3));                                   // $0E WB3S
        pushWord(ssw);                                           // $0C SSW
        pushLong(pendingTrace ? traced : movem ? movemEa040_ : 0u);   // $08 EA
        pushWord(static_cast<uint16_t>(0x7000u | (vec::kBusError * 4u)));
        pushLong(pc);
        pushWord(savedSr);
        return !s_.busError && !s_.halted;
    }();
    if (!ok) { s_.halted = true; return 0; }
    const uint32_t handler = readMemory(vectorAddress(vec::kBusError), Size::Long);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    jumpTo(handler);
    return kTrapCycles;
}

unsigned M68000::raiseAddressError040(Address address) {
    // address error: format $2, vector 3, bit 0 cleared (8.2.2)
    s_.addressError = false;
    ++exceptions_[vec::kAddressError];
    if (exceptionObserver_)
        exceptionObserver_(vec::kAddressError, s_.instructionStart, address);
    exceptionTaken_ = true;
    previousTail_ = 0;
    ExceptionScope040 scope(*this);
    const uint16_t savedSr = s_.sr;
    enterSupervisor();
    s_.sr &= static_cast<uint16_t>(~sr::kTrace);
    pushLong(address & ~Address(1));
    pushWord(static_cast<uint16_t>(0x2000u | (vec::kAddressError * 4u)));
    pushLong(s_.instructionStart);
    pushWord(savedSr);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    const uint32_t handler =
        readMemory(vectorAddress(vec::kAddressError), Size::Long);
    if (s_.busError || s_.halted) { s_.halted = true; return 0; }
    jumpTo(handler);
    return kTrapCycles;
}

unsigned M68000::returnFromAccessError040(uint32_t frame, uint16_t newSr,
                                          uint32_t pc) {
    // RTE: no continuation bits, pop 30 words; CM reruns MOVEM
    const uint16_t ssw = static_cast<uint16_t>(readMemory(frame + 0x0Cu, Size::Word));
    const uint32_t ea = readMemory(frame + 0x08u, Size::Long);
    if (faulted()) return 0;
    if ((ssw & (1u << 13)) != 0u) {
        // CT: move to +$30, format $2, take trace
        s_.a[7] = frame + 0x30u;
        writeMemory(frame + 0x30u, Size::Word, newSr);
        writeMemory(frame + 0x32u, Size::Long, pc);
        writeMemory(frame + 0x36u, Size::Word,
                    static_cast<uint16_t>(0x2000u | (vec::kTrace * 4u)));
        writeMemory(frame + 0x38u, Size::Long, ea);
        // supervisor, same stack, trace off
        s_.sr = static_cast<uint16_t>(s_.sr & ~sr::kTrace);
        ++exceptions_[vec::kTrace];
        const uint32_t handler = readMemory(vectorAddress(vec::kTrace), Size::Long);
        if (faulted()) return 0;
        jumpTo(handler);
        return kTrapCycles;
    }
    // CU and CP are fpu exceptions
    s_.a[7] = frame + 0x3Cu;
    setStatusRegister(newSr);
    jumpTo(pc);
    return 20;
}

}  // namespace happymac
