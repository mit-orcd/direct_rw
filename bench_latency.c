#include "bench_latency.h"

#include <stdlib.h>
#include <string.h>

static int compare_double(const void *a, const void *b) {
  const double da = *(const double *)a;
  const double db = *(const double *)b;

  if (da < db)
    return -1;
  if (da > db)
    return 1;
  return 0;
}

static double percentile_from_sorted(const double *sorted,
                                     size_t sample_count,
                                     size_t pct) {
  size_t index;

  if (sample_count == 0)
    return 0.0;

  index = ((sample_count - 1) * pct) / 100;
  return sorted[index];
}

int compute_latency_stats(const double *samples,
                          size_t sample_count,
                          struct latency_stats *stats) {
  double *sorted;
  double sum = 0.0;
  size_t i;

  memset(stats, 0, sizeof(*stats));
  stats->sample_count = sample_count;

  if (sample_count == 0)
    return 0;

  sorted = malloc(sample_count * sizeof(*sorted));
  if (!sorted)
    return 1;

  memcpy(sorted, samples, sample_count * sizeof(*sorted));
  qsort(sorted, sample_count, sizeof(*sorted), compare_double);

  stats->min_sec = sorted[0];
  stats->max_sec = sorted[sample_count - 1];

  for (i = 0; i < sample_count; i++)
    sum += samples[i];

  stats->avg_sec = sum / sample_count;
  stats->p50_sec = percentile_from_sorted(sorted, sample_count, 50);
  stats->p95_sec = percentile_from_sorted(sorted, sample_count, 95);
  stats->p99_sec = percentile_from_sorted(sorted, sample_count, 99);

  free(sorted);
  return 0;
}
