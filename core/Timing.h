#pragma once

#include <chrono>
#include <cstdint>

namespace msm {

// All times are microseconds. "Wall" times come from nowUs(), a clock that never jumps.
using Micros = int64_t;
constexpr Micros NoTime = INT64_MIN;
constexpr Micros Second = 1000000;
constexpr Micros Milli = 1000;

inline Micros nowUs()
{
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

inline std::chrono::steady_clock::time_point toTimePoint(Micros t)
{
    return std::chrono::steady_clock::time_point(std::chrono::microseconds(t));
}

} // namespace msm
