// hfs_decompress.hpp - compressed resources, unpacked by the system file's own 'dcmp'
// references: Apple's System 7 Resource Manager source (DecompressorPatch.a, GreggyBitsDefProc.a,
//             Decompression.a)

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace happymac::hfs {

// a resource whose attribute and signature say it is compressed
inline constexpr uint8_t kResourceCompressed = 0x01;  // attribute bit 0, on disk
inline constexpr uint32_t kCompressedSignature = 0xA89F6572;

// the 'dcmp' resources of a system file; only that file may supply them
// (the startup code allows decompressors in the system map alone)
class Decompressors {
public:
    void add(int16_t id, std::vector<uint8_t> code) { code_.emplace(id, std::move(code)); }
    bool empty() const { return code_.empty(); }

    // the resource as stored (from its signature on), unpacked; nullopt when
    // no decompressor here can, as the resource manager returns no handle
    std::optional<std::vector<uint8_t>> unpack(const std::vector<uint8_t>& stored) const;

    // every system file read so far, for a volume without one
    static Decompressors& seen();

private:
    std::map<int16_t, std::vector<uint8_t>> code_;
};

bool isCompressed(uint8_t attributes, const std::vector<uint8_t>& stored);

}  // namespace happymac::hfs
