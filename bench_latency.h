#ifndef BENCH_LATENCY_H
#define BENCH_LATENCY_H

#include "bench_common.h"

struct latency_stats {
  double min_sec;
  double max_sec;
  double avg_sec;
  double p50_sec;
  double p95_sec;
  double p99_sec;
  size_t sample_count;
};

int compute_latency_stats(const double *samples,
                          size_t sample_count,
                          struct latency_stats *stats);

#endif
