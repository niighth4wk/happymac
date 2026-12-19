// arena.hpp - one allocation block, so a machine can be snapshotted
// references: none (host-side)

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace arena {

// reserve the block and route operator new into it
bool enable();
bool enabled();

// route new to the c heap meanwhile; nests
class Outside {
public:
    Outside();
    ~Outside();
    Outside(const Outside&) = delete;
    Outside& operator=(const Outside&) = delete;
};

// a copy of the block, held outside it
struct Snapshot {
    void* data = nullptr;
    size_t size = 0;
};

bool save(Snapshot& into);  // replaces what `into` held
bool restore(const Snapshot& from);
void release(Snapshot& s);

// bytes in use, and their fnv-1a hash: equal work, equal hash
size_t used();
uint64_t hash();

// a snapshot in a file, for a later run of the same runner built the
// same way: root and setupMark say how it was built, and must match
struct FileTag {
    uint64_t root = 0;
    uint64_t setupMark = 0;
    uint64_t executed = 0;
};
bool saveFile(const char* path, const FileTag& tag, std::string* why);
// on success, tag.executed is the file's
bool loadFile(const char* path, FileTag& tag, std::string* why);

}  // namespace arena
