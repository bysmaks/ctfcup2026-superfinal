

#pragma once

#include <cstddef>
#include <string>

namespace controller {

inline constexpr double kSoftAngleLimitDeg = 90.0;
inline constexpr double kMaxDwellMs = 5000.0;
inline constexpr std::size_t kMaxGcodeLines = 256;

struct Validation {
    bool ok;
    std::string reason;
};

Validation ValidateGcode(const std::string& gcode);

}
