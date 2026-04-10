#ifndef BENCH_COMMON_H
#define BENCH_COMMON_H

#define _GNU_SOURCE
#include <limits.h>
#include <stddef.h>

#define PAGESIZE 4096
#define BLOCKSIZE 1048576
#define BLOCKCOUNT 1024

struct bench_config {
  const char *path;
  long block_count;
  long block_size;
};

struct bench_buffer {
  char *ptr;
  int used_numa;
  size_t size;
};

#endif
