# cpp_rt_template

A minimal C++20 template for a **periodic real-time loop on PREEMPT_RT Linux**. It runs a
fixed-period loop on one isolated core at `SCHED_FIFO` priority and measures its own wake-up
latency (what `cyclictest` measures), so you can drop in control code and see the timing it gets.

## Use it
Put your work in **`rt::task()`** in `task.cpp`. It currently holds a placeholder (a short
arithmetic loop) and is called once per period. Inside it: **no allocation, no I/O or printing,
no ordinary mutexes, no exceptions.**

## Build and run
```bash
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -pthread *.cpp -o rt_loop
sudo ./rt_loop [cpu] [period_us] [seconds]     # defaults: 4 200 10
sudo ./rt_loop 4 200 60                        # core 4, 5 kHz, 60 s
```
`sudo` is needed for `SCHED_FIFO` and `mlockall`. Ctrl+C stops early and still prints the results:
cycle count, min/avg/max latency, overruns, and a histogram of latencies ≥ 10 µs.

## What it does
| Step | Where | Why |
|---|---|---|
| Single never-shrinking heap, `mlockall`, prefaulted heap and stack | `mem.cpp` | no page faults inside the loop |
| `pthread` created with `SCHED_FIFO`, priority 80, pinned to one CPU | `rt_thread.cpp` | `std::thread` can't set these before the thread starts |
| `clock_nanosleep(TIMER_ABSTIME)` on `CLOCK_MONOTONIC` | `clock.cpp`, `loop.cpp` | absolute deadlines, no drift |
| Overrun detection: skip missed deadlines instead of catching up | `loop.cpp` | no burst of back-to-back cycles |
| `SIGINT` blocked on the RT thread, handled in `main` | `signal.cpp` | signals never interrupt the loop |
| Fixed-size latency stats | `latency_stats.cpp` | recording never allocates |

`consolidated/rt_loop.cpp` is the same program in a single file.

## Best results with
A PREEMPT_RT kernel and the chosen core isolated on the boot line, e.g.
`isolcpus=managed_irq,domain,4-5 irqaffinity=0-3 kthread_cpus=0-3`.
