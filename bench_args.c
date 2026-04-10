#include "bench_args.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

int parse_bench_config(int argc, char **argv, struct bench_config *config) {
  if (argc < 2) {
    printf("Usage: %s <path> [block count [block size]]\n", argv[0]);
    return 1;
  }

  config->path = argv[1];

  config->block_count = BLOCKCOUNT;
  if (argc > 2) {
    config->block_count = strtol(argv[2], NULL, 10);
    if (config->block_count < 1)
      config->block_count = 1;
  }

  config->block_size = BLOCKSIZE;
  if (argc > 3) {
    config->block_size = strtol(argv[3], NULL, 10);

    if (config->block_size < PAGESIZE)
      config->block_size = PAGESIZE;

    if (config->block_size > UINT_MAX) {
      fprintf(stderr, "...bust: block size too large\n");
      return 1;
    }

    if (config->block_size % PAGESIZE != 0) {
      fprintf(stderr, "...bust: block size must align to %d\n", PAGESIZE);
      return 1;
    }
  }

  return 0;
}
