// version.hpp - the build number
// references: none

#pragma once

namespace happymac {

// the public number: x.y.z-stable for a release, x.y.z-dev between releases
#define HAPPYMAC_RELEASE "1.0.1-dev"

// written only here; an internal build adds machines built, then changes
// since that count moved
inline constexpr const char* kVersion = HAPPYMAC_RELEASE;

// "HappyMac " and kVersion
const char* versionString();

}  // namespace happymac
