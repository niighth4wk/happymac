// developer.hpp - the instruments' switches, absent from a release
// references: none
//
// a developer build reads them from the environment; the public build
// has none, so every instrument stays off

#pragma once

#include <cstdlib>

namespace happymac {

// the switch's text, or null when it is not set
inline const char* developerSetting(const char* name) {
    (void)name;
    return nullptr;
}

}  // namespace happymac
