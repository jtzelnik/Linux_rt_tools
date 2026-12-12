// -----------------------------------------------------------------------------
// Monotonic clock (POSIX)
// std::chrono::steady_clock is CLOCK_MONOTONIC on Linux, but clock_nanosleep
// needs a timespec. So time is kept as std::chrono::nanoseconds since the
// monotonic clock's start, and converted only at the boundary.
// -----------------------------------------------------------------------------
#pragma once

#include <chrono>

namespace rt{
    std::chrono::nanoseconds monotonic_now() noexcept;

    void sleep_until(std::chrono::nanoseconds) noexcept;


}