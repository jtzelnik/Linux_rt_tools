// =============================================================================
// - periodic real-time loop (C++20) on PREEMPT_RT Linux
//
// Runs a fixed-period loop on one isolated core with SCHED_FIFO priority and
// measures its own wake-up latency (what cyclictest measures). Replace
// do_work() with your control code.
//
// Where this uses POSIX instead of the C++ standard library, and why:
//   pthread_create + attributes  std::thread can't set the scheduling policy,
//                                priority or CPU before the thread starts.
//   clock_nanosleep(TIMER_ABSTIME)  guaranteed absolute-deadline sleep;
//                                   std::this_thread::sleep_until may not be.
//   mlockall / mallopt           no standard C++ equivalent.
//   sigaction / pthread_sigmask  well-defined signal handling, and keeping
//                                signals off the real-time thread.
//
// Real-time section rules (inside control_loop's while loop):
//   no allocation, no I/O or printing, no ordinary mutexes, no exceptions.
// =============================================================================

#include "config.h"
#include "signal.h"
#include "loop.h"
#include "rt_thread.h"
#include "mem.h"
#include <iostream>


int main(int argc, char** argv) {
    try {
        // First, before anything allocates (std::format and std::cout do),
        // so the heap settings apply from the start.
        rt::configure_memory();
    } catch (const std::system_error& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }

    const auto cfg = rt::parse_args(argc, argv);
    if (!cfg) {
        std::cerr << "Usage: sudo " << argv[0] << " [cpu] [period_us] [seconds]\n";
        return 2;
    }
    std::cout << std::format("Period {} us on cpu {} for {} s\n",
                             cfg->period.count(), cfg->cpu, cfg->duration.count());

    try {
        rt::install_sigint_handler();

        rt::LatencyStats stats;   // fixed size, already zeroed (pages present and locked)
        {
            rt::set_sigint_blocked(true);    // the RT thread inherits "blocked"
            rt::RtThread rt({.cpu = cfg->cpu, .priority = cfg->priority},
                        [&] { periodic_loop(*cfg, stats); });
            rt::set_sigint_blocked(false);   // only this (main) thread handles Ctrl+C
        }                                // ~RtThread joins here
        stats.print(std::cout);
    } catch (const std::system_error& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
    return 0;
}