#pragma once
#include "latency_stats.h"
#include "config.h"

namespace rt {

void report_placement();

void periodic_loop(const Config&, LatencyStats&);
}