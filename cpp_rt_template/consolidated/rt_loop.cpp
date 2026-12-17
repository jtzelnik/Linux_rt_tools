// =============================================================================
// rt_loop.cpp - periodic real-time loop, modern C++ (C++20) on PREEMPT_RT Linux
//
// Runs a fixed-period loop on one isolated core with SCHED_FIFO priority and
// measures its own wake-up latency (what cyclictest measures). Replace
// do_work() with your control code.
//
// Build:   g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -pthread rt_loop.cpp -o rt_loop
// Run:     sudo ./rt_loop [cpu] [period_us] [seconds]
//          sudo ./rt_loop 4 200 60
//          Ctrl+C stops early and still prints results.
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

#include <malloc.h>     // mallopt
#include <pthread.h>
#include <sched.h>      // SCHED_FIFO, cpu_set_t, sched_getcpu
#include <signal.h>     // sigaction, pthread_sigmask
#include <sys/mman.h>   // mlockall
#include <time.h>       // clock_gettime, clock_nanosleep

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>      // malloc, free
#include <format>
#include <functional>
#include <iostream>
#include <optional>
#include <string_view>
#include <system_error>

namespace {   // everything in here is private to this file

using namespace std::chrono_literals;
using std::chrono::duration_cast;
using std::chrono::microseconds;
using std::chrono::nanoseconds;
using std::chrono::seconds;

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------
struct Config {
    int          cpu      = 4;      // isolated core to run on
    microseconds period   = 200us;  // loop period (5 kHz)
    seconds      duration = 10s;
    int          priority = 80;     // SCHED_FIFO, 1-99
};

template <typename T>
std::optional<T> parse_number(std::string_view text) {
    T value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

std::optional<Config> parse_args(int argc, char** argv) {
    Config cfg;
    if (argc > 4) return std::nullopt;
    if (argc > 1) { auto v = parse_number<int>(argv[1]);  if (!v || *v < 0)  return std::nullopt; cfg.cpu = *v; }
    if (argc > 2) { auto v = parse_number<long>(argv[2]); if (!v || *v <= 0) return std::nullopt; cfg.period = microseconds{*v}; }
    if (argc > 3) { auto v = parse_number<long>(argv[3]); if (!v || *v <= 0) return std::nullopt; cfg.duration = seconds{*v}; }
    return cfg;
}

// Throw a std::system_error for a failed POSIX call. pthread functions return
// the error number directly; most other calls set errno instead.
[[noreturn]] void throw_posix(int error, const char* what) {
    throw std::system_error(error, std::generic_category(), what);
}

// -----------------------------------------------------------------------------
// Monotonic clock (POSIX)
// std::chrono::steady_clock is CLOCK_MONOTONIC on Linux, but clock_nanosleep
// needs a timespec. So time is kept as std::chrono::nanoseconds since the
// monotonic clock's start, and converted only at the boundary.
// -----------------------------------------------------------------------------
nanoseconds monotonic_now() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return seconds{ts.tv_sec} + nanoseconds{ts.tv_nsec};
}

void sleep_until(nanoseconds deadline) noexcept {
    const auto whole = duration_cast<seconds>(deadline);
    const timespec ts{
        .tv_sec  = static_cast<time_t>(whole.count()),
        .tv_nsec = static_cast<long>((deadline - whole).count()),
    };
    // A signal can interrupt the sleep (EINTR). With an absolute deadline,
    // retrying is always correct: it still wakes at the same moment.
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR) {}
}

// -----------------------------------------------------------------------------
// Latency statistics. Fixed-size storage only, so record() never allocates.
// -----------------------------------------------------------------------------
class LatencyStats {
public:
    static constexpr std::size_t kHistogramUs = 1000;   // 0..999 us, 1 us buckets

    void record(nanoseconds latency) noexcept {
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

    void record_overrun() noexcept { ++overruns_; }

    void print(std::ostream& out) const {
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

private:
    std::int64_t cycles_           = 0;
    std::int64_t overruns_         = 0;
    std::int64_t beyond_histogram_ = 0;
    nanoseconds  sum_{0};
    nanoseconds  min_{nanoseconds::max()};
    nanoseconds  max_{0};
    std::array<std::int64_t, kHistogramUs> histogram_{};   // zeroed, so its pages exist now
};

// -----------------------------------------------------------------------------
// A real-time thread: POSIX thread configured BEFORE it starts.
// RAII: the destructor joins, so the thread can never outlive this object.
// -----------------------------------------------------------------------------
struct RtThreadOptions {
    int         cpu;
    int         priority;
    std::size_t stack_size = 512 * 1024;   // small, fixed stack (locked by mlockall)
};

class RtThread {
public:
    RtThread(const RtThreadOptions& opts, std::function<void()> body)
        : body_(std::move(body)) {
        pthread_attr_t attr;
        if (int e = pthread_attr_init(&attr)) throw_posix(e, "pthread_attr_init");

        // Destroy the attributes however this constructor exits.
        struct AttrGuard {
            pthread_attr_t& a;
            ~AttrGuard() { pthread_attr_destroy(&a); }
        } guard{attr};

        // Use the settings below instead of copying the creating thread's.
        if (int e = pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED))
            throw_posix(e, "pthread_attr_setinheritsched");
        if (int e = pthread_attr_setschedpolicy(&attr, SCHED_FIFO))
            throw_posix(e, "pthread_attr_setschedpolicy");

        sched_param param{};
        param.sched_priority = opts.priority;
        if (int e = pthread_attr_setschedparam(&attr, &param))
            throw_posix(e, "pthread_attr_setschedparam");

        cpu_set_t cpus;
        CPU_ZERO(&cpus);
        CPU_SET(opts.cpu, &cpus);
        if (int e = pthread_attr_setaffinity_np(&attr, sizeof(cpus), &cpus))
            throw_posix(e, "pthread_attr_setaffinity_np");

        if (int e = pthread_attr_setstacksize(&attr, opts.stack_size))
            throw_posix(e, "pthread_attr_setstacksize");

        // EPERM here = not allowed to use SCHED_FIFO (run with sudo).
        // EINVAL here = e.g. a CPU number that doesn't exist.
        if (int e = pthread_create(&handle_, &attr, &RtThread::trampoline, this))
            throw_posix(e, "pthread_create");
        joinable_ = true;
    }

    ~RtThread() { join(); }

    // The running thread holds a pointer to this object, so it must never be
    // copied or moved.
    RtThread(const RtThread&)            = delete;
    RtThread& operator=(const RtThread&) = delete;
    RtThread(RtThread&&)                 = delete;
    RtThread& operator=(RtThread&&)      = delete;

    void join() noexcept {
        if (joinable_) {
            pthread_join(handle_, nullptr);
            joinable_ = false;
        }
    }

private:
    // pthread_create needs a plain function; this forwards to body_.
    static void* trampoline(void* self) {
        static_cast<RtThread*>(self)->body_();
        return nullptr;
    }

    std::function<void()> body_;
    pthread_t handle_{};
    bool joinable_ = false;
};

// -----------------------------------------------------------------------------
// Memory: no page faults once the loop runs
// -----------------------------------------------------------------------------
// Size of the heap pool made resident up front. Size this for everything the
// application allocates after startup (all threads), with margin.
constexpr std::size_t kHeapPoolBytes = 16 * 1024 * 1024;   // 16 MiB

void configure_memory() {
    // 1. One heap that never shrinks (glibc settings, per the PREEMPT_RT
    //    checklist). Must happen before threads are created.
    //    M_MMAP_MAX=0        large allocations come from the heap too, not from
    //                        separate mmap regions that are mapped/unmapped later
    //    M_ARENA_MAX=1       all threads share the main heap; no per-thread
    //                        heaps ("arenas") created on demand later
    //    M_TRIM_THRESHOLD=-1 freed memory stays in the heap instead of being
    //                        returned to the kernel
    if (mallopt(M_MMAP_MAX, 0) == 0)        throw_posix(EINVAL, "mallopt(M_MMAP_MAX)");
    if (mallopt(M_ARENA_MAX, 1) == 0)       throw_posix(EINVAL, "mallopt(M_ARENA_MAX)");
    if (mallopt(M_TRIM_THRESHOLD, -1) == 0) throw_posix(EINVAL, "mallopt(M_TRIM_THRESHOLD)");

    // 2. Lock all current and future memory into RAM.
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) throw_posix(errno, "mlockall (run with sudo)");

    // 3. Prefault the heap: grow it to the pool size, touch every page so the
    //    pages are physically present (and locked), then free it. Because of
    //    step 1, the freed memory stays in the heap, ready for later
    //    allocations without page faults.
    //    malloc/free and a volatile pointer are used deliberately: the
    //    compiler may remove a new/delete or malloc/free pair whose memory is
    //    never observably used, but writes through a volatile pointer must
    //    happen.
    constexpr std::size_t kPage = 4096;
    auto* pool = static_cast<volatile std::byte*>(std::malloc(kHeapPoolBytes));
    if (pool == nullptr) throw_posix(ENOMEM, "malloc(heap pool)");
    for (std::size_t i = 0; i < kHeapPoolBytes; i += kPage) pool[i] = std::byte{0};
    std::free(const_cast<std::byte*>(pool));
}

// Touch the stack the loop will use, so its pages exist before the loop starts.
[[gnu::noinline]] void prefault_stack() noexcept {
    constexpr std::size_t kBytes = 256 * 1024;
    constexpr std::size_t kPage  = 4096;
    std::array<volatile std::byte, kBytes> buffer;
    for (std::size_t i = 0; i < kBytes; i += kPage) buffer[i] = std::byte{0};
}

// -----------------------------------------------------------------------------
// Stopping: Ctrl+C sets a flag the loop checks.
// The one remaining global, because a signal handler can't take arguments.
// -----------------------------------------------------------------------------
std::atomic<bool> g_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free,
              "a signal handler may only touch lock-free atomics");

extern "C" void on_sigint(int) { g_stop.store(true, std::memory_order_relaxed); }

void install_sigint_handler() {
    struct sigaction sa{};
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, nullptr) != 0) throw_posix(errno, "sigaction");
}

// Block or unblock SIGINT for the calling thread. New threads inherit the
// mask, so blocking it around thread creation keeps it off the RT thread.
void set_sigint_blocked(bool blocked) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    if (int e = pthread_sigmask(blocked ? SIG_BLOCK : SIG_UNBLOCK, &set, nullptr))
        throw_posix(e, "pthread_sigmask");
}

// -----------------------------------------------------------------------------
// The loop
// -----------------------------------------------------------------------------
volatile double g_sink;   // so the compiler can't delete do_work()'s result

// Your control code. Bounded work, no allocation, no I/O.
void do_work() noexcept {
    double x = 0.0;
    for (int i = 0; i < 100; ++i) x += i * 0.5;
    g_sink = x;
}

// Print where and how this thread is actually running (before the loop).
void report_placement() {
    int policy = 0;
    sched_param param{};
    pthread_getschedparam(pthread_self(), &policy, &param);
    std::cout << std::format("RT thread: cpu {}, policy {}, priority {}\n",
                             sched_getcpu(),
                             policy == SCHED_FIFO ? "SCHED_FIFO" : "NOT SCHED_FIFO (!)",
                             param.sched_priority)
              << std::flush;
}

void control_loop(const Config& cfg, LatencyStats& stats) {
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
        do_work();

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

}  // namespace

// -----------------------------------------------------------------------------
int main(int argc, char** argv) {
    try {
        // First, before anything allocates (std::format and std::cout do),
        // so the heap settings apply from the start.
        configure_memory();
    } catch (const std::system_error& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }

    const auto cfg = parse_args(argc, argv);
    if (!cfg) {
        std::cerr << "Usage: sudo " << argv[0] << " [cpu] [period_us] [seconds]\n";
        return 2;
    }
    std::cout << std::format("Period {} us on cpu {} for {} s\n",
                             cfg->period.count(), cfg->cpu, cfg->duration.count());

    try {
        install_sigint_handler();

        LatencyStats stats;   // fixed size, already zeroed (pages present and locked)
        {
            set_sigint_blocked(true);    // the RT thread inherits "blocked"
            RtThread rt({.cpu = cfg->cpu, .priority = cfg->priority},
                        [&] { control_loop(*cfg, stats); });
            set_sigint_blocked(false);   // only this (main) thread handles Ctrl+C
        }                                // ~RtThread joins here
        stats.print(std::cout);
    } catch (const std::system_error& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
    return 0;
}