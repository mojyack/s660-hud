#pragma once
#include <chrono>
#include <cstdint>

// monotonic nanoseconds, for frame timing and stats
inline auto ticks_ns() -> uint64_t {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
