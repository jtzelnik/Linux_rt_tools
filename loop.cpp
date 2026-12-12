#include "loop.h"
#include "clock.h"
#include "mem.h"
#include "signal.h"
#include "task.h"
#include <chrono>

using std::chrono::nanoseconds;

void rt::periodic_loop(const Config& cfg, LatencyStats& stats) {
    prefault_stack();
    report_placement();
    // ----- real-time section starts: no printing until the loop ends -----

    const nanoseconds period = cfg.period;
    nanoseconds next = monotonic_now();
    const nanoseconds end = next + cfg.duration;

    while (!g_stop.load(std::memory_order_relaxed)) {
        next += period;                        // absolute deadline: no drift
        sleep_until(next);
        stats.record(monotonic_now() - next);  // how late we woke
        task();

        // Overrun: already a full period behind -> skip missed deadlines
        // instead of running them back-to-back.
        const nanoseconds now = monotonic_now();
        if (now - next > period) {
            stats.record_overrun();
            next = now;
        }
        if (now >= end) break;
    }
}

void rt::report_placement() {
    int policy = 0;
    sched_param param{};
    pthread_getschedparam(pthread_self(), &policy, &param);
    std::cout << std::format("RT thread: cpu {}, policy {}, priority {}\n",
                             sched_getcpu(),
                             policy == SCHED_FIFO ? "SCHED_FIFO" : "NOT SCHED_FIFO (!)",
                             param.sched_priority)
              << std::flush;
}