// hfs_decompress.cpp - compressed resources, unpacked by the system file's own 'dcmp'
// references: Apple's System 7 Resource Manager source (DecompressorPatch.a, GreggyBitsDefProc.a,
//             Decompression.a)

#include "happymac/hfs/hfs_decompress.hpp"

#include <algorithm>
#include <cstring>

#include "happymac/core/memory.hpp"
#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/machines/machine.hpp"

namespace happymac::hfs {

namespace {

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// --- the extended resource header (Decompression.a) ---

constexpr size_t kHeaderLengthAt = 4;
constexpr size_t kHeaderVersionAt = 6;
constexpr size_t kActualSizeAt = 8;
// donn's header, version 8
constexpr uint8_t kDonnVersion = 8;
constexpr size_t kVarTableRatioAt = 12;
constexpr size_t kOverRunAt = 13;
constexpr size_t kDecompressIdAt = 14;
constexpr size_t kTableIdAt = 16;
// the general header, version 9
constexpr uint8_t kDefProcVersion = 9;
constexpr size_t kDefProcIdAt = 12;
constexpr size_t kSlopAt = 14;
constexpr size_t kByteTableSizeAt = 16;
constexpr size_t kCompressFlagsAt = 17;
// both: the packed data follows 18 bytes in
constexpr size_t kCompressedDataAt = 18;

// greggybits, 'dcmp' 2: bytes for words through a 256-word table
constexpr int16_t kGreggyBits = 2;
constexpr uint8_t kByteTableSaved = 0x01;
constexpr uint8_t kBitmappedData = 0x02;
// the code ends with its static table, then room for a saved one
constexpr size_t kGreggyTables = 1024;

std::optional<std::vector<uint8_t>> greggyBits(const std::vector<uint8_t>& code,
                                               const std::vector<uint8_t>& s) {
    if (code.size() < kGreggyTables + 6) return std::nullopt;
    // the saved-table room is zeros in the resource; anything else is not this layout
    if (!std::all_of(code.end() - kGreggyTables / 2, code.end(), [](uint8_t b) { return b == 0; }))
        return std::nullopt;
    const uint8_t flags = s[kCompressFlagsAt];
    const uint8_t* table = code.data() + code.size() - kGreggyTables;
    size_t at = kCompressedDataAt;
    if (flags & kByteTableSaved) {
        const size_t bytes = (size_t(s[kByteTableSizeAt]) + 1) * 2;
        if (at + bytes > s.size()) return std::nullopt;
        table = s.data() + at;
        at += bytes;
    }
    const uint32_t actual = get32(&s[kActualSizeAt]);
    std::vector<uint8_t> out;
    out.reserve(actual);
    auto next = [&](uint8_t& b) {
        if (at >= s.size()) return false;
        b = s[at++];
        return true;
    };
    auto fromTable = [&](uint8_t index) {
        out.push_back(table[index * 2]);
        out.push_back(table[index * 2 + 1]);
    };
    const uint32_t words = actual / 2;
    uint8_t b = 0, map = 0, lo = 0;
    if (!(flags & kBitmappedData)) {
        for (uint32_t i = 0; i < words; ++i) {
            if (!next(b)) return std::nullopt;
            fromTable(b);
        }
    } else {
        // runs of eight words, each after a bitmap byte: a set bit is a table index
        for (uint32_t i = 0; i < words; ++i) {
            if (i % 8 == 0 && !next(map)) return std::nullopt;
            const bool packed = map & (0x80 >> (i % 8));
            if (!next(b)) return std::nullopt;
            if (packed) fromTable(b);
            else {
                if (!next(lo)) return std::nullopt;
                out.push_back(b);
                out.push_back(lo);
            }
        }
    }
    if (actual & 1) {
        if (!next(b)) return std::nullopt;
        out.push_back(b);
    }
    return out;
}

// --- the others: apple's code itself, run on a 68000 ---

// the decompressors never call the system; this is all they are given
constexpr Address kCodeAt = 0x1000;
constexpr Address kReturnAt = 0x0800;  // nothing there: reaching it is the return
constexpr Address kFaultAt = 0x0900;   // every exception vector points here
constexpr size_t kStackBytes = 64 * 1024;
// a decompressor that runs this long is not going to finish
constexpr unsigned long long kMostSteps = 200'000'000;

Address alignUp(Address a) { return (a + 15) & ~Address(15); }

class Sandbox {
public:
    explicit Sandbox(size_t bytes)
        : machine_("dcmp", AddressDecoder::Unmapped::AcknowledgeUndriven),
          ram_("RAM", roundUp(bytes)),
          cpu_(machine_) {
        machine_.setBusClockTicks(1);
        DecodeRule r;
        r.name = "RAM";
        r.significant = 0;
        r.match = 0;
        r.select = Address(ram_.size() - 1);
        r.device = &ram_;
        machine_.decoder().addRule(r);
        for (unsigned v = 0; v < 256; ++v) put32(M68000::vectorOffset(uint8_t(v)), kFaultAt);
        cpu_.state().sr = sr::kSupervisor;
    }

    size_t size() const { return ram_.size(); }
    uint8_t* at(Address a) { return ram_.data() + a; }
    void put32(Address a, uint32_t v) {
        for (int i = 0; i < 4; ++i) ram_.data()[a + i] = uint8_t(v >> (24 - 8 * i));
    }

    // a call with these longs pushed in order; false if it never returned
    bool call(Address entry, std::initializer_list<uint32_t> arguments) {
        Address sp = Address(ram_.size() - 16);
        for (uint32_t a : arguments) put32(sp -= 4, a);
        put32(sp -= 4, kReturnAt);
        cpu_.state().a[7] = sp;
        cpu_.state().ssp = sp;
        cpu_.setProgramCounter(entry);
        for (unsigned long long n = 0; n < kMostSteps; ++n) {
            const uint32_t pc = cpu_.state().pc;
            if (pc == kReturnAt) return cpu_.state().a[7] == Address(ram_.size() - 16);
            if (pc == kFaultAt || cpu_.state().halted || cpu_.stopped()) return false;
            cpu_.step();
        }
        return false;
    }

private:
    static size_t roundUp(size_t bytes) {
        size_t n = 1 << 20;
        while (n < bytes) n <<= 1;
        return n;
    }
    Machine machine_;
    Ram ram_;
    M68000 cpu_;
};

std::optional<std::vector<uint8_t>> onTheCpu(const std::vector<uint8_t>& code,
                                             const std::vector<uint8_t>& s, bool donn) {
    const uint32_t actual = get32(&s[kActualSizeAt]);
    const uint32_t slop = donn ? s[kOverRunAt] : get16(&s[kSlopAt]);
    const uint32_t block = actual + slop;
    const size_t packed = s.size() - kCompressedDataAt;
    if (packed > block) return std::nullopt;
    // donn's variable table: a ratio of the block in 256ths, and one record
    uint32_t varBytes = 4;
    if (donn && s[kVarTableRatioAt]) varBytes += uint32_t((uint64_t(s[kVarTableRatioAt]) + 1) * block >> 8);
    const size_t headerLength = std::min<size_t>(get16(&s[kHeaderLengthAt]), s.size());

    const Address headerAt = alignUp(kCodeAt + Address(code.size()));
    const Address varAt = alignUp(headerAt + Address(headerLength));
    const Address bufferAt = alignUp(varAt + varBytes);
    const size_t need = size_t(bufferAt) + block + kStackBytes;
    if (need > (size_t(1) << 24)) return std::nullopt;  // past a 68000's 24-bit bus
    Sandbox box(need);
    std::memcpy(box.at(kCodeAt), code.data(), code.size());
    std::memcpy(box.at(headerAt), s.data(), headerLength);
    // the packed data at the end of the block, unpacked forward from its start
    std::memcpy(box.at(bufferAt + Address(block - packed)), s.data() + kCompressedDataAt, packed);
    const Address source = bufferAt + Address(block - packed);
    if (donn) {
        if (!box.call(kCodeAt, {source, bufferAt, varAt, varBytes})) return std::nullopt;
    } else {
        // an offset table: prepare, decompress, clean up (DecompressorPatch.a)
        if (code.size() < 6) return std::nullopt;
        const Address prepare = kCodeAt + get16(&code[0]);
        const Address decompress = kCodeAt + get16(&code[2]);
        const Address cleanUp = kCodeAt + get16(&code[4]);
        if (!box.call(prepare, {headerAt}) || !box.call(decompress, {source, bufferAt, headerAt}) ||
            !box.call(cleanUp, {headerAt}))
            return std::nullopt;
    }
    return std::vector<uint8_t>(box.at(bufferAt), box.at(bufferAt) + actual);
}

}  // namespace

bool isCompressed(uint8_t attributes, const std::vector<uint8_t>& stored) {
    return (attributes & kResourceCompressed) && stored.size() >= kCompressedDataAt &&
           get32(stored.data()) == kCompressedSignature;
}

std::optional<std::vector<uint8_t>> Decompressors::unpack(const std::vector<uint8_t>& s) const {
    if (s.size() < kCompressedDataAt || get32(s.data()) != kCompressedSignature) return std::nullopt;
    const uint8_t version = s[kHeaderVersionAt];
    int16_t id = 0;
    if (version == kDonnVersion) {
        // donn's decompressors use their built-in table only
        if (get16(&s[kTableIdAt]) != 0) return std::nullopt;
        id = int16_t(get16(&s[kDecompressIdAt]));
    } else if (version == kDefProcVersion) {
        id = int16_t(get16(&s[kDefProcIdAt]));
    } else {
        return std::nullopt;
    }
    auto it = code_.find(id);
    if (it == code_.end()) return std::nullopt;
    if (version == kDefProcVersion && id == kGreggyBits) return greggyBits(it->second, s);
    return onTheCpu(it->second, s, version == kDonnVersion);
}

Decompressors& Decompressors::seen() {
    static Decompressors all;
    return all;
}

}  // namespace happymac::hfs
