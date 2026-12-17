#include "rt_thread.h"

#include "throw.h"

rt::RtThread::RtThread(const RtThreadOptions& opts, std::function<void()> body)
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
    if (int e = pthread_create(&handle_, &attr, &RtThread::thread_entry, this))
        throw_posix(e, "pthread_create");
    joinable_ = true;
}

void rt::RtThread::join() noexcept {
    if (joinable_) {
            pthread_join(handle_, nullptr);
            joinable_ = false;
        }
}

void* rt::RtThread::thread_entry(void* self) {
    static_cast<rt::RtThread*>(self)->body_();
    return nullptr;
}