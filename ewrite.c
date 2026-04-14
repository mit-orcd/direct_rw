#include "bench_args.h"
#include "bench_latency.h"
#include "bench_numa.h"
#include "bench_time.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

struct write_worker_args {
  int fd;
  const char *buffer;
  size_t block_size;
  long start_block;
  long end_block;
  double *latencies;
  ssize_t error_code;
  long error_block_index;
  ssize_t short_write_size;
};

static int get_writer_count_from_env(void) {
  const char *env_value = getenv("DIRECT_RW_WRITERS");
  char *endptr;
  long parsed;

  if (!env_value)
    return 0;

  errno = 0;
  parsed = strtol(env_value, &endptr, 10);
  if (errno != 0 || endptr == env_value || *endptr != '\0' || parsed < 1) {
    fprintf(stderr,
            "...bust: DIRECT_RW_WRITERS must be an integer >= 1\n");
    return -1;
  }

  if (parsed > INT_MAX) {
    fprintf(stderr,
            "...bust: DIRECT_RW_WRITERS too large\n");
    return -1;
  }

  return (int)parsed;
}

static void *write_worker_main(void *arg) {
  struct write_worker_args *worker = (struct write_worker_args *)arg;

  worker->error_code = 0;
  worker->error_block_index = -1;
  worker->short_write_size = 0;

  for (long block = worker->start_block; block < worker->end_block; block++) {
    off_t offset = (off_t)block * (off_t)worker->block_size;
    double io_t1 = now_sec();
    ssize_t written = pwrite(worker->fd, worker->buffer, worker->block_size, offset);
    double io_t2 = now_sec();

    if (written < 0) {
      worker->error_code = errno;
      worker->error_block_index = block;
      return NULL;
    }

    if ((size_t)written != worker->block_size) {
      worker->error_code = 0;
      worker->error_block_index = block;
      worker->short_write_size = written;
      return NULL;
    }

    worker->latencies[block] = io_t2 - io_t1;
  }

  return NULL;
}

static int prepare_parallel_file_space(int fd,
                                       long block_count,
                                       size_t block_size) {
  off_t total_bytes = (off_t)block_count * (off_t)block_size;
  int rc;

  rc = posix_fallocate(fd, 0, total_bytes);
  if (rc == 0)
    return 0;

  if (rc == EOPNOTSUPP || rc == ENOSYS) {
    if (ftruncate(fd, total_bytes) != 0) {
      perror("ftruncate");
      return 1;
    }
    return 0;
  }

  errno = rc;
  perror("posix_fallocate");
  return 1;
}

static int run_parallel_writes(int fd,
                               const char *buffer,
                               long block_count,
                               size_t block_size,
                               int writer_count,
                               double *latencies) {
  pthread_t *threads;
  struct write_worker_args *workers;
  int result = 0;
  int created = 0;

  threads = calloc((size_t)writer_count, sizeof(*threads));
  workers = calloc((size_t)writer_count, sizeof(*workers));
  if (!threads || !workers) {
    perror("calloc");
    free(threads);
    free(workers);
    return 1;
  }

  for (int i = 0; i < writer_count; i++) {
    long start_block = (block_count * i) / writer_count;
    long end_block = (block_count * (i + 1)) / writer_count;

    workers[i].fd = fd;
    workers[i].buffer = buffer;
    workers[i].block_size = block_size;
    workers[i].start_block = start_block;
    workers[i].end_block = end_block;
    workers[i].latencies = latencies;

    int rc = pthread_create(&threads[i], NULL, write_worker_main, &workers[i]);
    if (rc != 0) {
      fprintf(stderr,
              "...bust: pthread_create worker %d failed: %s\n",
              i,
              strerror(rc));
      result = 1;
      created = i;
      goto join_threads;
    }

    created = i + 1;
  }

join_threads:
  for (int i = 0; i < created; i++) {
    int rc = pthread_join(threads[i], NULL);
    if (rc != 0) {
      fprintf(stderr,
              "...bust: pthread_join worker %d failed: %s\n",
              i,
              strerror(rc));
      result = 1;
    }
  }

  if (result == 0) {
    for (int i = 0; i < created; i++) {
      if (workers[i].error_code != 0) {
        errno = (int)workers[i].error_code;
        perror("pwrite");
        result = 1;
        break;
      }

      if (workers[i].error_block_index >= 0) {
        fprintf(stderr,
                "...bust: short write: got %zd expected %zu\n",
                workers[i].short_write_size,
                block_size);
        result = 1;
        break;
      }
    }
  }

  free(threads);
  free(workers);
  return result;
}

int main(int argc, char **argv) {
  struct bench_config config;
  struct bench_buffer buffer;
  struct latency_stats latency_stats;
  double *latencies;
  int writer_count;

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

  // Fill buffer
  srand(0);
  for (long i = 0; i < config.block_size; i++) {
    buffer.ptr[i] = 65 + rand() % 26;
  }

  writer_count = get_writer_count_from_env();
  if (writer_count < 0) {
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  // -------- OPEN --------

  int flags = O_CREAT | O_TRUNC | O_WRONLY | O_DIRECT;

  printf("...info: open flags: O_CREAT | O_TRUNC | O_WRONLY | O_DIRECT (create if missing, truncate existing file, write only, direct I/O, no page cache)\n");

  int fd = open(config.path, flags, S_IRWXU);
  if (fd < 0) {
    perror("open");
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  // -------- posix_fadvise --------

  posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
  posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
  posix_fadvise(fd, 0, 0, POSIX_FADV_NOREUSE);

  // -------- WRITE TIMING --------

  double t1 = now_sec();

  ssize_t written_bytes;
  unsigned long long total = 0;

  if (prepare_parallel_file_space(fd,
                                  config.block_count,
                                  (size_t)config.block_size) != 0) {
    close(fd);
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  if (writer_count == 0) {
    for (long i = 0; i < config.block_count; i++) {
      double io_t1 = now_sec();
      written_bytes = write(fd, buffer.ptr, (size_t)config.block_size);
      double io_t2 = now_sec();

      if (written_bytes < 0) {
        perror("write");
        close(fd);
        free(latencies);
        free_bench_buffer(&buffer);
        return 1;
      }

      if (written_bytes != config.block_size) {
        fprintf(stderr, "...bust: short write: got %zd expected %ld\n",
                written_bytes, config.block_size);
        close(fd);
        free(latencies);
        free_bench_buffer(&buffer);
        return 1;
      }

      total += (unsigned long long)written_bytes;
      latencies[i] = io_t2 - io_t1;
    }
  } else {
    if (run_parallel_writes(fd,
                            buffer.ptr,
                            config.block_count,
                            (size_t)config.block_size,
                            writer_count,
                            latencies) != 0) {
      close(fd);
      free(latencies);
      free_bench_buffer(&buffer);
      return 1;
    }

    total = (unsigned long long)config.block_count *
            (unsigned long long)config.block_size;
  }

  double t2 = now_sec();

  // -------- SYNC TIMING --------

  double t3 = now_sec();

  if (fdatasync(fd) != 0) {
    perror("fdatasync");
    close(fd);
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  double t4 = now_sec();

  posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);

  // -------- LAST-BYTE CHECK --------

  if (config.block_size >= 2) {
    unsigned long long lpos1 = (unsigned long long)config.block_size - 1;
    unsigned long long lpos2 = (unsigned long long)config.block_size - 2;

    printf("%llu bytes written, last two bytes: %.2x %.2x\n",
           total,
           (unsigned char)buffer.ptr[lpos2],
           (unsigned char)buffer.ptr[lpos1]);

    printf("%llu bytes written, last two chars: %c %c\n",
           total,
           buffer.ptr[lpos2],
           buffer.ptr[lpos1]);
  } else {
    printf("%llu bytes written\n", total);
  }

  if (compute_latency_stats(latencies,
                            (size_t)config.block_count,
                            &latency_stats) != 0) {
    fprintf(stderr, "...bust: could not compute latency stats\n");
    close(fd);
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  if (latency_stats.sample_count > 0) {
    printf("...info: write latency ms avg=%.6f min=%.6f p50=%.6f p95=%.6f p99=%.6f max=%.6f\n",
           latency_stats.avg_sec * 1000.0,
           latency_stats.min_sec * 1000.0,
           latency_stats.p50_sec * 1000.0,
           latency_stats.p95_sec * 1000.0,
           latency_stats.p99_sec * 1000.0,
           latency_stats.max_sec * 1000.0);
  }

  if (write_latency_samples_if_requested(latencies,
                                         (size_t)config.block_count) != 0) {
    close(fd);
    free(latencies);
    free_bench_buffer(&buffer);
    return 1;
  }

  close(fd);
  free(latencies);
  free_bench_buffer(&buffer);

  double write_time = t2 - t1;
  double sync_time = t4 - t3;

  // -------- OUTPUT --------

  printf("%.6f,%.6f\n", write_time, sync_time);

  return 0;
}
