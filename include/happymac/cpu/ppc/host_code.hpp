// host_code.hpp - the process's buffer of generated x86-64 code, and an emitter for it
// references: Intel 64 and IA-32 Architectures Software Developer's Manual vol. 2
//             (instruction encodings); the Win64 and System V AMD64 calling conventions

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace happymac {

// one buffer a process, outside any snapshot. an epoch names what it holds: it moves when
// the buffer is emptied, and never repeats in another process
class HostCode {
public:
    // false where no host code can be made (another processor, or no executable memory)
    static bool available();
    static uint64_t epoch();
    static uint64_t clears();
    static void clear();
    // `most` bytes to write at, the buffer emptied first if it has not that many left
    static uint8_t* room(size_t most);
    // `used` of them hold code now
    static void written(uint8_t* at, size_t used);
};

// host registers by their numbers
enum HostRegister : uint8_t { kRax = 0, kRcx, kRdx, kRbx, kRsp, kRbp, kRsi, kRdi, kR8, kR9, kR10, kR11, kR12, kR13, kR14, kR15 };

struct HostAddress {
    uint8_t base = kRbx;
    int32_t offset = 0;
    int8_t index = -1;   // none
    uint8_t scale = 0;   // the index shifted left by this
};

struct HostEmitter {
    uint8_t* at;

    void byte(uint8_t b) { *at++ = b; }
    void u32(uint32_t v) {
        std::memcpy(at, &v, 4);
        at += 4;
    }
    void u64(uint64_t v) {
        std::memcpy(at, &v, 8);
        at += 8;
    }

    // an instruction with a register and a memory operand. opcode: 0x0Fxx has the escape byte;
    // bytes: the operand's size, 1 to 8, where the opcode itself does not say
    void memory(unsigned opcode, uint8_t reg, HostAddress m, unsigned bytes = 4) {
        if (bytes == 2) byte(0x66);
        const uint8_t rex = uint8_t(0x40 | (bytes == 8) << 3 | (reg >> 3) << 2 |
                                    (m.index >= 0 ? (m.index >> 3) << 1 : 0) | m.base >> 3);
        if (rex != 0x40) byte(rex);
        if (opcode > 0xFF) byte(0x0F);
        byte(uint8_t(opcode));
        const bool sib = m.index >= 0 || (m.base & 7) == 4;
        const uint8_t mode = m.offset == 0 && (m.base & 7) != 5 ? 0 : m.offset >= -128 && m.offset < 128 ? 1 : 2;
        byte(uint8_t(mode << 6 | (reg & 7) << 3 | (sib ? 4 : m.base & 7)));
        if (sib) byte(uint8_t(m.scale << 6 | (m.index >= 0 ? m.index & 7 : 4) << 3 | (m.base & 7)));
        if (mode == 1) byte(uint8_t(m.offset));
        if (mode == 2) u32(uint32_t(m.offset));
    }
    // two registers: `rm` the one the opcode's r/m field names
    void registers(unsigned opcode, uint8_t reg, uint8_t rm, unsigned bytes = 4) {
        if (bytes == 2) byte(0x66);
        const uint8_t rex = uint8_t(0x40 | (bytes == 8) << 3 | (reg >> 3) << 2 | rm >> 3);
        if (rex != 0x40) byte(rex);
        if (opcode > 0xFF) byte(0x0F);
        byte(uint8_t(opcode));
        byte(uint8_t(0xC0 | (reg & 7) << 3 | (rm & 7)));
    }
    void load(uint8_t reg, HostAddress m, unsigned bytes = 4) { memory(0x8B, reg, m, bytes); }
    void store(uint8_t reg, HostAddress m, unsigned bytes = 4) { memory(0x89, reg, m, bytes); }
    void move(uint8_t to, uint8_t from, unsigned bytes = 4) { registers(0x89, from, to, bytes); }
    void set(uint8_t reg, uint32_t v) {  // the upper half is cleared
        if (reg >> 3) byte(0x41);
        byte(uint8_t(0xB8 | (reg & 7)));
        u32(v);
    }
    void set64(uint8_t reg, uint64_t v) {
        byte(uint8_t(0x48 | reg >> 3));
        byte(uint8_t(0xB8 | (reg & 7)));
        u64(v);
    }
    // which: 0 add, 1 or, 4 and, 5 sub, 6 xor, 7 cmp
    void withImmediate(unsigned which, uint8_t reg, uint32_t v) {
        const bool small = int32_t(v) >= -128 && int32_t(v) < 128;
        registers(small ? 0x83 : 0x81, uint8_t(which), reg);
        if (small) byte(uint8_t(v));
        else u32(v);
    }
    // which: 0 rol, 4 shl, 5 shr, 7 sar
    void shift(unsigned which, uint8_t reg, uint8_t by) {
        registers(0xC1, uint8_t(which), reg);
        byte(by);
    }
    // a jump forward: `to` ends it. condition: the low bits of 0F 8x
    uint8_t* jumpIf(uint8_t condition) {
        byte(0x0F);
        byte(uint8_t(0x80 | condition));
        u32(0);
        return at;
    }
    uint8_t* jump() {
        byte(0xE9);
        u32(0);
        return at;
    }
    static void land(uint8_t* jumped, const uint8_t* target) {
        const int32_t by = int32_t(target - jumped);
        std::memcpy(jumped - 4, &by, 4);
    }
    void call(const void* f) {
        set64(kRax, reinterpret_cast<uint64_t>(f));
        byte(0xFF);
        byte(0xD0);
    }

    static constexpr uint8_t kBelow = 2, kNotBelow = 3, kEqual = 4, kNotEqual = 5, kSign = 8, kNotSign = 9, kLess = 12;

#if defined(_WIN32)
    static constexpr uint8_t kArgument[] = {kRcx, kRdx, kR8, kR9};
#else
    static constexpr uint8_t kArgument[] = {kRdi, kRsi, kRdx, kRcx};
#endif
};

}  // namespace happymac
