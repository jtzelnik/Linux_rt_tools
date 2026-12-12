// -----------------------------------------------------------------------------
// Memory: no page faults once the loop runs
// -----------------------------------------------------------------------------
// Size of the heap pool made resident up front. Size this for everything the
// application allocates after startup (all threads), with margin.

#pragma once
#include <cstddef>

namespace rt{
constexpr std::size_t kHeapPoolBytes{16 * 1024 * 1024};

void configure_memory();

[[gnu::noinline]] void prefault_stack() noexcept;

}