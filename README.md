# direct_rw

Small, purpose-built direct I/O benchmarks for measuring single-stream large-file read and write throughput with `O_DIRECT`, plus shell drivers for running many of them in parallel.

This repository contains two C programs:

- `ewrite`: writes a file using direct I/O and reports write time plus `fdatasync()` time
- `eread`: reads a file using direct I/O and reports read time

It also contains two shell drivers:

- `ewrite.sh`: launches many `ewrite` jobs in parallel and aggregates throughput
- `eread.sh`: launches many `eread` jobs in parallel and aggregates throughput

The code is intentionally as simple as possible and tuned for fast single-threaded read/write. It is designed for storage benchmarking, not for general-purpose file copying.

## Quick Start

```bash
make                                  # builds ./ewrite and ./eread

# single file: write then read back 8 GiB (8192 blocks x 1 MiB)
./ewrite /mnt/test/dat001 8192 1048576
./eread  /mnt/test/dat001 8192 1048576

# the usual benchmark: 64 files written/read concurrently, one process each
./ewrite.sh /mnt/test 1 64
./eread.sh  /mnt/test 1 64
```

Every run ends with a one-line summary whose last field is throughput in GiB/s.

## Design

`ewrite` and `eread` are deliberately single-threaded, synchronous, one-file-per-process tools:

- `ewrite` writes its file with a sequential `write()` loop
- `eread` reads its file with a sequential `read()` loop
- buffers are page-aligned (`posix_memalign`, `4096` bytes) as required by `O_DIRECT`
- `ewrite` preallocates the file (`posix_fallocate`, falling back to `ftruncate`) before writing

Aggregate HPC bandwidth is achieved by launching many independent processes via the shell
drivers, not by threads inside a single binary.

## Features

- Direct I/O via `O_DIRECT`
- Page-aligned buffers suitable for direct I/O
- Configurable block size and block count
- Per-job timing output in CSV form
- Multi-file parallel orchestration through shell scripts
- File preallocation in `ewrite` before data writes begin

## Repository Layout

- `ewrite.c`: direct-write benchmark
- `eread.c`: direct-read benchmark
- `bench_common.h`: shared constants and config struct
- `bench_args.c`, `bench_args.h`: shared argument parsing
- `bench_time.c`, `bench_time.h`: shared monotonic timing helper
- `ewrite.sh`: parallel multi-file write launcher
- `eread.sh`: parallel multi-file read launcher
- `profile.sh`: optional `strace`/`perf` profiling harness
- `sweep.sh`: optional concurrency scaling sweep
- `Makefile`: build rules

## Build Requirements

You need:

- `gcc`
- `make`
- a Linux filesystem and kernel that support `O_DIRECT`
- `bash` and `bc` for the shell wrappers

## Build

```bash
make
```

This builds:

- `./ewrite`
- `./eread`

To rebuild from scratch:

```bash
make clean
make
```

## Program Usage

### `ewrite`

```bash
./ewrite <path> [block_count [block_size]]
```

Arguments:

- `path`: output file path
- `block_count`: number of blocks to write, default `1024`
- `block_size`: bytes per block, default `1048576`

Notes:

- `block_size` is clamped to at least `4096`
- `block_size` must be a multiple of `4096`
- the file is opened with `O_CREAT | O_TRUNC | O_WRONLY | O_DIRECT`
- the file is preallocated before the write loop begins
- the program prints the last two bytes and characters from the buffer
- the final output line is:

```text
<write_time_seconds>,<fdatasync_time_seconds>
```

Example:

```bash
./ewrite /mnt/test/dat001 8192 1048576
```

### `eread`

```bash
./eread <path> [block_count [block_size]]
```

Arguments:

- `path`: input file path
- `block_count`: maximum number of blocks to read, default `1024`
- `block_size`: bytes per block, default `1048576`

Notes:

- `block_size` is clamped to at least `4096`
- `block_size` must be a multiple of `4096`
- the file is opened with `O_RDONLY | O_DIRECT`
- reading stops on EOF or short read
- the program prints the last two bytes and characters from the buffer
- the final output line is:

```text
<read_time_seconds>,<bytes_read>
```

Example:

```bash
./eread /mnt/test/dat001 8192 1048576
```

## Shell Drivers

The shell wrappers launch one benchmark process per file and then summarize the timing results
across all successful jobs. With `--verbose`, each job's per-process timing line is printed before
the final aggregate summary. `eread.sh` computes total volume from the actual bytes each job
reports, so EOF and short reads are reflected in the summary.

### `ewrite.sh`

```bash
./ewrite.sh [--verbose] <directory> [first_index [last_index [block_count [block_size]]]]
```

Defaults:

- `first_index = 1`
- `last_index = 10`
- `block_count = 102400`
- `block_size = 1048576`

It creates files like `dat01`, `dat02`, `dat03`, with width implied by `last_index`.

By default it prints a single summary line: jobs succeeded/started, total GiB written, elapsed
time, and aggregate throughput in GiB/s. Add `--verbose` for per-job timing plus average/max
write and `fdatasync` time.

### `eread.sh`

```bash
./eread.sh [--verbose] <directory> [first_index [last_index [block_count [block_size]]]]
```

Defaults are the same as `ewrite.sh`.

By default it prints a single summary line: jobs succeeded/started, total GiB read, elapsed
time, and aggregate throughput in GiB/s. Add `--verbose` for per-job timing plus average/max
read time. Total volume is computed from the bytes each job actually read, so EOF and short
reads are reflected.

## Timing Semantics

### `ewrite`

The reported write time measures only the write loop. File preallocation happens before the
write timer starts, so it is not counted. The reported sync time measures `fdatasync(fd)`.

### `eread`

The reported read time measures the block read loop.

## Practical Notes

- `O_DIRECT` imposes alignment requirements on buffer address, I/O size, and often file offset
- not all filesystems behave the same with `O_DIRECT`
- `fdatasync()` cost may be near zero on some storage stacks and large on others
- single-stream throughput is bounded by synchronous queue-depth-1 I/O; scale with more processes
- for storage benchmarking, filesystem allocation policy can matter as much as raw device bandwidth

## Example Workflows

### Write 24 files in parallel

```bash
./ewrite.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

### Read back the same set

```bash
./eread.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

## Profiling (optional)

`profile.sh` runs the tools under `strace` and `perf` and bundles everything into a tarball you
can share for review.

```bash
./profile.sh <target-dir>
```

It runs a small block-size coverage matrix (captured with full `strace` plus `perf`) and, by
default, a ~200 GiB single-process bandwidth run (`perf stat` + `perf record`, caches dropped
between write and read). Tune the bandwidth size with `PROFILE_GB` and `PROFILE_BLOCK`, or skip
either phase with `--skip-small` / `--skip-big`. `strace` and `perf` must be installed for the
full set of captures.

## Scaling Sweep (optional)

`sweep.sh` runs `ewrite.sh` / `eread.sh` across a list of stream counts and prints a
throughput-vs-concurrency table. It drops caches between the write and read phases so reads are
not served from cache or slowed by write-back destaging.

```bash
./sweep.sh [--no-drop] [--clean] <directory> [block_count [block_size]]
```

- `STREAMS` sets the counts to test (default `1 2 4 8 16 32 64`)
- `SETTLE=<seconds>` sleeps after dropping caches to let the array finish destaging
- `--no-drop` skips the cache drop; `--clean` removes the `dat*` files when done

Example, testing concurrency at 40 GiB per file:

```bash
STREAMS="1 2 4 8 16 32 64" ./sweep.sh /mnt/test 40960 1048576
```

Output:

```text
==== scaling sweep (GiB/s) ====
 streams         write          read
 -------  ------------  ------------
       1         7.450         7.175
      16        28.500        28.688
```

Dropping caches requires root (best-effort otherwise).

## Output Style

Each C binary prints a couple of informational lines and ends with a machine-parsable CSV timing line:

- `ewrite`: `write_time,fdatasync_time`
- `eread`: `read_time,bytes_read`

The shell wrappers rely on that final CSV line when computing summaries.

## Limitations

- Linux-specific
- tuned for direct-I/O benchmarking rather than portability
- no command-line flag parsing library, only positional arguments
- no built-in verification of file contents beyond reporting the last two bytes in the benchmark buffer

## License

Add your preferred license here.
