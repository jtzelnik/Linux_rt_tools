#pragma once

#include <atomic>

namespace rt {

extern std::atomic<bool> g_stop;

static_assert(std::atomic<bool>::is_always_lock_free, "g_stop must be lock-free");

void install_sigint_handler();

void set_sigint_blocked(bool);

}