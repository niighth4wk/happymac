// version.hpp - the build number
// references: none

#pragma once

namespace happymac {

// x.y.z-stable for a release, x.y.z-dev between releases
// written only here
inline constexpr const char* kVersion = "1.0.0-stable";

// "HappyMac 1.0.0-stable"
const char* versionString();

}  // namespace happymac
