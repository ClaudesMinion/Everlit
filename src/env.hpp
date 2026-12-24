// Our settings in the environment: EVERLIT_<x>, and under the project's first name, AMDNR_<x>, where that isn't set.
#pragma once
#include <cstdlib>
#include <string>

namespace amdnr {
inline const char* own_env(const std::string& x) {   // "" is EVERLIT itself; nullptr: neither is set
    const std::string tail = x.empty() ? x : "_" + x;
    if (const char* v = std::getenv(("EVERLIT" + tail).c_str())) return v;
    return std::getenv(("AMDNR" + tail).c_str());
}
}  // namespace amdnr
