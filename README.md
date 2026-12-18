# Linux_rt_tools

![jtop dashboard while running test](docs/media/jtop.png)

Tools and measurements for real-time Linux on an NVIDIA Jetson Orin Nano:

- a **C++20 periodic real-time loop template** (`SCHED_FIFO`, locked memory, absolute-deadline timing)
- a **latency test script** that runs `cyclictest` while the board is under heavy CPU, memory, I/O and GPU load
- the **results of 11 runs** across the stock kernel, the PREEMPT_RT kernel and two custom PREEMPT_RT builds

**Headline result:** under full CPU and GPU load, the stock kernel's worst-case wake-up latency reached 391 µs on core 4 in a 10-minute run. On PREEMPT_RT, cores 4–5 stayed at or below 24 µs across two 8-hour runs.

## Contents

```
Linux_rt_tools/
├── cpp_rt_template/          C++20 real-time loop template (see its README)
│   └── consolidated/         the same program as one file, rt_loop.cpp
├── scripts/
│   └── rt_latency_test.sh    cyclictest under CPU + GPU load
└── rt-tests/                 one folder of results per run
```

## cpp_rt_template

A minimal template for a fixed-period loop on one core at `SCHED_FIFO` priority. It measures its own wake-up latency, the same quantity `cyclictest` measures, so you can drop in control code and see the timing it actually gets. Your code goes in `rt::task()` in `task.cpp`.

```bash
cd cpp_rt_template
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -pthread *.cpp -o rt_loop
sudo ./rt_loop 4 200 60        # core 4, 200 µs period (5 kHz), 60 s
```

It prints the cycle count, min/avg/max latency, overruns, and a histogram of latencies of 10 µs or more. See [`cpp_rt_template/README.md`](cpp_rt_template/README.md) for the design: locked and prefaulted memory, a pthread created with `SCHED_FIFO`, `clock_nanosleep` on absolute deadlines, overrun handling and signal handling.

## scripts/rt_latency_test.sh

Measures worst-case scheduling latency while the board is as busy as it can be. It runs four things at once:

| Tool | Role |
|---|---|
| `stress-ng --cpu 6 --iomix 2 --vm 2 --vm-bytes 512M` | CPU, memory and I/O load |
| `glmark2` (off-screen and on-screen, run forever) | GPU load and display activity |
| `tegrastats` (1 s interval) | logs CPU and GPU usage, to prove the load was real |
| `cyclictest` | the latency measurement |

`cyclictest` settings: priority 80, 200 µs interval, one thread per measured core (cores 4–5 by default), `--mlockall`, histogram up to 400 µs. The script locks the clocks with `jetson_clocks` for the run, lets the load warm up for 20 s, and restores everything on exit, including on Ctrl+C.

```bash
sudo apt install rt-tests stress-ng glmark2-es2
chmod +x scripts/rt_latency_test.sh
./scripts/rt_latency_test.sh        # 10 minutes (default)
./scripts/rt_latency_test.sh 480    # 8 hours
```

Run it from a terminal on the Jetson's desktop, not over SSH, so `glmark2` can reach the display. Don't run the whole script with `sudo`; it calls `sudo` itself where needed.

Each run writes a folder named `<kernel>-cpu<cores>-<date>-<time>`:

| File | Contents |
|---|---|
| `summary.txt` | min, average and max latency per core, and histogram overflows |
| `cyclictest.log` | full histogram |
| `system_info.txt` | date, kernel, L4T release, power mode and test settings |
| `tegrastats.log` | CPU and GPU usage, once per second |
| `stress-ng.log`, `glmark2-*.log` | load generator output |
| `jetson_clocks_backup.conf` | clock settings from before the test, used to restore them |

## Results

All runs were under full load, on L4T R39.2.1 in the MAXN_SUPER power mode, as recorded in each run's `system_info.txt`. Values are worst-case latency in µs for each measuring thread.

| Run | Kernel | Cores | Length | Max latency (µs) |
|---|---|---|---|---|
| `generic-20261020-043243` | stock `6.8.12-1021-tegra` | all 6 | 10 min | 406, 364, 367, 367, 391, 329 |
| `generic-cpu4-5-20261020-045323` | stock | 4–5 | 10 min | no data: the cyclictest log is empty |
| `rt-20261020-041042` | `6.8.12-1021-rt-tegra` | all 6 | 10 min | 302, 36, 35, 65, 40, 38 |
| `rt-cpu4-5-20261020-045811` | `rt-tegra` | 4–5 | 10 min | 80, 38 |
| `rt-cpu4-5-20261020-052416` | `rt-tegra` | 4–5 | 10 min | 14, 9 |
| `rt-cpu4-5-20261020-064209` | `rt-tegra` | 4–5 | 2 h | 23, 24 |
| `rt-cpu4-5-20261020-095442` | `rt-tegra` | 4–5 | 8 h | 24, 22 |
| `rt-cpu4-5-20261022-113205` | `rt-tegra` | 4–5 | 10 min | 15, 11 |
| `rt-cpu4-5-20261022-152051` | custom `6.8.12-rt-tegra-nohzfull` | 4–5 | 10 min | 78, 82 |
| `rt-cpu4-5-20261022-155854` | custom `6.8.12-rt-tegra-nofgs` | 4–5 | 10 min | 17, 24 |
| `rt-cpu4-5-20261022-161129` | custom `6.8.12-rt-tegra-nofgs` | 4–5 | 8 h | 22, 17 |

What the runs show:

- **PREEMPT_RT removes the long tail.** On the stock kernel every core exceeded 300 µs. On PREEMPT_RT, five of six cores stayed at or below 65 µs.
- **Core 0 is the exception.** It still reached 302 µs on PREEMPT_RT, because it handles most hardware interrupts. That is why the later tests measure cores 4 and 5 only.
- **Long runs are the honest worst case.** The 10-minute runs on cores 4–5 vary from 14 to 80 µs. The 2-hour and 8-hour runs settle at 22–24 µs, and that is the figure to plan around.
- **NVIDIA's PREEMPT_RT kernel was the best option.** Neither custom build beat it (see below).

### Custom kernel builds

I configured and built two PREEMPT_RT kernels from source to see whether I could beat the PREEMPT_RT kernel NVIDIA ships (`6.8.12-1021-rt-tegra`). Under the same test on cores 4–5:

| Kernel | Worst case (µs) |
|---|---|
| NVIDIA `rt-tegra` | 24 over 8 h |
| `rt-tegra-nohzfull` | 82 in 10 min |
| `rt-tegra-nofgs` | 22 over 8 h |

The `nohzfull` build was clearly worse, and `nofgs` only matched the stock kernel. Since my builds gained nothing, the shipped kernel is the one to use.

The boot parameters (for example `isolcpus`) were not recorded in these logs, so the results don't show which cores were isolated in each run.

## Hardware

NVIDIA Jetson Orin Nano, JetPack (L4T R39.2.1).
