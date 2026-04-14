#include "bench_numa.h"

#include <errno.h>
#include <numa.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int numa_enabled_from_env(void) {
  const char *value = getenv("DIRECT_RW_NUMA");

  if (!value || value[0] == '\0')
    return 0;

  if (strcmp(value, "1") == 0 ||
      strcmp(value, "true") == 0 ||
      strcmp(value, "TRUE") == 0 ||
      strcmp(value, "yes") == 0 ||
      strcmp(value, "YES") == 0)
    return 1;

  if (strcmp(value, "0") == 0 ||
      strcmp(value, "false") == 0 ||
      strcmp(value, "FALSE") == 0 ||
      strcmp(value, "no") == 0 ||
      strcmp(value, "NO") == 0)
    return 0;

  fprintf(stderr,
          "...warn: unrecognized DIRECT_RW_NUMA=%s, NUMA remains disabled\n",
          value);
  return 0;
}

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

static int pin_process_to_cpu(int cpu) {
  cpu_set_t cpuset;

  if (cpu < 0)
    return -1;

  CPU_ZERO(&cpuset);
  CPU_SET(cpu, &cpuset);

  if (sched_setaffinity(0, sizeof(cpuset), &cpuset) != 0) {
    fprintf(stderr,
            "...warn: sched_setaffinity(cpu %d) failed: %s\n",
            cpu,
            strerror(errno));
    return -1;
  }

  printf("...info: pinned process to CPU %d\n", cpu);
  return 0;
}

int alloc_bench_buffer(struct bench_buffer *buffer, size_t size) {
  int cpu;
  int node;
  int rc;

  buffer->ptr = NULL;
  buffer->used_numa = 0;
  buffer->size = size;

  if (numa_enabled_from_env()) {
    cpu = sched_getcpu();
    if (cpu >= 0)
      pin_process_to_cpu(cpu);
    else
      printf("...info: could not determine current CPU, leaving process unpinned\n");

    node = choose_numa_node_for_buffer(size);

    if (node >= 0) {
      buffer->ptr = numa_alloc_onnode(size, node);
      if (buffer->ptr)
        buffer->used_numa = 1;
    }
  } else {
    printf("...info: NUMA disabled, using default aligned allocation\n");
  }

  if (!buffer->ptr) {
    rc = posix_memalign((void **)&buffer->ptr, PAGESIZE, size);
    if (rc != 0) {
      fprintf(stderr,
              "...bust: posix_memalign failed: %s\n",
              strerror(rc));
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
