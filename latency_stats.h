
// -----------------------------------------------------------------------------
// Latency statistics. Fixed-size storage only, so record() never allocates.
// -----------------------------------------------------------------------------

#pragma once

#include <chrono>
#include <array>
#include <iostream>
#include <cstdint>
#include <cstddef>

namespace rt{
class LatencyStats{
public:
    static constexpr std::size_t kHistogramUs{1000};

    void record(std::chrono::nanoseconds) noexcept;

    void record_overrun() noexcept {++overruns_;}

    void print(std::ostream&) const;

private:
    std::int64_t cycles_{};
    std::int64_t overruns_{};
    std::int64_t beyond_histogram_{};
    std::chrono::nanoseconds sum_{};
    std::chrono::nanoseconds min_{std::chrono::nanoseconds::max()};
    std::chrono::nanoseconds max_{};
    std::array<std::int64_t, kHistogramUs> histogram_{};
};
}