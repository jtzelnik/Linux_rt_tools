#include "mem.h"
#include "throw.h"
#include <cstdlib>
#include <errno.h>
#include <sys/mman.h>
#include <malloc.h>
#include <array>

void rt::configure_memory() {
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
[[gnu::noinline]] void rt::prefault_stack() noexcept {
    constexpr std::size_t kBytes = 256 * 1024;
    constexpr std::size_t kPage  = 4096;
    std::array<volatile std::byte, kBytes> buffer;
    for (std::size_t i = 0; i < kBytes; i += kPage) buffer[i] = std::byte{0};
}