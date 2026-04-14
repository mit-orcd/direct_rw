#include "bench_args.h"
#include "bench_latency.h"
#include "bench_numa.h"
#include "bench_time.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int write_latency_samples_if_requested(const double *latencies,
                                              size_t sample_count) {
  const char *path = getenv("DIRECT_RW_LATENCY_FILE");
  FILE *fp;

  if (!path || path[0] == '\0')
    return 0;

  fp = fopen(path, "w");
  if (!fp) {
    perror("fopen latency file");
    return 1;
  }

  for (size_t i = 0; i < sample_count; i++) {
    if (fprintf(fp, "%.9f\n", latencies[i] * 1000.0) < 0) {
      fclose(fp);
      fprintf(stderr, "...bust: could not write latency samples to %s\n", path);
      return 1;
    }
  }

  if (fclose(fp) != 0) {
    perror("fclose latency file");
    return 1;
  }

  return 0;
}

int main(int argc, char **argv) {
  struct bench_config config;
  struct bench_buffer buffer;
  struct latency_stats latency_stats;
  double *latencies;

  if (parse_bench_config(argc, argv, &config) != 0)
    return 1;

  if (alloc_bench_buffer(&buffer, (size_t)config.block_size) != 0)
    return 1;

  latencies = calloc((size_t)config.block_count, sizeof(*latencies));
  if (!latencies) {
    perror("calloc");
    free_bench_buffer(&buffer);
    return 1;
  }

  // -------- OPEN --------

  int flags = O_RDONLY | O_DIRECT;

  printf("...info: open flags: O_RDONLY | O_DIRECT (read only, direct I/O, no page cache)\n");

  int fd = open(config.path, flags);
  if (fd < 0) {
    perror("open");
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  // -------- posix_fadvise --------

  posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
  posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
  posix_fadvise(fd, 0, 0, POSIX_FADV_NOREUSE);

  // -------- READ TIMING --------

  double t1 = now_sec();

  ssize_t read_bytes;
  unsigned long long total = 0;
  ssize_t last_read = 0;
  size_t read_count = 0;

  for (long i = 0; i < config.block_count; i++) {
    double io_t1 = now_sec();
    read_bytes = read(fd, buffer.ptr, (size_t)config.block_size);
    double io_t2 = now_sec();

    if (read_bytes < 0) {
      perror("read");
      close(fd);
      free(latencies);
      free_bench_buffer(&buffer);
      return 1;
    }

    if (read_bytes == 0) {
      break;
    }

    total += (unsigned long long)read_bytes;
    last_read = read_bytes;
    latencies[read_count++] = io_t2 - io_t1;

    if (read_bytes != config.block_size) {
      break;
    }
  }

  double t2 = now_sec();

  // -------- CACHE-DROP TIMING --------

  double t3 = now_sec();

  posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);

  double t4 = now_sec();

  // -------- LAST-BYTE CHECK --------

  if (last_read >= 2) {
    unsigned long long lpos1 = (unsigned long long)last_read - 1;
    unsigned long long lpos2 = (unsigned long long)last_read - 2;

    printf("%llu bytes read, last two bytes: %.2x %.2x\n",
           total,
           (unsigned char)buffer.ptr[lpos2],
           (unsigned char)buffer.ptr[lpos1]);

    printf("%llu bytes read, last two chars: %c %c\n",
           total,
           buffer.ptr[lpos2],
           buffer.ptr[lpos1]);
  } else {
    printf("%llu bytes read\n", total);
  }

  if (compute_latency_stats(latencies, read_count, &latency_stats) != 0) {
    fprintf(stderr, "...bust: could not compute latency stats\n");
    close(fd);
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  if (latency_stats.sample_count > 0) {
    printf("...info: read latency ms avg=%.6f min=%.6f p50=%.6f p95=%.6f p99=%.6f max=%.6f\n",
           latency_stats.avg_sec * 1000.0,
           latency_stats.min_sec * 1000.0,
           latency_stats.p50_sec * 1000.0,
           latency_stats.p95_sec * 1000.0,
           latency_stats.p99_sec * 1000.0,
           latency_stats.max_sec * 1000.0);
  }

  if (write_latency_samples_if_requested(latencies, read_count) != 0) {
    close(fd);
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  close(fd);
  free(latencies);
  free_bench_buffer(&buffer);

  double read_time = t2 - t1;
  double cache_drop_time = t4 - t3;

  // -------- OUTPUT --------

  printf("%.6f,%.6f,%llu\n", read_time, cache_drop_time, total);

  return 0;
}
