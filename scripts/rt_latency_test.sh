#!/usr/bin/env bash
# =============================================================================
# rt_latency_test.sh
#
# Measures worst-case scheduling latency on a Jetson Orin Nano while the
# system is under heavy CPU, memory, I/O and GPU load.
#
# Run it once on the PREEMPT_RT kernel and once on the generic kernel,
# then compare the "Max Latencies" lines in the two summaries.
#
# What it runs (the "four things"):
#   1. stress-ng    -> CPU + memory + I/O load
#   2. glmark2      -> GPU load (off-screen, uncapped) + display activity
#   3. tegrastats   -> logs CPU/GPU usage so you can prove the load was real
#   4. cyclictest   -> the actual latency measurement
#
# Usage:
#   chmod +x rt_latency_test.sh
#   ./rt_latency_test.sh            # 10-minute test (default)
#   ./rt_latency_test.sh 60         # 60-minute test
#
# Run it from a terminal INSIDE the Jetson's desktop session (not over SSH),
# so glmark2 can reach the display. Do NOT run the whole script with sudo;
# it calls sudo itself only for the steps that need root.
#
# Requirements:
#   sudo apt install rt-tests stress-ng glmark2-es2
# =============================================================================

# --- Safety settings for the script itself -----------------------------------
# -e : stop if a command fails
# -u : treat use of an unset variable as an error
# -o pipefail : a pipeline fails if any command in it fails (not just the last)
set -euo pipefail

# =============================================================================
# Settings
# =============================================================================

# Test length in minutes. Taken from the first argument, defaults to 10.
DURATION_MIN="${1:-10}"

# Make sure the duration is a positive whole number.
if ! [[ "$DURATION_MIN" =~ ^[0-9]+$ ]] || [ "$DURATION_MIN" -lt 1 ]; then
    echo "Usage: $0 [minutes]   (minutes must be a positive whole number)"
    exit 1
fi

# Seconds to let the load ramp up before starting the measurement.
# Measuring while load is still starting would understate the stress.
WARMUP_SEC=20

# cyclictest settings:
#   PRIORITY  - real-time priority of the test threads (1-99; 80 is typical,
#               leaves room above for critical kernel threads)
#   INTERVAL  - how often each thread asks to wake up, in microseconds
#   HIST_MAX  - histogram range in microseconds; anything slower is counted
#               as an "overflow"
PRIORITY=80
INTERVAL_US=200
HIST_MAX_US=400

# Which CPU cores to measure. The Orin Nano has 6 cores, numbered 0-5.
# We test only cores 4 and 5: the ones you'd reserve for real-time work,
# away from CPU 0, which handles most hardware interrupts.
#   TEST_CPUS   - core list in cyclictest's format ("4-5" means 4 and 5)
#   NUM_THREADS - one measuring thread per core, so this must match the
#                 number of cores in TEST_CPUS
TEST_CPUS="4-5"
NUM_THREADS=2

# =============================================================================
# Work out which kernel we're on, and where to save results
# =============================================================================

# uname -v prints the kernel build string; PREEMPT_RT kernels include
# "PREEMPT_RT" in it. We use this to label the results folder.
if uname -v | grep -q "PREEMPT_RT"; then
    KERNEL_TYPE="rt"
else
    KERNEL_TYPE="generic"
fi

# One folder per run, e.g. ~/rt-tests/rt-cpu4-5-20261020-031500
# The core list is in the name so these runs don't get mixed up with
# earlier all-core runs.
TIMESTAMP="$(date +%Y%m%d-%H%M%S)"
OUTDIR="$HOME/rt-tests/${KERNEL_TYPE}-cpu${TEST_CPUS}-${TIMESTAMP}"
mkdir -p "$OUTDIR"

# Scratch directory for stress-ng's I/O test files (deleted at the end).
STRESS_TMP="$(mktemp -d /tmp/rt-stress.XXXXXX)"

echo "=== RT latency test ==="
echo "Kernel type : $KERNEL_TYPE  ($(uname -r))"
echo "Duration    : ${DURATION_MIN} minute(s) + ${WARMUP_SEC}s warm-up"
echo "Cores tested: ${TEST_CPUS}"
echo "Results     : $OUTDIR"
echo

if [ "$KERNEL_TYPE" = "generic" ]; then
    echo "NOTE: Not running the PREEMPT_RT kernel. That's fine if this is"
    echo "      your comparison run; otherwise boot the RT kernel first."
    echo
fi

# =============================================================================
# Check that the required tools are installed
# =============================================================================

for tool in stress-ng cyclictest tegrastats jetson_clocks; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "ERROR: '$tool' not found."
        echo "Install with: sudo apt install rt-tests stress-ng glmark2-es2"
        exit 1
    fi
done

# glmark2 comes in several variants depending on graphics API / window
# system. Use the first one we find.
GLMARK=""
for candidate in glmark2-es2 glmark2-es2-wayland glmark2 glmark2-wayland; do
    if command -v "$candidate" >/dev/null 2>&1; then
        GLMARK="$candidate"
        break
    fi
done

# glmark2 needs a graphical session. If there is none (e.g. over SSH),
# skip the GPU load rather than failing the whole test.
HAVE_DISPLAY=0
if [ -n "${DISPLAY:-}" ] || [ -n "${WAYLAND_DISPLAY:-}" ]; then
    HAVE_DISPLAY=1
fi

if [ -z "$GLMARK" ]; then
    echo "WARNING: glmark2 not installed - running WITHOUT GPU load."
    echo "         Install with: sudo apt install glmark2-es2"
    echo
elif [ "$HAVE_DISPLAY" -eq 0 ]; then
    echo "WARNING: No display session found - running WITHOUT GPU load."
    echo "         Run this script from a terminal on the Jetson desktop."
    echo
    GLMARK=""
fi

# =============================================================================
# Get sudo up front
# =============================================================================

# Ask for the password once now, so the script doesn't stop to prompt
# halfway through. sudo caches it for a while afterwards.
echo "Requesting sudo (needed for jetson_clocks, tegrastats and cyclictest)..."
sudo -v

# sudo forgets the password after about 15 minutes, which would make the
# cleanup at the end of a long run stop and ask again. This background loop
# refreshes it every 60 seconds for as long as the script is running.
#   sudo -n true : refresh silently (-n = never prompt; just fail instead)
#   kill -0 $$   : check the main script ($$) is still alive; if it isn't,
#                  the loop exits on its own, so it can never be left behind
(
    while sudo -n true 2>/dev/null && kill -0 "$$" 2>/dev/null; do
        sleep 60
    done
) &
SUDO_KEEPALIVE_PID=$!
echo

# =============================================================================
# Cleanup: runs automatically when the script exits, even on Ctrl+C
# =============================================================================

# PIDs of background processes we start, so we can stop them later.
STRESS_PID=""
GLMARK_OFF_PID=""
GLMARK_ON_PID=""
CLOCKS_FILE="$OUTDIR/jetson_clocks_backup.conf"

cleanup() {
    echo
    echo "Cleaning up..."

    # Stop the load generators if they're still running.
    # "kill -0" just checks whether a process exists.
    # stress-ng shuts its worker processes down cleanly on SIGINT.
    if [ -n "$STRESS_PID" ] && kill -0 "$STRESS_PID" 2>/dev/null; then
        kill -INT "$STRESS_PID" 2>/dev/null || true
    fi
    for pid in "$GLMARK_OFF_PID" "$GLMARK_ON_PID"; do
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            kill "$pid" 2>/dev/null || true
        fi
    done

    # Stop the background tegrastats logger.
    sudo tegrastats --stop 2>/dev/null || true

    # Put the clocks back to how they were before the test.
    # On some L4T releases --restore fails ("Invalid persistence mode").
    # That's harmless: jetson_clocks settings never survive a reboot,
    # so rebooting puts everything back to normal.
    if [ -f "$CLOCKS_FILE" ]; then
        if ! sudo jetson_clocks --restore "$CLOCKS_FILE" >/dev/null 2>&1; then
            echo "Note: couldn't restore clock settings automatically."
            echo "      Clocks stay at maximum until you reboot (harmless)."
        fi
    fi

    # Delete stress-ng's scratch files.
    rm -rf "$STRESS_TMP"

    # Stop the sudo keep-alive loop. Done last, so every sudo command in
    # cleanup above still had a fresh password.
    if [ -n "${SUDO_KEEPALIVE_PID:-}" ]; then
        kill "$SUDO_KEEPALIVE_PID" 2>/dev/null || true
    fi

    # Wait briefly for background processes to finish exiting.
    wait 2>/dev/null || true
    echo "Done. Results are in: $OUTDIR"
}

# Run cleanup() on normal exit, Ctrl+C (INT) or termination (TERM).
trap cleanup EXIT INT TERM

# =============================================================================
# Save system info alongside the results
# =============================================================================

# Recording exactly what was tested makes the RT vs generic comparison
# trustworthy later.
{
    echo "Date        : $(date)"
    echo "Kernel type : $KERNEL_TYPE"
    echo "uname -a    : $(uname -a)"
    echo "L4T release : $(head -n 1 /etc/nv_tegra_release 2>/dev/null || echo unknown)"
    echo "Power mode  : $(sudo nvpmodel -q 2>/dev/null | head -n 1 || echo unknown)"
    echo "Duration    : ${DURATION_MIN} min"
    echo "cyclictest  : priority=$PRIORITY interval=${INTERVAL_US}us cores=${TEST_CPUS}"
    echo "GPU load    : ${GLMARK:-none}"
} > "$OUTDIR/system_info.txt"

# =============================================================================
# Lock clocks at maximum
# =============================================================================

# CPU/GPU/memory frequency changes add latency noise of their own.
# jetson_clocks pins everything at max. We save the current settings first
# so cleanup() can restore them.
echo "Saving current clock settings and locking clocks at maximum..."
sudo jetson_clocks --store "$CLOCKS_FILE"
sudo jetson_clocks

# =============================================================================
# 3. Start tegrastats logging (before the load, so the log covers everything)
# =============================================================================

# Logs CPU and GPU (GR3D_FREQ) usage once per second to a file in the
# background. Check this file afterwards to confirm the load was real.
echo "Starting tegrastats logging..."
sudo tegrastats --start --interval 1000 --logfile "$OUTDIR/tegrastats.log"

# =============================================================================
# 1. Start CPU / memory / I/O load
# =============================================================================

# --cpu 6           : one CPU-burning worker per core (Orin Nano has 6)
# --iomix 2         : 2 workers doing mixed file I/O (replaces legacy --io)
# --vm 2            : 2 workers repeatedly allocating and touching memory
# --vm-bytes 512M   : each vm worker uses 512 MB
# --temp-path       : where the I/O workers write their scratch files
# --timeout         : safety net - stops on its own if cleanup never runs.
#                     Set a few minutes longer than the test itself.
STRESS_TIMEOUT_MIN=$(( DURATION_MIN + 3 ))
echo "Starting stress-ng (CPU, memory, I/O)..."
stress-ng --cpu 6 --iomix 2 --vm 2 --vm-bytes 512M \
          --temp-path "$STRESS_TMP" \
          --timeout "${STRESS_TIMEOUT_MIN}m" \
          > "$OUTDIR/stress-ng.log" 2>&1 &
STRESS_PID=$!   # $! is the PID of the last background command

# =============================================================================
# 2. Start GPU load
# =============================================================================

if [ -n "$GLMARK" ]; then
    # Off-screen instance: renders as fast as possible with no vsync cap,
    # so it actually loads the GPU (on-screen glmark2 sits near 15%).
    echo "Starting $GLMARK off-screen (heavy GPU load)..."
    "$GLMARK" --off-screen --run-forever > "$OUTDIR/glmark2-offscreen.log" 2>&1 &
    GLMARK_OFF_PID=$!

    # On-screen instance: adds display activity and its interrupts, which
    # NVIDIA's own latency tests also included.
    echo "Starting $GLMARK on-screen (display activity)..."
    "$GLMARK" --run-forever > "$OUTDIR/glmark2-onscreen.log" 2>&1 &
    GLMARK_ON_PID=$!
fi

# =============================================================================
# Warm-up
# =============================================================================

echo
echo "Warming up for ${WARMUP_SEC}s so the load is fully running..."
sleep "$WARMUP_SEC"

# Make sure the load generators didn't crash during warm-up. A test without
# load would give misleadingly good numbers.
if ! kill -0 "$STRESS_PID" 2>/dev/null; then
    echo "ERROR: stress-ng exited early. See $OUTDIR/stress-ng.log"
    exit 1
fi
if [ -n "$GLMARK_OFF_PID" ] && ! kill -0 "$GLMARK_OFF_PID" 2>/dev/null; then
    echo "WARNING: off-screen glmark2 exited early (GPU load missing)."
    echo "         See $OUTDIR/glmark2-offscreen.log"
fi

# (sudo stays fresh automatically thanks to the keep-alive loop above.)

# =============================================================================
# 4. Run cyclictest (the measurement)
# =============================================================================

# --mlockall      : lock all memory into RAM so page faults (demand paging)
#                   don't add delays to the measurement
# --threads       : how many measuring threads to start (one per core)
# --affinity      : pin those threads to the cores in TEST_CPUS only.
#                   The load generators still run on ALL cores, so cores
#                   4-5 are measured while busy - nothing is isolated yet.
# --priority      : real-time (SCHED_FIFO) priority of the test threads
# --interval      : wake-up period in microseconds
# --duration      : how long to run
# --histogram     : record a latency histogram up to HIST_MAX_US microseconds
# --quiet         : don't print live updates; print the summary at the end
#
# tee shows the output on screen AND saves it to a file.
echo
echo "Running cyclictest for ${DURATION_MIN} minute(s). Don't touch the"
echo "machine much; just let it run. (Ctrl+C aborts and cleans up.)"
echo

sudo cyclictest --mlockall \
                --threads="$NUM_THREADS" \
                --affinity="$TEST_CPUS" \
                --priority="$PRIORITY" \
                --interval="$INTERVAL_US" \
                --duration="${DURATION_MIN}m" \
                --histogram="$HIST_MAX_US" \
                --quiet \
    | tee "$OUTDIR/cyclictest.log" > /dev/null

# =============================================================================
# Summary
# =============================================================================

# With --histogram, cyclictest ends its output with summary lines:
#   # Min Latencies:       one column per tested core (4, then 5)
#   # Avg Latencies:
#   # Max Latencies:       <- the number that matters
#   # Histogram Overflows: wake-ups slower than HIST_MAX_US
grep -E "^# (Min|Avg|Max) Latencies|^# Histogram Overflows" \
    "$OUTDIR/cyclictest.log" > "$OUTDIR/summary.txt" || true

echo "=== Summary ($KERNEL_TYPE kernel, cores ${TEST_CPUS}, microseconds, one column per core) ==="
cat "$OUTDIR/summary.txt"
echo
echo "Compare the 'Max Latencies' line against a run on the other kernel."
echo "Check tegrastats.log to confirm CPUs were busy and GR3D_FREQ (GPU) was high."

# cleanup() runs automatically here because of the trap.
