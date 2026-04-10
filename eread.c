#include "bench_args.h"
#include "bench_numa.h"
#include "bench_time.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv) {
  struct bench_config config;
  struct bench_buffer buffer;

  if (parse_bench_config(argc, argv, &config) != 0)
    return 1;

  if (alloc_bench_buffer(&buffer, (size_t)config.block_size) != 0)
    return 1;

  // -------- OPEN --------

  int flags = O_RDONLY | O_DIRECT;

  printf("...info: open flags: O_RDONLY | O_DIRECT (read only, direct I/O, no page cache)\n");

  int fd = open(config.path, flags);
  if (fd < 0) {
    perror("open");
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

  for (long i = 0; i < config.block_count; i++) {
    read_bytes = read(fd, buffer.ptr, (size_t)config.block_size);

    if (read_bytes < 0) {
      perror("read");
      close(fd);
      free_bench_buffer(&buffer);
      return 1;
    }

    if (read_bytes == 0) {
      break;
    }

    total += (unsigned long long)read_bytes;
    last_read = read_bytes;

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

  close(fd);
  free_bench_buffer(&buffer);

  double read_time = t2 - t1;
  double cache_drop_time = t4 - t3;

  // -------- OUTPUT --------

  printf("%.6f,%.6f\n", read_time, cache_drop_time);

  return 0;
}
