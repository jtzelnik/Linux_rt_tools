// -----------------------------------------------------------------------------
// Monotonic clock (POSIX)
// std::chrono::steady_clock is CLOCK_MONOTONIC on Linux, but clock_nanosleep
// needs a timespec. So time is kept as std::chrono::nanoseconds since the
// monotonic clock's start, and converted only at the boundary.
// -----------------------------------------------------------------------------
#include "clock.h"
#include <errno.h>
#include <time.h>

using std::chrono::nanoseconds;
using std::chrono::seconds;
using std::chrono::duration_cast;

nanoseconds rt::monotonic_now() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return seconds{ts.tv_sec} + nanoseconds{ts.tv_nsec};
}

void rt::sleep_until(nanoseconds deadline) noexcept {
    const auto whole = duration_cast<seconds>(deadline);
    const timespec ts{
        .tv_sec  = static_cast<time_t>(whole.count()),
        .tv_nsec = static_cast<long>((deadline - whole).count()),
    };
    // A signal can interrupt the sleep (EINTR). With an absolute deadline,
    // retrying is always correct: it still wakes at the same moment.
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {}
}
