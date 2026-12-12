#include "signal.h"
#include "throw.h"
#include <cerrno>
#include <signal.h>

std::atomic<bool> rt::g_stop{false};

namespace{
extern "C" void on_sigint(int){ rt::g_stop.store(true, std::memory_order_relaxed); }
}

void rt::install_sigint_handler() {
    struct sigaction sa{};
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, nullptr) != 0) throw_posix(errno, "sigaction");
}

// Block or unblock SIGINT for the calling thread. New threads inherit the
// mask, so blocking it around thread creation keeps it off the RT thread.
void rt::set_sigint_blocked(bool blocked) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    if (int e = pthread_sigmask(blocked ? SIG_BLOCK : SIG_UNBLOCK, &set, nullptr))
        throw_posix(e, "pthread_sigmask");
}