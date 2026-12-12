#pragma once

#include <chrono>
#include <optional>

namespace rt{

struct Config {
    int          cpu      = 4;      // isolated core to run on
    std::chrono::microseconds period   = std::chrono::microseconds{200};  // loop period (5 kHz)
    std::chrono::seconds      duration = std::chrono::seconds{10};
    int          priority = 80;     // SCHED_FIFO, 1-99
};

std::optional<Config> parse_args(int, char**);

} //namespace rt