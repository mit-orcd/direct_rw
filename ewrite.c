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
#define BLOCKSIZE 1048576
#define BLOCKCOUNT 1024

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

static void cleanup_buffer(char *buffer, int used_numa, size_t block_size) {
  if (buffer == NULL)
    return;

  if (used_numa == 1) {
    numa_free(buffer, block_size);
  } else {
    free(buffer);
  }
}

int main(int argc, char **argv) {
  if (argc < 2) {
    printf("Usage: %s <path> [block count [block size]]\n", argv[0]);
    return 1;
  }

  long block_count = BLOCKCOUNT;
  if (argc > 2) {
    block_count = strtol(argv[2], NULL, 10);

    if (block_count < 1) {
      block_count = 1;
    }
  }

  long block_size = BLOCKSIZE;
  if (argc > 3) {
    block_size = strtol(argv[3], NULL, 10);

    if (block_size < PAGESIZE) {
      block_size = PAGESIZE;
    }

    if (block_size > UINT_MAX) {
      fprintf(stderr, "...bust: block size %ld can't be bigger than %u bytes\n",
              block_size, UINT_MAX);
      return 1;
    }

    if (block_size % PAGESIZE != 0) {
      fprintf(
          stderr,
          "...bust: block size in bytes must be multiples of page size %d\n",
          PAGESIZE);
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

  // Fill the aligned buffer directly
  srand(0);
  for (long i = 0; i < block_size; i++) {
    buffer[i] = 65 + rand() % 26;
  }

  int fp = open(argv[1], O_CREAT | O_TRUNC | O_WRONLY | O_DIRECT, S_IRWXU);
  if (fp < 0) {
    perror("open");
    cleanup_buffer(buffer, used_numa, (size_t)block_size);
    return 1;
  }

  int rc = posix_fadvise(fp, 0, 0, POSIX_FADV_DONTNEED);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(DONTNEED) before write: %s\n", strerror(rc));
  }

  rc = posix_fadvise(fp, 0, 0, POSIX_FADV_SEQUENTIAL);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(SEQUENTIAL): %s\n", strerror(rc));
  }

  rc = posix_fadvise(fp, 0, 0, POSIX_FADV_NOREUSE);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(NOREUSE): %s\n", strerror(rc));
  }

  ssize_t bytes_written = 0;
  unsigned long long total_written = 0;

  for (long i = 0; i < block_count; i++) {
    bytes_written = write(fp, buffer, (size_t)block_size);
    if (bytes_written < 0) {
      perror("write");
      close(fp);
      cleanup_buffer(buffer, used_numa, (size_t)block_size);
      return 1;
    }

    if (bytes_written != block_size) {
      fprintf(stderr, "...bust: short write: got %zd expected %ld\n",
              bytes_written, block_size);
      close(fp);
      cleanup_buffer(buffer, used_numa, (size_t)block_size);
      return 1;
    }

    total_written += (unsigned long long)bytes_written;
  }

  if (fdatasync(fp) != 0) {
    perror("fdatasync");
    close(fp);
    cleanup_buffer(buffer, used_numa, (size_t)block_size);
    return 1;
  }

  rc = posix_fadvise(fp, 0, 0, POSIX_FADV_DONTNEED);
  if (rc != 0) {
    fprintf(stderr, "posix_fadvise(DONTNEED) after write: %s\n", strerror(rc));
  }

  close(fp);
  cleanup_buffer(buffer, used_numa, (size_t)block_size);

  printf("%llu\n", total_written);
  return 0;
}