#include "latency_stats.h"
#include <format>

using std::chrono::nanoseconds;
using std::chrono::microseconds;
using std::chrono::duration_cast;

void rt::LatencyStats::record(nanoseconds latency) noexcept {
    ++cycles_;
    sum_ += latency;
    if (latency < min_) min_ = latency;
    if (latency > max_) max_ = latency;
    const auto us = duration_cast<microseconds>(latency).count();
    if (us >= 0 && static_cast<std::size_t>(us) < kHistogramUs) {
        ++histogram_[static_cast<std::size_t>(us)];
    } else {
        ++beyond_histogram_;
    }
}

void rt::LatencyStats::print(std::ostream& out) const {
    if (cycles_ == 0) { out << "No cycles ran.\n"; return; }
    const auto to_us = [](nanoseconds ns) { return ns.count() / 1000.0; };
    out << std::format("\nCycles:   {}\n", cycles_);
    out << std::format("Latency:  min {:.1f} us   avg {:.1f} us   max {:.1f} us\n",
                        to_us(min_), to_us(sum_ / cycles_), to_us(max_));
    out << std::format("Overruns: {} (cycles more than one period late)\n", overruns_);
    out << "\nHistogram, latencies of 10 us and above:\n";
    for (std::size_t us = 10; us < kHistogramUs; ++us) {
        if (histogram_[us] != 0) out << std::format("  {:4} us: {}\n", us, histogram_[us]);
    }
    if (beyond_histogram_ != 0) {
        out << std::format("  >={} us: {}\n", kHistogramUs, beyond_histogram_);
    }
}