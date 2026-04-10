#ifndef BENCH_NUMA_H
#define BENCH_NUMA_H

#include "bench_common.h"

int choose_numa_node_for_buffer(size_t needed_bytes);
int alloc_bench_buffer(struct bench_buffer *buffer, size_t size);
void free_bench_buffer(struct bench_buffer *buffer);

#endif
