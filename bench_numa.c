#include "bench_numa.h"

#include <numa.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>

int choose_numa_node_for_buffer(size_t needed_bytes) {
  if (numa_available() < 0) {
    printf("...info: NUMA not available, using default allocation\n");
    return -1;
  }

  int cpu = sched_getcpu();
  int local = (cpu >= 0) ? numa_node_of_cpu(cpu) : -1;

  printf("...info: current CPU %d, local NUMA node %d\n", cpu, local);

  if (local >= 0) {
    long long freep = 0;
    long long sizep = numa_node_size64(local, &freep);

    if (sizep >= 0 &&
        freep >= 0 &&
        (unsigned long long)freep >= needed_bytes) {
      printf("...info: selecting local node %d\n", local);
      return local;
    }
  }

  int best = -1;
  long long best_free = -1;

  for (int node = 0; node <= numa_max_node(); node++) {
    if (!numa_bitmask_isbitset(numa_all_nodes_ptr, node))
      continue;

    long long freep = 0;
    long long sizep = numa_node_size64(node, &freep);
    if (sizep < 0 || freep < 0)
      continue;

    if ((unsigned long long)freep >= needed_bytes && freep > best_free) {
      best = node;
      best_free = freep;
    }
  }

  return best;
}

int alloc_bench_buffer(struct bench_buffer *buffer, size_t size) {
  int node;

  buffer->ptr = NULL;
  buffer->used_numa = 0;
  buffer->size = size;

  node = choose_numa_node_for_buffer(size);

  if (node >= 0) {
    numa_run_on_node(node);

    buffer->ptr = numa_alloc_onnode(size, node);
    if (buffer->ptr)
      buffer->used_numa = 1;
  }

  if (!buffer->ptr) {
    if (posix_memalign((void **)&buffer->ptr, PAGESIZE, size) != 0) {
      perror("posix_memalign");
      return 1;
    }
  }

  return 0;
}

void free_bench_buffer(struct bench_buffer *buffer) {
  if (!buffer->ptr)
    return;

  if (buffer->used_numa)
    numa_free(buffer->ptr, buffer->size);
  else
    free(buffer->ptr);

  buffer->ptr = NULL;
  buffer->used_numa = 0;
  buffer->size = 0;
}
