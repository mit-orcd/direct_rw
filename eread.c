#define _GNU_SOURCE
#include <fcntl.h>
#include <limits.h>
#include <numa.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PAGESIZE 4096
#define DEFAULT_BLOCKSIZE 1048576 // 1 MiB

int choose_numa_node_for_buffer(size_t needed_bytes) {
  if (numa_available() < 0) {
    printf("...info: NUMA not available, using default allocation\n");
    return -1;
  }

  int cpu = sched_getcpu();
  int local = (cpu >= 0) ? numa_node_of_cpu(cpu) : -1;

  printf("...info: current CPU %d, local NUMA node %d\n", cpu, local);

  // Try local node first
  if (local >= 0) {
    long long freep = 0;
    long long sizep = numa_node_size64(local, &freep);

    if (sizep >= 0) {
      printf("...info: node %d: free=%lld MB total=%lld MB\n", local,
             freep / (1024 * 1024), sizep / (1024 * 1024));

      if (freep >= 0 && (unsigned long long)freep >= needed_bytes) {
        printf("...info: selecting local node %d (sufficient memory)\n", local);
        return local;
      } else {
        printf("...info: local node %d insufficient memory\n", local);
      }
    }
  }

  // Fallback: find best node
  int best = -1;
  long long best_free = -1;

  for (int node = 0; node <= numa_max_node(); node++) {
    if (!numa_bitmask_isbitset(numa_all_nodes_ptr, node))
      continue;

    long long freep = 0;
    long long sizep = numa_node_size64(node, &freep);
    if (sizep < 0 || freep < 0)
      continue;

    printf("...info: node %d: free=%lld MB total=%lld MB\n", node,
           freep / (1024 * 1024), sizep / (1024 * 1024));

    if ((unsigned long long)freep >= needed_bytes && freep > best_free) {
      best = node;
      best_free = freep;
    }
  }

  if (best >= 0) {
    printf("...info: selecting node %d (max free memory)\n", best);
  } else {
    printf("...warn: no node has enough free memory, falling back\n");
  }

  return best;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    printf("Usage: %s <path> [block_count] [block_size]\n", argv[0]);
    return 1;
  }

  const char *path = argv[1];
  long block_count = -1;               // -1 = read until EOF
  long block_size = DEFAULT_BLOCKSIZE; // default 1 MiB

  if (argc > 2) {
    block_count = strtol(argv[2], NULL, 10);
    if (block_count <= 0) {
      fprintf(stderr, "...bust: block_count must be > 0\n");
      return 1;
    }
  }

  if (argc > 3) {
    block_size = strtol(argv[3], NULL, 10);

    if (block_size < PAGESIZE)
      block_size = PAGESIZE;

    if (block_size > UINT_MAX) {
      fprintf(stderr, "...bust: block size %ld > %u\n", block_size, UINT_MAX);
      return 1;
    }

    if (block_size % PAGESIZE != 0) {
      fprintf(stderr, "...bust: block size must be multiple of %d\n", PAGESIZE);
      return 1;
    }
  }

  int node = choose_numa_node_for_buffer((size_t)block_size);
  char *buffer = NULL;
  int used_numa = 0;

  if (node >= 0) {
    if (numa_run_on_node(node) != 0) {
      perror("numa_run_on_node");
    } else {
      printf("...info: bound process to NUMA node %d\n", node);
    }

    buffer = (char *)numa_alloc_onnode((size_t)block_size, node);
    if (buffer != NULL) {
      used_numa = 1;
      printf("...info: allocated buffer on node %d\n", node);
    } else {
      printf("...warn: numa_alloc_onnode failed on node %d\n", node);
      if (posix_memalign((void **)&buffer, PAGESIZE, (size_t)block_size) != 0) {
        perror("posix_memalign");
        return 1;
      }
      printf("...info: fallback allocation\n");
    }
  } else {
    if (posix_memalign((void **)&buffer, PAGESIZE, (size_t)block_size) != 0) {
      perror("posix_memalign");
      return 1;
    }
    printf("...info: fallback allocation\n");
  }

  int fd = open(path, O_RDONLY | O_DIRECT);
  if (fd < 0) {
    perror("open");
    if (used_numa == 1) {
      numa_free(buffer, (size_t)block_size);
    } else {
      free(buffer);
    }
    return 1;
  }

  int rc = posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(DONTNEED) before read: %s\n", strerror(rc));
  }

  rc = posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(RANDOM): %s\n", strerror(rc));
  }

  ssize_t bytes_read;
  ssize_t last_read = 0;
  unsigned long long total_read = 0;
  long blocks_done = 0;

  while (1) {
    if (block_count > 0 && blocks_done >= block_count)
      break;

    bytes_read = read(fd, buffer, (size_t)block_size);

    if (bytes_read < 0) {
      perror("read");
      close(fd);
      if (used_numa == 1) {
        numa_free(buffer, (size_t)block_size);
      } else {
        free(buffer);
      }
      return 1;
    }

    if (bytes_read == 0)
      break;

    total_read += (unsigned long long)bytes_read;
    last_read = bytes_read;
    blocks_done++;
  }

  rc = posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(DONTNEED) after read: %s\n", strerror(rc));
  }

  if (last_read >= 2) {
    unsigned long long lpos1 = (unsigned long long)last_read - 1;
    unsigned long long lpos2 = (unsigned long long)last_read - 2;

    printf("%llu bytes read, last two bytes: %.2x %.2x\n", total_read,
           (unsigned char)buffer[lpos2], (unsigned char)buffer[lpos1]);

    printf("%llu bytes read, last two chars: %c %c\n", total_read,
           buffer[lpos2], buffer[lpos1]);
  } else {
    printf("%llu bytes read\n", total_read);
  }

  close(fd);

  if (used_numa == 1) {
    numa_free(buffer, (size_t)block_size);
  } else {
    free(buffer);
  }

  return 0;
}