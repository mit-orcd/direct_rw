#include "bench_args.h"
#include "bench_time.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int prepare_file_space(int fd, long block_count, size_t block_size) {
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

int main(int argc, char **argv) {
  struct bench_config config;
  char *buffer;

  if (parse_bench_config(argc, argv, &config) != 0)
    return 1;

  if (posix_memalign((void **)&buffer, PAGESIZE, (size_t)config.block_size) != 0) {
    perror("posix_memalign");
    return 1;
  }

  // Non-zero data so storage cannot dedup/compress the writes away.
  srand(0);
  for (long i = 0; i < config.block_size; i++)
    buffer[i] = 65 + rand() % 26;

  int fd = open(config.path, O_CREAT | O_TRUNC | O_WRONLY | O_DIRECT, S_IRWXU);
  if (fd < 0) {
    perror("open");
    free(buffer);
    return 1;
  }

  // Preallocate before the timer so write_time measures only the write loop.
  if (prepare_file_space(fd, config.block_count, (size_t)config.block_size) != 0) {
    close(fd);
    free(buffer);
    return 1;
  }

  // -------- WRITE TIMING --------

  double t1 = now_sec();

  unsigned long long total = 0;

  for (long i = 0; i < config.block_count; i++) {
    ssize_t written = write(fd, buffer, (size_t)config.block_size);

    if (written < 0) {
      perror("write");
      close(fd);
      free(buffer);
      return 1;
    }

    if (written != config.block_size) {
      fprintf(stderr, "...bust: short write: got %zd expected %ld\n",
              written, config.block_size);
      close(fd);
      free(buffer);
      return 1;
    }

    total += (unsigned long long)written;
  }

  double t2 = now_sec();

  // -------- SYNC TIMING --------

  double t3 = now_sec();

  if (fdatasync(fd) != 0) {
    perror("fdatasync");
    close(fd);
    free(buffer);
    return 1;
  }

  double t4 = now_sec();

  // -------- LAST-BYTE CHECK --------

  if (config.block_size >= 2) {
    unsigned long long lpos1 = (unsigned long long)config.block_size - 1;
    unsigned long long lpos2 = (unsigned long long)config.block_size - 2;

    printf("%llu bytes written, last two bytes: %.2x %.2x\n",
           total, (unsigned char)buffer[lpos2], (unsigned char)buffer[lpos1]);
    printf("%llu bytes written, last two chars: %c %c\n",
           total, buffer[lpos2], buffer[lpos1]);
  } else {
    printf("%llu bytes written\n", total);
  }

  close(fd);
  free(buffer);

  double write_time = t2 - t1;
  double sync_time = t4 - t3;

  // -------- OUTPUT: write_time,sync_time --------

  printf("%.6f,%.6f\n", write_time, sync_time);

  return 0;
}
