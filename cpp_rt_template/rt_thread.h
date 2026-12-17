#pragma once

#include <functional>
#include <cstddef>
#include <pthread.h>

namespace rt {

struct RtThreadOptions {
    int cpu{};
    int priority{0};
    std::size_t stack_size{512 * 1024};
};

class RtThread {
public:
    RtThread(const RtThreadOptions&, std::function<void()>);
    //remember the std::function<void()>&& alternative

    ~RtThread() {join();}

    void join() noexcept;

    RtThread(const RtThread&) = delete;
    RtThread& operator=(const RtThread&) = delete;
    RtThread(RtThread&&) = delete;
    RtThread& operator=(RtThread&&) = delete;

private:
    static void* thread_entry(void*);

    std::function<void()> body_;
    pthread_t handle_{};
    bool joinable_{false};
};

}