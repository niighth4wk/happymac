// file_io.hpp - opening files by utf-8 path
// references: none

#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

namespace happymac {

// on windows a valid utf-8 path uses the wide api
// other paths are used as they stand
std::FILE* openFile(const std::string& path, const char* mode);

// an open file's length, -1 if it has none; left at its start.
// ftell's long is 32 bits on windows, short of a 2 GB disk
int64_t fileLength(std::FILE* f);

// the same path as a std::filesystem::path
std::filesystem::path filePath(const std::string& path);

}  // namespace happymac
