#define _GNU_SOURCE
#include <fcntl.h>
#include <limits.h>
#include <numa.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PAGESIZE 4096
#define BLOCKSIZE 1048576
#define BLOCKCOUNT 1024

// ---------------- TIME ----------------

static double now_sec() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

// ---------------- NUMA ----------------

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

// ---------------- CLEANUP ----------------

static void cleanup(char *buffer, int used_numa, size_t size) {
  if (!buffer)
    return;

  if (used_numa)
    numa_free(buffer, size);
  else
    free(buffer);
}

// ---------------- MAIN ----------------

int main(int argc, char **argv) {
  if (argc < 2) {
    printf("Usage: %s <path> [block count [block size]]\n", argv[0]);
    return 1;
  }

  long block_count = BLOCKCOUNT;
  if (argc > 2) {
    block_count = strtol(argv[2], NULL, 10);
    if (block_count < 1)
      block_count = 1;
  }

  long block_size = BLOCKSIZE;
  if (argc > 3) {
    block_size = strtol(argv[3], NULL, 10);

    if (block_size < PAGESIZE)
      block_size = PAGESIZE;

    if (block_size > UINT_MAX) {
      fprintf(stderr, "...bust: block size too large\n");
      return 1;
    }

    if (block_size % PAGESIZE != 0) {
      fprintf(stderr, "...bust: block size must align to %d\n", PAGESIZE);
      return 1;
    }
  }

  // -------- NUMA allocation --------

  int node = choose_numa_node_for_buffer((size_t)block_size);
  char *buffer = NULL;
  int used_numa = 0;

  if (node >= 0) {
    numa_run_on_node(node);

    buffer = numa_alloc_onnode((size_t)block_size, node);
    if (buffer) {
      used_numa = 1;
    }
  }

  if (!buffer) {
    if (posix_memalign((void **)&buffer, PAGESIZE, (size_t)block_size) != 0) {
      perror("posix_memalign");
      return 1;
    }
  }

  // -------- OPEN --------

  int flags = O_RDONLY | O_DIRECT;

  printf("...info: open flags: O_RDONLY | O_DIRECT (read only, direct I/O, no page cache)\n");

  int fd = open(argv[1], flags);
  if (fd < 0) {
    perror("open");
    cleanup(buffer, used_numa, block_size);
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

  for (long i = 0; i < block_count; i++) {
    read_bytes = read(fd, buffer, (size_t)block_size);

    if (read_bytes < 0) {
      perror("read");
      close(fd);
      cleanup(buffer, used_numa, block_size);
      return 1;
    }

    if (read_bytes == 0) {
      break;
    }

    total += (unsigned long long)read_bytes;
    last_read = read_bytes;

    if (read_bytes != block_size) {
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
           (unsigned char)buffer[lpos2],
           (unsigned char)buffer[lpos1]);

    printf("%llu bytes read, last two chars: %c %c\n",
           total,
           buffer[lpos2],
           buffer[lpos1]);
  } else {
    printf("%llu bytes read\n", total);
  }

  close(fd);
  cleanup(buffer, used_numa, block_size);

  double read_time = t2 - t1;
  double cache_drop_time = t4 - t3;

  // -------- OUTPUT --------

  printf("%.6f,%.6f\n", read_time, cache_drop_time);

  return 0;
}