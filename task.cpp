#include "task.h"

namespace {
volatile double g_sink;
}

void rt::task() noexcept {
    double x = 0.0;
    for (int i = 0; i < 100; ++i) x += i * 0.5;
    g_sink = x;
}