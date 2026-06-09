#include "bench_args.h"
#include "bench_time.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
  struct bench_config config;
  char *buffer;

  if (parse_bench_config(argc, argv, &config) != 0)
    return 1;

  if (posix_memalign((void **)&buffer, PAGESIZE, (size_t)config.block_size) != 0) {
    perror("posix_memalign");
    return 1;
  }

  int fd = open(config.path, O_RDONLY | O_DIRECT);
  if (fd < 0) {
    perror("open");
    free(buffer);
    return 1;
  }

  // -------- READ TIMING --------

  double t1 = now_sec();

  unsigned long long total = 0;
  ssize_t last_read = 0;

  for (long i = 0; i < config.block_count; i++) {
    ssize_t read_bytes = read(fd, buffer, (size_t)config.block_size);

    if (read_bytes < 0) {
      perror("read");
      close(fd);
      free(buffer);
      return 1;
    }

    if (read_bytes == 0)
      break;

    total += (unsigned long long)read_bytes;
    last_read = read_bytes;

    if (read_bytes != config.block_size)
      break;
  }

  double t2 = now_sec();

  // -------- LAST-BYTE CHECK --------

  if (last_read >= 2) {
    unsigned long long lpos1 = (unsigned long long)last_read - 1;
    unsigned long long lpos2 = (unsigned long long)last_read - 2;

    printf("%llu bytes read, last two bytes: %.2x %.2x\n",
           total, (unsigned char)buffer[lpos2], (unsigned char)buffer[lpos1]);
    printf("%llu bytes read, last two chars: %c %c\n",
           total, buffer[lpos2], buffer[lpos1]);
  } else {
    printf("%llu bytes read\n", total);
  }

  close(fd);
  free(buffer);

  double read_time = t2 - t1;

  // -------- OUTPUT: read_time,bytes_read --------

  printf("%.6f,%llu\n", read_time, total);

  return 0;
}
