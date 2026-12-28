// m68000.cpp - the 68000 family core: memory, caches, dispatch
// references: MC68000 User's Manual sec. 6, 8; MC68020, MC68030 and M68040 User's Manuals; M68000PRM

#include "happymac/cpu/m68k/m68000.hpp"

#include "m68000_internal.hpp"

#include <optional>

namespace happymac {
namespace {

// BKPT #n: 0100 1000 0100 1nnn (M68000PRM)
constexpr uint16_t kBkptOpcode = 0x4848u;

// EaMode order is the MOVE tables' row order
int sourceIndex(EaMode m) {
    const int i = static_cast<int>(m);
    return (i <= static_cast<int>(EaMode::Immediate)) ? i : -1;
}

int destIndex(EaMode m) {
    const int i = static_cast<int>(m);
    return (i <= static_cast<int>(EaMode::AbsoluteLong)) ? i : -1;
}

// MC68000UM table 8-2, move byte and word times
// rows: source modes; columns: the nine destinations
constexpr unsigned kMoveByteWord[12][9] = {
    {  4,  4,  8,  8,  8, 12, 14, 12, 16 },  // Dn
    {  4,  4,  8,  8,  8, 12, 14, 12, 16 },  // An
    {  8,  8, 12, 12, 12, 16, 18, 16, 20 },  // (An)
    {  8,  8, 12, 12, 12, 16, 18, 16, 20 },  // (An)+
    { 10, 10, 14, 14, 14, 18, 20, 18, 22 },  // -(An)
    { 12, 12, 16, 16, 16, 20, 22, 20, 24 },  // (d16,An)
    { 14, 14, 18, 18, 18, 22, 24, 22, 26 },  // (d8,An,Xn)
    { 12, 12, 16, 16, 16, 20, 22, 20, 24 },  // (xxx).W
    { 16, 16, 20, 20, 20, 24, 26, 24, 28 },  // (xxx).L
    { 12, 12, 16, 16, 16, 20, 22, 20, 24 },  // (d16,PC)
    { 14, 14, 18, 18, 18, 22, 24, 22, 26 },  // (d8,PC,Xn)
    {  8,  8, 12, 12, 12, 16, 18, 16, 20 },  // #<data>
};

// MC68000UM table 8-3, move long times
constexpr unsigned kMoveLong[12][9] = {
    {  4,  4, 12, 12, 12, 16, 18, 16, 20 },  // Dn
    {  4,  4, 12, 12, 12, 16, 18, 16, 20 },  // An
    { 12, 12, 20, 20, 20, 24, 26, 24, 28 },  // (An)
    { 12, 12, 20, 20, 20, 24, 26, 24, 28 },  // (An)+
    { 14, 14, 22, 22, 22, 26, 28, 26, 30 },  // -(An)
    { 16, 16, 24, 24, 24, 28, 30, 28, 32 },  // (d16,An)
    { 18, 18, 26, 26, 26, 30, 32, 30, 34 },  // (d8,An,Xn)
    { 16, 16, 24, 24, 24, 28, 30, 28, 32 },  // (xxx).W
    { 20, 20, 28, 28, 28, 32, 34, 32, 36 },  // (xxx).L
    { 16, 16, 24, 24, 24, 28, 30, 28, 32 },  // (d16,PC)
    { 18, 18, 26, 26, 26, 30, 32, 30, 34 },  // (d8,PC,Xn)
    { 12, 12, 20, 20, 20, 24, 26, 24, 28 },  // #<data>
};

// MOVE's size field, bits 13-12 (M68000PRM)
constexpr Size decodeMoveSize(unsigned field, bool* ok) {
    *ok = true;
    switch (field) {
        case 1: return Size::Byte;
        case 3: return Size::Word;
        case 2: return Size::Long;
        default: *ok = false; return Size::Word;
    }
}

}  // namespace

using namespace m68k;

uint32_t M68000::truncate(uint32_t v, Size size) {
    switch (size) {
        case Size::Byte: return v & 0xFFu;
        case Size::Word: return v & 0xFFFFu;
        case Size::Long: return v;
    }
    return v;
}

int32_t M68000::signExtend(uint32_t v, Size size) {
    switch (size) {
        case Size::Byte: return static_cast<int8_t>(v & 0xFFu);
        case Size::Word: return static_cast<int16_t>(v & 0xFFFFu);
        case Size::Long: return static_cast<int32_t>(v);
    }
    return static_cast<int32_t>(v);
}

bool M68000::checkAlignment(Address a, Size size) {
    // the 68020 has no data alignment restriction
    // the instruction stream must still be even
    if (mc68020Family() && !s_.addressErrorOnInstruction) return true;

    // 68000: odd word or long access is an address error
    if (size != Size::Byte && (a & 1u) != 0) {
        if (!s_.addressError) {
            s_.addressError = true;
            s_.addressErrorAddress = a;
            s_.addressErrorCapturedRead = s_.addressErrorRead;
            s_.addressErrorCapturedInstruction = s_.addressErrorOnInstruction;
        }
        return false;
    }
    return true;
}

// the index extension word: brief, or 68020 full format
// the ii rom's trap dispatch uses the full format
uint32_t M68000::indexedAddress(uint32_t base) {
    const uint16_t ext = fetchWord();
    if (faulted()) return 0;

    lastIndexExtension040_ = ext;
    const unsigned xn = (ext >> 12) & 7u;
    const bool isAddressReg = (ext & 0x8000u) != 0;
    const bool longIndex = (ext & 0x0800u) != 0;
    const uint32_t raw = isAddressReg ? s_.a[xn] : s_.d[xn];
    int32_t index =
        longIndex ? static_cast<int32_t>(raw)
                  : static_cast<int32_t>(static_cast<int16_t>(raw & 0xFFFFu));

    // 68000, or the brief format
    if (model_ == Model::Mc68000 || (ext & 0x0100u) == 0) {
        if (model_ != Model::Mc68000) index <<= ((ext >> 9) & 3u);
        const int8_t disp = static_cast<int8_t>(ext & 0xFFu);
        return base + static_cast<uint32_t>(index) +
               static_cast<uint32_t>(static_cast<int32_t>(disp));
    }

    index <<= ((ext >> 9) & 3u);                    // scale: 1, 2, 4 or 8
    const bool baseSuppressed = (ext & 0x0080u) != 0;
    const bool indexSuppressed = (ext & 0x0040u) != 0;
    const unsigned baseDisplacementSize = (ext >> 4) & 3u;
    const unsigned indirection = ext & 7u;

    int32_t baseDisplacement = 0;
    if (baseDisplacementSize == 2)
        baseDisplacement = static_cast<int32_t>(static_cast<int16_t>(fetchWord()));
    else if (baseDisplacementSize == 3)
        baseDisplacement = static_cast<int32_t>(fetchLong());
    if (faulted()) return 0;

    const uint32_t effectiveBase = baseSuppressed ? 0u : base;
    if (indexSuppressed) index = 0;

    if (indirection == 0)
        return effectiveBase + static_cast<uint32_t>(baseDisplacement) +
               static_cast<uint32_t>(index);

    // memory indirection: pre- or postindexed
    const unsigned outerSize = indirection & 3u;
    const bool postIndexed = (indirection & 4u) != 0 && !indexSuppressed;

    int32_t outerDisplacement = 0;
    if (outerSize == 2)
        outerDisplacement = static_cast<int32_t>(static_cast<int16_t>(fetchWord()));
    else if (outerSize == 3)
        outerDisplacement = static_cast<int32_t>(fetchLong());
    if (faulted()) return 0;

    const uint32_t intermediate =
        effectiveBase + static_cast<uint32_t>(baseDisplacement) +
        (postIndexed ? 0u : static_cast<uint32_t>(index));
    const uint32_t pointer = readMemory(intermediate, Size::Long);
    if (faulted()) return 0;

    return pointer + (postIndexed ? static_cast<uint32_t>(index) : 0u) +
           static_cast<uint32_t>(outerDisplacement);
}

M68000::M68000(Machine& machine, Model model)
    : machine_(machine), model_(model) {
    if (model_ == Model::Mc68030) {
        // table searches use physical addresses (9.5.2)
        Mc68030Mmu::PhysicalBus bus;
        bus.readLong = [this](Address a, uint32_t& v) {
            Termination how{};
            v = static_cast<uint32_t>(machine_.read(a, 4, &how));
            return !isFault(how);
        };
        bus.writeLong = [this](Address a, uint32_t v) {
            return !isFault(machine_.write(a, 4, v));
        };
        mmu_ = std::make_unique<Mc68030Mmu>(std::move(bus));
    }
    if (model_ == Model::Mc68040) {
        // 68040 table search caching (M68040UM 3.2.5)
        Mc68040Mmu::PhysicalBus bus;
        bus.readLong = [this](Address a, uint32_t& v) {
            return dataRead040(a, 4, Mc68040Mmu::CacheMode::WriteThrough,
                               false, v);
        };
        bus.writeLong = [this](Address a, uint32_t v, bool locked) {
            if (locked) {
                evictForInhibited(a, 4);
                return !isFault(machine_.write(a, 4, v));
            }
            return dataWrite040(a, 4, v, Mc68040Mmu::CacheMode::WriteThrough,
                                false);
        };
        mmu040_ = std::make_unique<Mc68040Mmu>(std::move(bus));
    }
}

M68000::~M68000() = default;

uint32_t M68000::readMemory(Address a, Size size) {
    if (model_ == Model::Mc68040) return readData040(a, size);
    return readMemory(a, size, dataSpace());
}

void M68000::writeMemory(Address a, Size size, uint32_t value) {
    if (model_ == Model::Mc68040) { writeData040(a, size, value); return; }
    writeMemory(a, size, value, dataSpace());
}

uint32_t M68000::readMemory(Address a, Size size, unsigned functionCode) {
    // a faulted cycle aborts the instruction: no later cycle runs (MC68030UM 7.5.1)
    if (s_.busError && model_ != Model::Mc68040) return 0;
    s_.addressErrorRead = true;
    if (!checkAlignment(a, size)) return 0;

    // a read the fault handler already emulated (6.2.2)
    if (fixup_.armed && !fixup_.write && fixup_.address == a &&
        fixup_.size == static_cast<unsigned>(size)) {
        fixup_.armed = false;
        ++fixupsUsed_;
        return fixup_.data;
    }

    // the 68040 has no coprocessor interface
    if (model_ == Model::Mc68040)
        return read040(a, static_cast<unsigned>(size), functionCode, locked040_);

    if (functionCode == fc::kCpuSpace)
        return cpuSpaceCycle(a, true, static_cast<unsigned>(size), 0);

    if (model_ == Model::Mc68030)
        return read030(a, static_cast<unsigned>(size), functionCode);
    if (pmmu_ != nullptr)
        return read851(a, static_cast<unsigned>(size), functionCode);

    Termination how{};
    const uint32_t v = static_cast<uint32_t>(
        machine_.read(a, static_cast<unsigned>(size), &how));
    if (isFault(how))
        noteBusError(a, true, false, static_cast<unsigned>(size), functionCode);
    return v;
}

void M68000::writeMemory(Address a, Size size, uint32_t value,
                         unsigned functionCode) {
    if (s_.busError && model_ != Model::Mc68040) return;
    s_.addressErrorRead = false;
    if (!checkAlignment(a, size)) return;
    // a write the handler dealt with is not rerun
    if (fixup_.armed && fixup_.write && fixup_.address == a &&
        fixup_.size == static_cast<unsigned>(size)) {
        fixup_.armed = false;
        ++fixupsUsed_;
        return;
    }
    if (model_ == Model::Mc68040) {
        write040(a, static_cast<unsigned>(size), value, functionCode, locked040_);
        return;
    }
    if (functionCode == fc::kCpuSpace) {
        cpuSpaceCycle(a, false, static_cast<unsigned>(size), value);
        return;
    }
    if (model_ == Model::Mc68030) {
        write030(a, static_cast<unsigned>(size), value, functionCode);
        return;
    }
    if (pmmu_ != nullptr) {
        write851(a, static_cast<unsigned>(size), value, functionCode);
        return;
    }
    const Termination how =
        machine_.write(a, static_cast<unsigned>(size), value);
    if (isFault(how))
        noteBusError(a, false, false, static_cast<unsigned>(size), functionCode,
                     value);
}

// --- cpu space ---

// cpu space is not memory (MC68020UM 5.4)
// only an attached 68881/2 answers, as coprocessor 1
// absent: the cycle ends in a bus error
uint32_t M68000::cpuSpaceCycle(Address a, bool read, unsigned bytes, uint32_t value) {
    (void)value;
    static constexpr unsigned kCpuSpaceTypeShift = 16;
    static constexpr unsigned kCoprocessorType = 2;
    static constexpr unsigned kCoprocessorIdShift = 13;
    static constexpr unsigned kFloatingPointId = 1;   // MC68881UM 7.1, the usual
    static constexpr Address kRegisterMask = 0x1F;
    static constexpr Address kResponseCir = 0x00;     // MC68881UM 7.2.1
    // The response when no instruction is in progress: the null primitive
    // with PF, "processing finished", set - $0802 in MC68881UM table 7-7.
    static constexpr uint32_t kNullProcessingFinished = 0x0802;
    static constexpr unsigned kAccessLevelType = 1;   // MC68020UM 9.8
    const unsigned type = (a >> kCpuSpaceTypeShift) & 0xFu;
    const unsigned id = (a >> kCoprocessorIdShift) & 7u;
    if (type == kAccessLevelType) {
        uint32_t v = value;
        if (accessLevelCycle(a, read, bytes, v)) return v;
        noteBusError(a, read, false, bytes, fc::kCpuSpace, value);
        return 0;
    }
    if (fpu_ != nullptr && type == kCoprocessorType && id == kFloatingPointId &&
        read && (a & kRegisterMask) == kResponseCir) {
        return bytes >= 2 ? kNullProcessingFinished : (kNullProcessingFinished >> 8);
    }
    // moves to other fpu registers: a bus error
    noteBusError(a, read, false, bytes, fc::kCpuSpace);
    return 0;
}

// only an attached 68851 decodes access level cycles (MC68851UM 10.1)
bool M68000::accessLevelCycle(Address offset, bool read, unsigned bytes, uint32_t& value) {
    static constexpr Address kAlcrSelect = 0xFFFFu;   // a15-a0
    if (pmmu_ == nullptr) return false;
    if (read) value = pmmu_->readAccessLevelControl(offset & kAlcrSelect, bytes);
    else pmmu_->writeAccessLevelControl(offset & kAlcrSelect, bytes, value);
    return true;
}

// --- mc68030 bus ---

bool M68000::crossesPage(Address a, unsigned bytes) const {
    // split at 256 bytes, the smallest page
    return ((a ^ (a + bytes - 1u)) & ~Address(0xFFu)) != 0;
}

namespace {

/// A byte from a big-endian long word, 0 being the most significant.
uint8_t byteOf(uint32_t word, unsigned index) {
    return static_cast<uint8_t>(word >> (8u * (3u - index)));
}

}  // namespace

uint32_t M68000::read030(Address a, unsigned bytes, unsigned functionCode) {
    if (crossesPage(a, bytes) && mmu_ &&
        (mmu_->registers().tc & Mc68030Mmu::kTcEnable)) {
        // each half goes the whole path
        const unsigned first = 0x100u - (a & 0xFFu);
        uint32_t high = 0;
        for (unsigned i = 0; i < first; ++i)
            high = (high << 8) | read030(a + i, 1, functionCode);
        uint32_t v = high;
        for (unsigned i = first; i < bytes; ++i) {
            if (s_.busError) return 0;
            v = (v << 8) | read030(a + i, 1, functionCode);
        }
        return v;
    }

    const bool cpuSpace = functionCode == fc::kCpuSpace;
    const bool dataCacheOn = (effectiveCacr() & kCacrEnableData) != 0;

    // the data cache is looked up logically, before the mmu (6.1)
    const uint32_t tag = (a >> 8) | (uint32_t(functionCode) << 24);
    if (dataCacheOn && !cpuSpace) {
        bool allHit = true;
        uint32_t v = 0;
        for (unsigned i = 0; i < bytes && allHit; ++i) {
            const Address b = a + i;
            const Cache030::Line& line = dcache_.lines[(b >> 4) & 0xFu];
            const unsigned entry = (b >> 2) & 3u;
            const uint32_t btag = (b >> 8) | (uint32_t(functionCode) << 24);
            if (line.tag != btag || !line.valid[entry]) { allHit = false; break; }
            v = (v << 8) | byteOf(line.data[entry], b & 3u);
        }
        const bool dataSpaceRead = (functionCode & 3u) == 1u;
        if (allHit) {
            ++dcacheHits_;
            if (dataSpaceRead) ++dataReadHits_;
            return v;
        }
        ++dcacheMisses_;
        if (dataSpaceRead) ++dataReadMisses_;
    }
    (void)tag;

    Mc68030Mmu::Translation t;
    t.physical = a;
    if (mmu_) {
        t = mmu_->translate(a, functionCode, Mc68030Mmu::Access::Read);
        if (t.fault) {
            noteBusError(a, true, false, bytes, functionCode);
            return 0;
        }
    }

    // cachable when enabled, CDIS, CIIN, CLOUT negated (6.1)
    const bool fill = dataCacheOn && !cpuSpace && !t.cacheInhibit &&
                      (s_.cacr & kCacrFreezeData) == 0 &&
                      !machine_.cacheInhibitIn(t.physical);

    if (!fill) {
        Termination how{};
        const uint32_t v =
            static_cast<uint32_t>(machine_.read(t.physical, bytes, &how));
        if (isFault(how)) noteBusError(a, true, false, bytes, functionCode);
        return v;
    }

    // single entry mode: whole aligned longs (6.1.3.1)
    uint32_t v = 0;
    Address entryAddress = a & ~Address(3);
    const Address last = (a + bytes - 1u) & ~Address(3);
    // no /CBREQ for the first access of an operand spanning two lines (6.1.3.2)
    const bool spansLines = (entryAddress >> 4) != (last >> 4);
    for (;;) {
        Termination how{};
        const Address physical = t.physical + (entryAddress - a);
        const bool burst = (s_.cacr & kCacrBurstData) != 0u &&
                           !(spansLines && entryAddress == (a & ~Address(3)));
        const uint32_t word = static_cast<uint32_t>(
            machine_.read(physical & ~Address(3), 4, &how, burst));
        if (isFault(how)) {
            // a read fault is taken at once
            noteBusError(a, true, false, bytes, functionCode);
            return 0;
        }
        Cache030::Line& line = dcache_.lines[(entryAddress >> 4) & 0xFu];
        const uint32_t etag = (entryAddress >> 8) |
                              (uint32_t(functionCode) << 24);
        if (line.tag != etag) {
            line.tag = etag;
            line.valid.fill(false);
        }
        const unsigned entry = (entryAddress >> 2) & 3u;
        line.data[entry] = word;
        line.valid[entry] = true;
        for (unsigned i = 0; i < 4; ++i) {
            const Address b = entryAddress + i;
            if (b >= a && b < a + bytes) v = (v << 8) | byteOf(word, i);
        }
        if (entryAddress == last) break;
        entryAddress += 4;
    }
    return v;
}

void M68000::write030(Address a, unsigned bytes, uint32_t value,
                      unsigned functionCode) {
    if (crossesPage(a, bytes) && mmu_ &&
        (mmu_->registers().tc & Mc68030Mmu::kTcEnable)) {
        for (unsigned i = 0; i < bytes; ++i) {
            if (s_.busError) return;
            write030(a + i, 1,
                     (value >> (8u * (bytes - 1u - i))) & 0xFFu, functionCode);
        }
        return;
    }

    const bool cpuSpace = functionCode == fc::kCpuSpace;
    Mc68030Mmu::Translation t;
    t.physical = a;
    if (mmu_) {
        t = mmu_->translate(a, functionCode, Mc68030Mmu::Access::Write);
    }

    // the data cache is write-through (6.1.2)
    const bool dataCacheOn = (effectiveCacr() & kCacrEnableData) != 0;
    if (dataCacheOn && !cpuSpace) {
        const bool frozen = (s_.cacr & kCacrFreezeData) != 0;
        const bool allocate = (s_.cacr & kCacrWriteAllocate) != 0 && !frozen &&
                              !t.cacheInhibit && !t.fault;
        const bool alignedLong = bytes == 4 && (a & 3u) == 0;
        Address entryAddress = a & ~Address(3);
        const Address last = (a + bytes - 1u) & ~Address(3);
        for (;;) {
            Cache030::Line& line = dcache_.lines[(entryAddress >> 4) & 0xFu];
            const unsigned entry = (entryAddress >> 2) & 3u;
            const uint32_t etag = (entryAddress >> 8) |
                                  (uint32_t(functionCode) << 24);
            const bool tagMatch = line.tag == etag;
            if (t.fault) {
                if (tagMatch) line.valid[entry] = false;
            } else if (t.cacheInhibit) {
                // CLOUT ignores the data cache
            } else if (tagMatch && line.valid[entry]) {
                // A hit: update the bytes written, frozen or not.
                uint32_t word = line.data[entry];
                for (unsigned i = 0; i < 4; ++i) {
                    const Address b = entryAddress + i;
                    if (b < a || b >= a + bytes) continue;
                    const unsigned shift = 8u * (3u - i);
                    const uint8_t newByte = static_cast<uint8_t>(
                        value >> (8u * (bytes - 1u - (b - a))));
                    word = (word & ~(0xFFu << shift)) |
                           (uint32_t(newByte) << shift);
                }
                line.data[entry] = word;
            } else if (allocate) {
                // write allocation (6.1.2.1, figure 6-4)
                if (alignedLong) {
                    if (!tagMatch) {
                        line.tag = etag;
                        line.valid.fill(false);
                    }
                    line.data[entry] = value;
                    line.valid[entry] = true;
                } else {
                    line.valid[entry] = false;
                }
            }
            if (entryAddress == last) break;
            entryAddress += 4;
        }
    }

    if (t.fault) {
        noteBusError(a, false, false, bytes, functionCode, value);
        return;
    }
    const Termination how = machine_.write(t.physical, bytes, value);
    if (isFault(how)) noteBusError(a, false, false, bytes, functionCode, value);
}

// --- mc68851 bus ---

// each cycle of an operand crossing a page is translated on its own
uint32_t M68000::read851(Address a, unsigned bytes, unsigned functionCode) {
    if (pmmu_->enabled() && crossesPage(a, bytes)) {
        uint32_t v = 0;
        for (unsigned i = 0; i < bytes; ++i) {
            if (s_.busError) return 0;
            v = (v << 8) | read851(a + i, 1, functionCode);
        }
        return v;
    }
    // tas, cas and cas2 assert rmc (MC68851UM 6.3.1.7)
    const Mc68851::Translation t = pmmu_->translate(
        a, functionCode,
        locked040_ ? Mc68851::Access::ReadModifyWrite : Mc68851::Access::Read);
    if (t.fault) {
        noteBusError(a, true, false, bytes, functionCode);
        return 0;
    }
    Termination how{};
    const uint32_t v = static_cast<uint32_t>(machine_.read(t.physical, bytes, &how));
    if (isFault(how)) noteBusError(a, true, false, bytes, functionCode);
    return v;
}

void M68000::write851(Address a, unsigned bytes, uint32_t value, unsigned functionCode) {
    if (pmmu_->enabled() && crossesPage(a, bytes)) {
        for (unsigned i = 0; i < bytes; ++i) {
            if (s_.busError) return;
            write851(a + i, 1, (value >> (8u * (bytes - 1u - i))) & 0xFFu, functionCode);
        }
        return;
    }
    const Mc68851::Translation t = pmmu_->translate(
        a, functionCode,
        locked040_ ? Mc68851::Access::ReadModifyWrite : Mc68851::Access::Write);
    if (t.fault) {
        noteBusError(a, false, false, bytes, functionCode, value);
        return;
    }
    const Termination how = machine_.write(t.physical, bytes, value);
    if (isFault(how)) noteBusError(a, false, false, bytes, functionCode, value);
}

// a bus error is vector 2, not a halt
void M68000::noteBusError(Address a, bool read, bool instruction,
                          unsigned size, unsigned functionCode, uint32_t data) {
    if (s_.busError) {
        // a fault while taking one: double bus fault (6.3.9)
        s_.halted = true;
        return;
    }
    s_.busError = true;
    s_.busErrorAddress = a;
    s_.busErrorSize = size;
    s_.busErrorData = data;
    s_.busErrorRead = read;
    s_.busErrorOnInstruction = instruction;
    s_.busErrorFunctionCode = functionCode;
}

uint16_t M68000::fetchInstructionWord(Address a) {
    if (model_ == Model::Mc68040) return fetch040(a);
    if (model_ == Model::Mc68030) {
        // the instruction cache (6.1.1)
        const unsigned space = programSpace();
        // the holding register serves the odd word once
        if ((a & 2u) != 0u && holding_.valid &&
            holding_.address == (a & ~Address(3)) && holding_.space == space) {
            holding_.valid = false;
            return static_cast<uint16_t>(holding_.data & 0xFFFFu);
        }
        const bool enabled =
            (effectiveCacr() & kCacrEnableInstruction) != 0u;
        Cache030::Line& line = icache30_.lines[(a >> 4) & 0xFu];
        const unsigned entry = (a >> 2) & 3u;
        const uint32_t tag = (a >> 8) | ((space & 4u) ? 0x80000000u : 0u);
        if (enabled && line.tag == tag && line.valid[entry]) {
            ++icacheHits_;
            const uint32_t word = line.data[entry];
            holding_ = {true, a & ~Address(3), space, word};
            return static_cast<uint16_t>((a & 2u) ? (word & 0xFFFFu)
                                                  : (word >> 16));
        }
        ++icacheMisses_;
        ++instructionFetchCycles_;
        // a cachable prefetch is a long word (6.1.1)
        const Address aligned = a & ~Address(3);
        Mc68030Mmu::Translation t;
        t.physical = aligned;
        if (mmu_) {
            t = mmu_->translate(aligned, space, Mc68030Mmu::Access::Read);
            if (t.fault) {
                noteBusError(a, true, true, 2, space);
                return 0;
            }
        }
        // cachable: enabled, not frozen, not inhibited (6.1)
        const bool cachable = enabled && (s_.cacr & kCacrFreezeInstruction) == 0u &&
                              !t.cacheInhibit && !machine_.cacheInhibitIn(t.physical);
        // /CBREQ when burst filling is on too (6.1.3.2)
        const bool burst = cachable && (s_.cacr & kCacrBurstInstruction) != 0u;
        Termination how{};
        const uint32_t word =
            static_cast<uint32_t>(machine_.read(t.physical, 4, &how, burst));
        if (isFault(how)) {
            holding_.valid = false;
            noteBusError(a, true, true, 2, space);
            return 0;
        }
        holding_ = {true, aligned, space, word};
        // fetches never touch the data cache (6.1.2)
        if (cachable) {
            if (line.tag != tag) {
                line.tag = tag;
                line.valid.fill(false);
            }
            line.data[entry] = word;
            line.valid[entry] = true;
        }
        return static_cast<uint16_t>((a & 2u) ? (word & 0xFFFFu)
                                              : (word >> 16));
    }
    // no 68020 cache, or disabled: every fetch to memory
    if (model_ != Model::Mc68020)
        return static_cast<uint16_t>(readMemory(a, Size::Word, programSpace()));
    if ((effectiveCacr() & 1u) == 0u) {
        // cache off: charge each fetch's bus cycle
        ++icacheMisses_;
        ++instructionFetchCycles_;
        return static_cast<uint16_t>(readMemory(a, Size::Word, programSpace()));
    }

    // index A7-A2, tag A31-A8 and FC2 (4.1)
    const unsigned index = (a >> 2) & (InstructionCache::kEntries - 1u);
    const uint32_t tag =
        (a >> 8) | ((s_.sr & sr::kSupervisor) ? 0x80000000u : 0u);

    if (icache_.valid[index] && icache_.tag[index] == tag) {
        ++icacheHits_;
        // "A1 is then used to select the proper word from the cache entry, and
        // the cycle ends."
        const uint32_t entry = icache_.data[index];
        return static_cast<uint16_t>((a & 2u) ? (entry & 0xFFFFu)
                                              : (entry >> 16));
    }

    ++icacheMisses_;
    ++instructionFetchCycles_;
    // a miss fills both words of the entry
    const uint32_t line = readMemory(a & ~uint32_t(3), Size::Long,
                                     programSpace());
    if (faulted()) return 0;
    // filled unless frozen
    if ((s_.cacr & 2u) == 0u) {
        icache_.tag[index] = tag;
        icache_.data[index] = line;
        icache_.valid[index] = true;
    }
    return static_cast<uint16_t>((a & 2u) ? (line & 0xFFFFu) : (line >> 16));
}

uint16_t M68000::fetchWordFully() {
    // the consumed word; the replacement from pc + 4
    const uint16_t word = s_.prefetch[0];
    if (model_ == Model::Mc68040) {
        // 68040 prefetch faults deferred until used (8.2.1)
        const bool wordFaulted = prefetchFaulted040_[0];
        const Address wordFaultAddress = prefetchFaultAddress040_[0];
        const bool wordFaultAtc = prefetchFaultAtc040_[0];
        s_.prefetch[0] = s_.prefetch[1];
        prefetchFaulted040_[0] = prefetchFaulted040_[1];
        prefetchFaultAddress040_[0] = prefetchFaultAddress040_[1];
        prefetchFaultAtc040_[0] = prefetchFaultAtc040_[1];
        prefetch040(1, s_.pc + 4);
        s_.pc += 2;
        // only the first faulted word faults
        if (wordFaulted && !s_.busError) {
            fault040_ = {};
            fault040_.atc = wordFaultAtc;
            fault040_.instruction = true;
            fault040_.sizeCode = 3;
            noteBusError(wordFaultAddress, true, true, 2, programSpace());
        }
        return word;
    }
    if (mc68020Family()) {
        const bool wordFaulted = prefetchBusFault_[0];
        const Address wordFaultAddress = prefetchBusFaultAddress_[0];
        const unsigned wordFaultCode = prefetchBusFaultCode_[0];
        s_.prefetch[0] = s_.prefetch[1];
        prefetchBusFault_[0] = prefetchBusFault_[1];
        prefetchBusFaultAddress_[0] = prefetchBusFaultAddress_[1];
        prefetchBusFaultCode_[0] = prefetchBusFaultCode_[1];
        s_.addressErrorOnInstruction = true;
        s_.prefetch[1] = prefetchWord(1, s_.pc + 4);
        s_.addressErrorOnInstruction = false;
        s_.pc += 2;
        // as the 68040: the first faulted word aborts
        if (wordFaulted && !s_.busError)
            noteBusError(wordFaultAddress, true, true, 2, wordFaultCode);
        return word;
    }
    s_.prefetch[0] = s_.prefetch[1];

    s_.addressErrorOnInstruction = true;
    s_.prefetch[1] = fetchInstructionWord(s_.pc + 4);
    s_.addressErrorOnInstruction = false;

    s_.pc += 2;
    return word;
}

uint16_t M68000::prefetchWord(unsigned slot, Address a) {
    prefetchBusFault_[slot] = false;
    // a fault already pending: read no further
    if (s_.busError) return 0;
    const uint16_t word = fetchInstructionWord(a);
    if (s_.busError) {
        prefetchBusFault_[slot] = true;
        prefetchBusFaultAddress_[slot] = s_.busErrorAddress;
        prefetchBusFaultCode_[slot] = s_.busErrorFunctionCode;
        s_.busError = false;
        return 0;
    }
    return word;
}

void M68000::prefetch040(unsigned slot, Address a) {
    // odd prefetch: address error, no bus cycle (8.2.2)
    prefetchFaulted040_[slot] = false;
    if ((a & 1u) != 0u) {
        if (!s_.addressError) {
            s_.addressError = true;
            s_.addressErrorAddress = a;
        }
        s_.prefetch[slot] = 0;
        return;
    }
    // a word already in the cache line register, as fetch040 would give it
    if (halfLine040_.valid && halfLine040_.logical == (a & ~Address(7)) &&
        halfLine040_.supervisor == supervisor()) {
        fetchFault040_ = false;
        s_.prefetch[slot] = halfLine040_.word(a);
        return;
    }
    s_.prefetch[slot] = fetch040(a);
    if (fetchFault040_) {
        prefetchFaulted040_[slot] = true;
        prefetchFaultAddress040_[slot] = fetchFaultAddress040_;
        prefetchFaultAtc040_[slot] = fetchFaultAtc040_;
    }
}

void M68000::refillPrefetch() {
    if (model_ == Model::Mc68040) {
        prefetch040(0, s_.pc);
        if (!s_.addressError) prefetch040(1, s_.pc + 2);
        return;
    }
    s_.addressErrorOnInstruction = true;
    if (mc68020Family()) {
        s_.prefetch[0] = prefetchWord(0, s_.pc);
        if (!s_.addressError)
            s_.prefetch[1] = prefetchWord(1, s_.pc + 2);
        else
            prefetchBusFault_[1] = false;
        s_.addressErrorOnInstruction = false;
        return;
    }
    s_.prefetch[0] = fetchInstructionWord(s_.pc);
    // an odd target faults on the first word
    if (!s_.addressError)
        s_.prefetch[1] = fetchInstructionWord(s_.pc + 2);
    s_.addressErrorOnInstruction = false;
}

void M68000::jumpTo(Address target) {
    s_.pc = target;
    refillPrefetch();
}

uint32_t M68000::fetchLong() {
    const uint32_t hi = fetchWord();
    const uint32_t lo = fetchWord();
    return (hi << 16) | lo;
}

M68000::Operand M68000::resolve(unsigned modeField, unsigned regField, Size size) {
    Operand op;
    op.mode = decodeEaMode(modeField, regField);
    op.reg = regField;

    switch (op.mode) {
        case EaMode::DataRegister:
        case EaMode::AddressRegister:
            break;

        case EaMode::Indirect:
            op.address = s_.a[regField];
            break;

        case EaMode::PostIncrement: {
            op.address = s_.a[regField];
            // byte accesses through A7 step by two
            const uint32_t delta =
                (size == Size::Byte && regField == 7) ? 2u
                                                      : static_cast<uint32_t>(size);
            s_.a[regField] += delta;
            break;
        }

        case EaMode::PreDecrement: {
            const uint32_t delta =
                (size == Size::Byte && regField == 7) ? 2u
                                                      : static_cast<uint32_t>(size);
            s_.a[regField] -= delta;
            op.address = s_.a[regField];
            break;
        }

        case EaMode::Displacement: {
            const int16_t d = static_cast<int16_t>(fetchWord());
            op.address = s_.a[regField] + static_cast<uint32_t>(static_cast<int32_t>(d));
            break;
        }

        case EaMode::Indexed:
            op.address = indexedAddress(s_.a[regField]);
            noteIndexRow040(false);
            break;

        case EaMode::AbsoluteShort:
            // sign-extended
            op.address = static_cast<uint32_t>(
                static_cast<int32_t>(static_cast<int16_t>(fetchWord())));
            break;

        case EaMode::AbsoluteLong:
            op.address = fetchLong();
            break;

        case EaMode::PcDisplacement: {
            // base: the extension word's address
            const Address base = s_.pc;
            const int16_t d = static_cast<int16_t>(fetchWord());
            op.address = base + static_cast<uint32_t>(static_cast<int32_t>(d));
            break;
        }

        case EaMode::PcIndexed:
            // base: the extension word's address
            op.address = indexedAddress(s_.pc);
            noteIndexRow040(true);
            break;

        case EaMode::Immediate:
            // byte immediates fill a word's low half
            op.immediate = (size == Size::Long) ? fetchLong()
                                                : truncate(fetchWord(), size);
            break;

        case EaMode::Invalid:
            break;
    }
    return op;
}

uint32_t M68000::readOperand(const Operand& op, Size size) {
    switch (op.mode) {
        case EaMode::DataRegister:    return truncate(s_.d[op.reg], size);
        case EaMode::AddressRegister: return truncate(s_.a[op.reg], size);
        case EaMode::Immediate:       return op.immediate;
        case EaMode::Invalid:         return 0;
        default:                      return readMemory(op.address, size);
    }
}

void M68000::writeOperand(const Operand& op, Size size, uint32_t value) {
    switch (op.mode) {
        case EaMode::DataRegister: {
            // byte and word writes keep the rest
            const uint32_t keep = (size == Size::Long) ? 0u
                                : (size == Size::Word) ? 0xFFFF0000u
                                                       : 0xFFFFFF00u;
            s_.d[op.reg] = (s_.d[op.reg] & keep) | truncate(value, size);
            break;
        }
        case EaMode::AddressRegister:
            // address registers: full width, sign-extended
            s_.a[op.reg] = static_cast<uint32_t>(signExtend(value, size));
            break;
        case EaMode::Immediate:
        case EaMode::Invalid:
            break;
        default:
            writeMemory(op.address, size, value);
            break;
    }
}

void M68000::setLogicalFlags(uint32_t value, Size size) {
    // MOVE: N, Z set; V, C clear; X kept
    const uint32_t v = truncate(value, size);
    const uint32_t signBit = (size == Size::Byte)   ? 0x80u
                           : (size == Size::Word)   ? 0x8000u
                                                    : 0x80000000u;
    uint16_t ccr = s_.sr & static_cast<uint16_t>(~(sr::kNegative | sr::kZero |
                                                   sr::kOverflow | sr::kCarry));
    if (v & signBit) ccr |= sr::kNegative;
    if (v == 0) ccr |= sr::kZero;
    s_.sr = ccr;
}

unsigned M68000::executeMove(uint16_t opcode) {
    bool sizeOk = false;
    const Size size = decodeMoveSize((opcode >> 12) & 3u, &sizeOk);
    if (!sizeOk) return 0;

    const unsigned srcMode = (opcode >> 3) & 7u;
    const unsigned srcReg = opcode & 7u;
    const unsigned dstMode = (opcode >> 6) & 7u;
    const unsigned dstReg = (opcode >> 9) & 7u;

    // source extension words come first
    const Operand src = resolve(srcMode, srcReg, size);
    const uint32_t value = readOperand(src, size);
    if (faulted()) return 0;

    const Operand dst = resolve(dstMode, dstReg, size);
    const bool isMovea = (dst.mode == EaMode::AddressRegister);

    writeOperand(dst, size, value);

    // MOVEA leaves the flags
    if (!isMovea) setLogicalFlags(value, size);

    return moveTableCycles(size, src.mode, dst.mode);
}

unsigned M68000::moveTableCycles(Size size, EaMode src, EaMode dst) {
    const int si = sourceIndex(src);
    const int di = destIndex(dst);
    if (si < 0 || di < 0) return 0;
    return (size == Size::Long) ? kMoveLong[si][di] : kMoveByteWord[si][di];
}

unsigned M68000::executeMoveq(uint16_t opcode) {
    // MOVEQ: sign-extended byte to Dn
    const unsigned reg = (opcode >> 9) & 7u;
    const int32_t value = static_cast<int8_t>(opcode & 0xFFu);
    s_.d[reg] = static_cast<uint32_t>(value);
    setLogicalFlags(static_cast<uint32_t>(value), Size::Long);
    return 4;  // MC68000UM table 8-5
}

// --- condition codes ---

void M68000::setAddFlags(uint32_t src, uint32_t dst, uint32_t result, Size size) {
    // ADD flags (M68000PRM)
    const uint32_t signBit = (size == Size::Byte)   ? 0x80u
                           : (size == Size::Word)   ? 0x8000u
                                                    : 0x80000000u;
    const uint32_t a = truncate(src, size);
    const uint32_t b = truncate(dst, size);
    const uint32_t r = truncate(result, size);

    const bool carry = ((a & b) | ((a | b) & ~r)) & signBit;
    const bool overflow = ((a ^ r) & (b ^ r)) & signBit;

    uint16_t ccr = s_.sr & static_cast<uint16_t>(
        ~(sr::kExtend | sr::kNegative | sr::kZero | sr::kOverflow | sr::kCarry));
    if (r & signBit) ccr |= sr::kNegative;
    if (r == 0) ccr |= sr::kZero;
    if (overflow) ccr |= sr::kOverflow;
    if (carry) ccr |= static_cast<uint16_t>(sr::kCarry | sr::kExtend);
    s_.sr = ccr;
}

void M68000::setSubFlags(uint32_t src, uint32_t dst, uint32_t result, Size size,
                         bool affectX) {
    // SUB flags; CMP leaves X
    const uint32_t signBit = (size == Size::Byte)   ? 0x80u
                           : (size == Size::Word)   ? 0x8000u
                                                    : 0x80000000u;
    const uint32_t a = truncate(src, size);
    const uint32_t b = truncate(dst, size);
    const uint32_t r = truncate(result, size);

    const bool borrow = ((a & ~b) | ((a | ~b) & r)) & signBit;
    const bool overflow = ((b ^ a) & (b ^ r)) & signBit;

    uint16_t clear = sr::kNegative | sr::kZero | sr::kOverflow | sr::kCarry;
    if (affectX) clear |= sr::kExtend;
    uint16_t ccr = s_.sr & static_cast<uint16_t>(~clear);

    if (r & signBit) ccr |= sr::kNegative;
    if (r == 0) ccr |= sr::kZero;
    if (overflow) ccr |= sr::kOverflow;
    if (borrow) {
        ccr |= sr::kCarry;
        if (affectX) ccr |= sr::kExtend;
    }
    s_.sr = ccr;
}

uint32_t M68000::applyAlu(AluOp op, uint32_t src, uint32_t dst, Size size) {
    const uint32_t a = truncate(src, size);
    const uint32_t b = truncate(dst, size);
    switch (op) {
        case AluOp::Or:  { const uint32_t r = b | a; setLogicalFlags(r, size); return r; }
        case AluOp::And: { const uint32_t r = b & a; setLogicalFlags(r, size); return r; }
        case AluOp::Eor: { const uint32_t r = b ^ a; setLogicalFlags(r, size); return r; }
        case AluOp::Add: { const uint32_t r = b + a; setAddFlags(a, b, r, size); return r; }
        case AluOp::Sub: { const uint32_t r = b - a; setSubFlags(a, b, r, size, true); return r; }
        case AluOp::Cmp: { const uint32_t r = b - a; setSubFlags(a, b, r, size, false); return b; }
    }
    return b;
}

// --- standard alu (lines 8-d) ---

unsigned M68000::executeStandardAlu(uint16_t opcode) {
    const unsigned line = (opcode >> 12) & 0xFu;
    const unsigned reg = (opcode >> 9) & 7u;
    const unsigned opmode = (opcode >> 6) & 7u;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    AluOp op;
    switch (line) {
        case 0x8: op = AluOp::Or;  break;
        case 0x9: op = AluOp::Sub; break;
        case 0xB: op = AluOp::Cmp; break;   // shares the line with EOR
        case 0xC: op = AluOp::And; break;
        case 0xD: op = AluOp::Add; break;
        default: return 0;
    }

    // ADDA, SUBA, CMPA; not DIVx/MULx
    if (opmode == 3 || opmode == 7) {
        if (line == 0x8 || line == 0xC) return 0;
        const Size size = (opmode == 3) ? Size::Word : Size::Long;
        const Operand src = resolve(eaMode, eaReg, size);
        const uint32_t value =
            static_cast<uint32_t>(signExtend(readOperand(src, size), size));
        if (faulted()) return 0;

        if (op == AluOp::Cmp) {
            // CMPA compares full width
            setSubFlags(value, s_.a[reg], s_.a[reg] - value, Size::Long, false);
            return 6 + eaTime(src.mode, size);  // table 8-4
        }
        s_.a[reg] = (op == AluOp::Add) ? s_.a[reg] + value : s_.a[reg] - value;
        // ADDA and SUBA leave the flags
        if (size == Size::Word) return 8 + eaTime(src.mode, size);
        return (isRegisterDirectOrImmediate(src.mode) ? 8u : 6u) +
               eaTime(src.mode, size);
    }

    bool sizeOk = false;
    const Size size = decodeStandardSize(opmode & 3u, &sizeOk);
    if (!sizeOk) return 0;
    const bool toMemory = (opmode & 4u) != 0;

    // encodings that are other instructions
    if (toMemory) {
        if (line == 0xD || line == 0x9) {
            if (eaMode == 0 || eaMode == 1) return 0;                  // ADDX/SUBX
        } else if (line == 0xC) {
            if (opmode == 4 && (eaMode == 0 || eaMode == 1)) return 0; // ABCD
            if (opmode == 5 && (eaMode == 0 || eaMode == 1)) return 0; // EXG
            if (opmode == 6 && eaMode == 1) return 0;                  // EXG Dn,An
        } else if (line == 0x8) {
            if (opmode == 4 && (eaMode == 0 || eaMode == 1)) return 0; // SBCD
        } else if (line == 0xB) {
            if (eaMode == 1) return 0;                                 // CMPM
        }
    }

    // line b: CMP, or EOR to memory
    if (line == 0xB && toMemory) op = AluOp::Eor;

    if (!toMemory) {
        const Operand src = resolve(eaMode, eaReg, size);
        const uint32_t value = readOperand(src, size);
        if (faulted()) return 0;

        const uint32_t result = applyAlu(op, value, s_.d[reg], size);
        if (op != AluOp::Cmp) {
            const uint32_t keep = (size == Size::Long) ? 0u
                                : (size == Size::Word) ? 0xFFFF0000u
                                                       : 0xFFFFFF00u;
            s_.d[reg] = (s_.d[reg] & keep) | truncate(result, size);
        }

        // table 8-4, op <ea>,Dn
        if (op == AluOp::Cmp)
            return 4 + (size == Size::Long ? 2u : 0u) + eaTime(src.mode, size);
        if (size != Size::Long) return 4 + eaTime(src.mode, size);
        return (isRegisterDirectOrImmediate(src.mode) ? 8u : 6u) +
               eaTime(src.mode, size);
    }

    const Operand dst = resolve(eaMode, eaReg, size);
    const uint32_t value = readOperand(dst, size);
    if (faulted()) return 0;

    const uint32_t result = applyAlu(op, s_.d[reg], value, size);
    writeOperand(dst, size, result);
    if (faulted()) return 0;

    // table 8-4, op Dn,<M>; EOR to Dn has no memory cycle
    if (op == AluOp::Eor && dst.mode == EaMode::DataRegister)
        return (size == Size::Long) ? 8u : 4u;
    return (size == Size::Long ? 12u : 8u) + eaTime(dst.mode, size);
}

// --- addq / subq (line 5) ---

unsigned M68000::executeAddqSubq(uint16_t opcode) {
    const unsigned dataField = (opcode >> 9) & 7u;
    const uint32_t data = (dataField == 0) ? 8u : dataField;  // zero encodes eight
    const bool isSub = (opcode & 0x0100u) != 0;
    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;

    bool sizeOk = false;
    const Size size = decodeStandardSize((opcode >> 6) & 3u, &sizeOk);
    if (!sizeOk) return 0;   // size field 11 is Scc / DBcc, not ADDQ/SUBQ

    const Operand dst = resolve(eaMode, eaReg, size);

    if (dst.mode == EaMode::AddressRegister) {
        // to An: word and long, flags kept
        if (size == Size::Byte) return 0;
        s_.a[eaReg] = isSub ? s_.a[eaReg] - data : s_.a[eaReg] + data;
        // MC68000UM table 8-5; ADDQ and SUBQ differ for byte/word
        // the manual outranks SingleStepTests
        if (size == Size::Long) return 8;
        return isSub ? 8u : 4u;
    }

    const uint32_t value = readOperand(dst, size);
    if (faulted()) return 0;

    const uint32_t result =
        applyAlu(isSub ? AluOp::Sub : AluOp::Add, data, value, size);
    writeOperand(dst, size, result);
    if (faulted()) return 0;

    if (dst.mode == EaMode::DataRegister) return (size == Size::Long) ? 8u : 4u;
    return (size == Size::Long ? 12u : 8u) + eaTime(dst.mode, size);
}

// --- immediate (line 0) ---

unsigned M68000::executeImmediate(uint16_t opcode) {
    // bit 8 set: bit operations or MOVEP
    if (opcode & 0x0100u) return 0;

    AluOp op;
    switch ((opcode >> 9) & 7u) {
        case 0: op = AluOp::Or;  break;
        case 1: op = AluOp::And; break;
        case 2: op = AluOp::Sub; break;
        case 3: op = AluOp::Add; break;
        case 5: op = AluOp::Eor; break;
        case 6: op = AluOp::Cmp; break;
        default: return 0;   // 4 is static bit operations, 7 is MOVES (68010+)
    }

    bool sizeOk = false;
    const Size size = decodeStandardSize((opcode >> 6) & 3u, &sizeOk);
    if (!sizeOk) return 0;

    const unsigned eaMode = (opcode >> 3) & 7u;
    const unsigned eaReg = opcode & 7u;
    // to CCR or SR: handled elsewhere
    if (eaMode == 7 && eaReg == 4) return 0;

    const Operand imm = resolve(7, 4, size);   // #<data>
    const uint32_t value = imm.immediate;

    const Operand dst = resolve(eaMode, eaReg, size);
    const uint32_t dstValue = readOperand(dst, size);
    if (faulted()) return 0;

    const uint32_t result = applyAlu(op, value, dstValue, size);
    if (op != AluOp::Cmp) {
        writeOperand(dst, size, result);
        if (faulted()) return 0;
    }

    // MC68000UM table 8-5; the rows differ
    const bool toDataRegister = (dst.mode == EaMode::DataRegister);
    const bool isLong = (size == Size::Long);
    unsigned base;
    if (op == AluOp::Cmp) {
        base = toDataRegister ? (isLong ? 14u : 8u) : (isLong ? 12u : 8u);
    } else if (toDataRegister) {
        base = isLong ? ((op == AluOp::And) ? 14u : 16u) : 8u;
    } else {
        base = isLong ? 20u : 12u;
    }
    return base + (toDataRegister ? 0u : eaTime(dst.mode, size));
}

unsigned M68000::takePendingAddressError() {
    if (model_ == Model::Mc68040)
        return raiseAddressError040(s_.addressErrorAddress);
    // the instruction aborts; the group 0 frame follows
    return raiseAddressError(s_.addressErrorAddress,
                             s_.addressErrorCapturedRead,
                             s_.addressErrorCapturedInstruction);
}

unsigned M68000::finish(unsigned cycles) {
    // a 68020 or 68030 is charged its own times
    // zero stays zero: an unknown instruction
    if (model_ == Model::Mc68040 && cycles != 0 && !s_.addressError &&
        !s_.busError && !s_.halted) {
        cycles = pipeline040();
    } else if (model_ == Model::Mc68030 && cycles != 0 && !s_.addressError &&
        !s_.busError && !s_.halted) {
        // MC68030UM equation (11-1): head overlaps tail
        const Timing030 t = mc68030Timing();
        if (t.cc != 0) {
            const unsigned overlap = t.head < previousTail_ ? t.head
                                                            : previousTail_;
            cycles = t.cc > overlap ? t.cc - overlap : 0u;
            previousTail_ = t.tail;
        } else if (!exceptionTaken_) {
            // not in the 68030 tables: the 68020's, counted
            const unsigned mc68020 = mc68020CacheCaseCycles();
            if (mc68020 != 0) {
                ++untimed030_;
                cycles = mc68020;
            }
            previousTail_ = 0;
        }
    } else if (mc68020Family() && cycles != 0 && !s_.addressError &&
        !s_.busError && !s_.halted) {
        const unsigned mc68020 = mc68020CacheCaseCycles();
        if (mc68020 != 0) cycles = mc68020;
    }
    // plus the board's wait states and fetch cycles
    // a 68030 bus cycle is two clocks (11.3.1)
    if (model_ != Model::Mc68040)
        cycles += (model_ == Model::Mc68030 ? 2u : 3u) * instructionFetchCycles_;
    // and its wait for a 68881/68882 still executing
    cycles += coprocessorWaitClocks_;
    // a table search's own time (11.7)
    if (mmu_) cycles += mmu_->takeTableSearchCycles();
    if (pmmu_) cycles += pmmu_->takeTableSearchCycles();
    cycles += machine_.takeWaitStates();
    if (s_.addressError && !s_.halted) {
        // 68040: an access error before an address error
        if (model_ == Model::Mc68040 && (s_.busError || writeFaultPending040_))
            return stackAccessError040();
        return takePendingAddressError();
    }
    // a 68040 posted write that faulted
    if (model_ == Model::Mc68040 && writeFaultPending040_ && !s_.halted &&
        !s_.busError)
        return stackAccessError040();
    // a bus error aborts the instruction
    if (s_.busError && !s_.halted)
        return raiseBusError(s_.busErrorAddress, s_.busErrorRead,
                             s_.busErrorOnInstruction);
    if (!s_.tracingThisInstruction || s_.halted) return cycles;

    // trace after the instruction (MC68000UM 6.3.8)
    s_.tracingThisInstruction = false;
    return cycles + raiseFormatTwo(vec::kTrace);
}

unsigned M68000::step() { return stepHere(); }

// step's body, inlined into the burst loop
[[gnu::always_inline]] inline unsigned M68000::stepHere() {
    if (s_.halted || resetHeld_) return 0;
    // wait states during the step
    struct Active {
        Machine& m;
        explicit Active(Machine& machine) : m(machine) { m.setProcessorActive(true); }
        ~Active() { m.setProcessorActive(false); }
    } active{machine_};

    // interrupts between instructions (6.3.2)
    if (s_.interruptLevel != 0 && interruptPending()) return takeInterrupt();
    if (s_.stopped) return 0;

    // T sampled before the instruction runs
    s_.tracingThisInstruction = (s_.sr & sr::kTrace) != 0;
    return executeOneInstruction();
}

M68000::Burst M68000::runBurst(unsigned long long most, Tick ticksPerCycle, Tick until) {
    Scheduler& s = machine_.scheduler();
    const Tick io = machine_.lastIoAccess();
    Burst b;
    const FastHandler040* const fast =
        model_ == Model::Mc68040 && !mmu_ && !pmmu_ ? fastHandlers040() : nullptr;
    while (b.steps < most && s.now() < until) {
        unsigned cycles = 0;
        // nothing pending and a handler of its own: executeOneInstruction's steps for that case
        const FastHandler040 h = fast && !(s_.halted | resetHeld_ | s_.stopped | s_.addressError | s_.busError |
                                           fixup_.armed | prefetchFaulted040_[0]) &&
                                         !(s_.sr & sr::kTrace) && (s_.interruptLevel == 0 || !interruptPending())
                                     ? fast[s_.prefetch[0]] : nullptr;
        if (h) {
            machine_.setProcessorActive(true);
            machine_.takeWaitStates();
            instructionFetchCycles_ = 0;
            coprocessorWaitClocks_ = 0;
            s_.tracingThisInstruction = false;
            s_.instructionStart = s_.pc;
            writeFaultPending040_ = false;
            if (faultedWrite040_.valid) faultedWrite040_ = {};
            if (laterWrite040_.valid) laterWrite040_ = {};
            movem040_ = false;
            locked040_ = false;
            eaRowCount040_ = 0;
            fpuHalfClocks040_ = 0;
            pushesAtStart040_ = pushes040_;
            preInstruction_.d = s_.d;
            preInstruction_.a = s_.a;
            preInstruction_.sr = s_.sr;
            preInstruction_.pc = s_.pc;
            const uint16_t opcode = fetchWord();
            s_.instructionRegister = opcode;
            s_.secondWord = s_.prefetch[0];
            dataReadHits_ = 0;
            dataReadMisses_ = 0;
            exceptionTaken_ = false;
            cycles = faulted() ? 0 : h(*this, opcode);
            if (cycles != 0 && !faulted() && !writeFaultPending040_)
                cycles = pipeline040() + coprocessorWaitClocks_ + machine_.takeWaitStates();
            else
                cycles = finish(cycles);
            machine_.setProcessorActive(false);
        } else {
            cycles = stepHere();
        }
        ++b.steps;
        b.lastCycles = cycles;
        const Tick next = s.now() + Tick(cycles) * ticksPerCycle;
        // the same test runUntil makes: anything due runs, then the host looks
        const bool due = s.nextEventTime() <= next;
        s.runUntil(next);
        if (due || cycles == 0 || s_.halted || machine_.lastIoAccess() != io) break;
    }
    return b;
}

unsigned M68000::executeOneInstruction() {
    if (s_.halted) return 0;

    // wait states before this instruction are not its own
    machine_.takeWaitStates();
    instructionFetchCycles_ = 0;
    coprocessorWaitClocks_ = 0;

    s_.instructionStart = s_.pc;
    if (model_ == Model::Mc68040) {
        writeFaultPending040_ = false;
        // an invalid write-back is always all zero
        if (faultedWrite040_.valid) faultedWrite040_ = {};
        if (laterWrite040_.valid) laterWrite040_ = {};
        movem040_ = false;
        locked040_ = false;
        eaRowCount040_ = 0;
        fpuHalfClocks040_ = 0;
        pushesAtStart040_ = pushes040_;
    }
    // an RTE repair lasts one instruction
    if (fixup_.armed) {
        if (fixupFresh_) fixupFresh_ = false;
        else fixup_.armed = false;
    }
    // 68020: snapshot to rerun after a fault
    if (mc68020Family()) {
        preInstruction_.d = s_.d;
        preInstruction_.a = s_.a;
        preInstruction_.sr = s_.sr;
        preInstruction_.pc = s_.pc;
    }
    uint16_t opcode = fetchWord();
    s_.instructionRegister = opcode;
    s_.secondWord = s_.prefetch[0];
    dataReadHits_ = 0;
    dataReadMisses_ = 0;
    exceptionTaken_ = false;
    if (s_.halted) return 0;
    if (s_.addressError) return takePendingAddressError();
    if (s_.busError && !s_.halted)
        return raiseBusError(s_.busErrorAddress, s_.busErrorRead,
                             s_.busErrorOnInstruction);

    // BKPT's acknowledge cycle: a paged mmu may answer with an opcode to
    // run in its place, else bus error makes it illegal (MC68851UM 8.1)
    while ((opcode & 0xFFF8u) == kBkptOpcode && pmmu_) {
        ++instructionFetchCycles_;   // one word read on the bus
        const std::optional<uint16_t> replacement = pmmu_->breakpointAcknowledge(opcode & 7u);
        if (!replacement) break;
        opcode = *replacement;
        s_.instructionRegister = opcode;
    }

    // the mc68040's predecoded handlers, where an opcode has one
    if (model_ == Model::Mc68040) {
        static const FastHandler040* const fast = fastHandlers040();
        if (const FastHandler040 h = fast[opcode]) {
            const unsigned cycles = h(*this, opcode);
            // nothing faulted or traced: what finish does then, in place
            if (cycles != 0 && !faulted() && !writeFaultPending040_ &&
                !s_.tracingThisInstruction && !mmu_ && !pmmu_) {
                const unsigned timed = pipeline040() + coprocessorWaitClocks_;
                return timed + machine_.takeWaitStates();
            }
            return finish(cycles);
        }
    }

    const unsigned line = (opcode >> 12) & 0xFu;

    // MOVE and MOVEA: lines 1-3
    if (line == 1 || line == 2 || line == 3) return finish(executeMove(opcode));

    // MOVEQ: line 7, bit 8 clear
    if (line == 7 && (opcode & 0x0100u) == 0) return finish(executeMoveq(opcode));

    // line 0: immediate alu and bit operations
    if (line == 0) {
        // MOVEP: bit 8 with mode 001
        if ((opcode & 0x0100u) && ((opcode >> 3) & 7u) == 1u)
            return finish(executeMovep(opcode));
        if (opcode & 0x0100u) return finish(executeBitOperation(opcode, true));
        if ((opcode & 0xFF00u) == 0x0800u)
            return finish(executeBitOperation(opcode, false));

        // to CCR and SR
        if (((opcode >> 3) & 7u) == 7u && (opcode & 7u) == 4u) {
            const unsigned op = (opcode >> 9) & 7u;
            if (op == 0 || op == 1 || op == 5)
                return finish(executeImmediateToStatus(opcode, op));
        }
        // MOVES: 0000 1110, size 00-10
        if ((opcode & 0xFF00u) == 0x0E00u && (opcode & 0x00C0u) != 0x00C0u &&
            hasControlRegisters())
            return finish(executeMoves(opcode));
        // RTM (Dn, An) and CALLM: the 68020's 0000 0110 11 slot; not the 68030's
        if ((opcode & 0xFFC0u) == 0x06C0u && model_ == Model::Mc68020)
            return finish((opcode & 0x0030u) == 0u ? executeRtm(opcode) : executeCallm(opcode));
        // CAS and CAS2: the size-11 slots
        if ((opcode & 0xF9C0u) == 0x08C0u && (opcode & 0x0600u) != 0u &&
            mc68020Family())
            return finish(executeCas(opcode));
        // CHK2 and CMP2: size 00-10 with bits 7-6 set (11 is CALLM/RTM)
        if ((opcode & 0xF9C0u) == 0x00C0u && (opcode & 0x0600u) != 0x0600u &&
            mc68020Family())
            return finish(executeChk2Cmp2(opcode));
        // a declined encoding is counted, not a no-op
        const unsigned immediate = executeImmediate(opcode);
        if (immediate != 0 || faulted()) return finish(immediate);
    }

    // line 4: single operand, JMP, JSR, LEA and others
    if (line == 4) {
        // a decline falls through
        unsigned single = 0;
        switch (opcode & 0xFF00u) {
            case 0x4000: single = executeSingleOperand(opcode, 0); break;  // NEGX
            case 0x4200: single = executeSingleOperand(opcode, 1); break;  // CLR
            case 0x4400: single = executeSingleOperand(opcode, 2); break;  // NEG
            case 0x4600: single = executeSingleOperand(opcode, 3); break;  // NOT
            case 0x4A00: single = executeSingleOperand(opcode, 4); break;  // TST
            default: break;
        }
        // a fault is an answer too
        if (single != 0 || faulted()) return finish(single);

        // CHK: word (11) and 68020 long (10)
        if ((opcode & 0xF140u) == 0x4100u &&
            ((opcode >> 7) & 3u) >= 2u)
            return finish(executeChk(opcode));

        // LINK.L An,#d32, inside NBCD's pattern (68020 on)
        if ((opcode & 0xFFF8u) == 0x4808u && hasControlRegisters()) {
            const unsigned reg = opcode & 7u;
            const uint32_t displacement = fetchLong();
            if (faulted()) return finish(0);
            // SP - 4, An to (SP), SP to An, SP + d
            pushLong(s_.a[reg]);
            if (faulted()) return finish(0);
            s_.a[reg] = s_.a[7];
            s_.a[7] += displacement;
            return finish(20);   // the 68020/68030 tables give their own
        }

        // NBCD <ea> is 0100 1000 00 mmmnnn.
        if ((opcode & 0xFFC0u) == 0x4800u) return finish(executeBcd(opcode, 2));

        // EXT and SWAP before MOVEM
        const unsigned misc = executeMiscellaneous(opcode);
        if (misc != 0 || faulted()) return finish(misc);

        if ((opcode & 0xFB80u) == 0x4880u) return finish(executeMovem(opcode));

        return finish(executeLineFour(opcode));
    }

    // line e: shifts and rotates
    if (line == 0xE) {
        // 68020 bit fields: 1110 1ooo 11
        if ((opcode & 0xF8C0u) == 0xE8C0u)
            return finish(executeBitField(opcode));
        return finish(executeShift(opcode));
    }

    // line 5: ADDQ/SUBQ, or DBcc/Scc
    if (line == 5) {
        if (((opcode >> 6) & 3u) == 3u) return finish(executeDbccScc(opcode));
        return finish(executeAddqSubq(opcode));
    }

    // line 6: branches
    if (line == 6) return finish(executeBranch(opcode));

    // the standard alu; EXG declined by AND
    if (line == 0xC) {
        const unsigned exg = executeExg(opcode);
        if (exg != 0 || faulted()) return finish(exg);
    }

    // ADDX, SUBX, CMPM, MULx ahead of the alu group
    if (line == 0xD || line == 0x9) {
        const unsigned opmode = (opcode >> 6) & 7u;
        const unsigned eaMode = (opcode >> 3) & 7u;
        if (opmode >= 4 && opmode <= 6 && (eaMode == 0 || eaMode == 1))
            return finish(executeExtendedArithmetic(opcode, line == 0x9));
    }
    if (line == 0xB) {
        const unsigned opmode = (opcode >> 6) & 7u;
        if (opmode >= 4 && opmode <= 6 && ((opcode >> 3) & 7u) == 1u)
            return finish(executeCmpm(opcode));
    }
    if (line == 0xC) {
        const unsigned opmode = (opcode >> 6) & 7u;
        const unsigned eaMode = (opcode >> 3) & 7u;
        if (opmode == 3) return finish(executeMultiply(opcode, false));  // MULU
        if (opmode == 7) return finish(executeMultiply(opcode, true));   // MULS
        // ABCD is line C opmode 4 with an EA mode of 000 or 001.
        if (opmode == 4 && (eaMode == 0 || eaMode == 1))
            return finish(executeBcd(opcode, 0));
    }
    if (line == 0x8) {
        const unsigned opmode = (opcode >> 6) & 7u;
        const unsigned eaMode = (opcode >> 3) & 7u;
        if (opmode == 3) return finish(executeDivide(opcode, false));    // DIVU
        if (opmode == 7) return finish(executeDivide(opcode, true));     // DIVS
        // SBCD is line 8 opmode 4 with an EA mode of 000 or 001.
        if (opmode == 4 && (eaMode == 0 || eaMode == 1))
            return finish(executeBcd(opcode, 1));
    }

    if (line == 8 || line == 9 || line == 0xB || line == 0xC || line == 0xD)
        return finish(executeStandardAlu(opcode));

    // lines a and f: emulator traps
    if (line == 0xA) {
        if (trapObserver_) trapObserver_(opcode, s_.instructionStart);
        return raiseException(vec::kLineA, true);
    }
    if (line == 0xF)
        return finish(model_ == Model::Mc68040 ? executeLineF040(opcode)
                                               : executeLineF(opcode));

    // unimplemented: zero cycles, and counted
    if (unimplemented_.empty()) firstUnimplementedAt_ = s_.instructionStart;
    ++unimplemented_[opcode];
    return 0;
}

}  // namespace happymac
