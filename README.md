# direct_rw

Small, purpose-built direct I/O benchmarks for measuring large-file read and write throughput with `O_DIRECT`, NUMA-aware buffer placement, and multi-file shell orchestration.

This repository contains two C programs:

- `ewrite`: writes a file using direct I/O and reports write time plus `fdatasync()` time
- `eread`: reads a file using direct I/O and reports read time plus cache-drop hint time

It also contains two shell drivers:

- `ewrite.sh`: launches many `ewrite` jobs in parallel and aggregates throughput
- `eread.sh`: launches many `eread` jobs in parallel and aggregates throughput

The code is intentionally simple and low-level. It is designed for storage benchmarking, not for general-purpose file copying.

## Features

- Direct I/O via `O_DIRECT`
- NUMA-aware aligned buffer allocation using `libnuma`
- Page-aligned buffers suitable for direct I/O
- Configurable block size and block count
- Per-job timing output in CSV form
- Per-I/O latency statistics including `avg`, `min`, `max`, `p50`, `p95`, and `p99`
- Multi-file parallel orchestration through shell scripts
- Optional threaded write mode in `ewrite` via `DIRECT_RW_WRITERS`
- File preallocation in `ewrite` before data writes begin

## Repository Layout

- `ewrite.c`: direct-write benchmark
- `eread.c`: direct-read benchmark
- `bench_common.h`: shared constants and common structs
- `bench_args.c`, `bench_args.h`: shared argument parsing
- `bench_time.c`, `bench_time.h`: shared monotonic timing helper
- `bench_numa.c`, `bench_numa.h`: NUMA selection and aligned buffer allocation
- `ewrite.sh`: parallel multi-file write launcher
- `eread.sh`: parallel multi-file read launcher
- `Makefile`: build rules

## Build Requirements

You need:

- `gcc`
- `make`
- POSIX threads support
- `libnuma` runtime and development headers
- a Linux filesystem and kernel that support `O_DIRECT`
- `bash` and `bc` for the shell wrappers

On RHEL-compatible systems, the NUMA headers usually come from:

```bash
sudo dnf install numactl-devel
```

or on older systems:

```bash
sudo yum install numactl-devel
```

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
- the write path uses `posix_fadvise(..., DONTNEED)`, `SEQUENTIAL`, and `NOREUSE`
- the program prints the last two bytes and characters from the buffer
- the program also prints per-I/O write latency statistics in milliseconds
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
- the read path uses `posix_fadvise(..., DONTNEED)`, `RANDOM`, and `NOREUSE`
- reading stops on EOF or short read
- the program also prints per-I/O read latency statistics in milliseconds
- the final output line is:

```text
<read_time_seconds>,<cache_drop_hint_time_seconds>,<bytes_read>
```

Example:

```bash
./eread /mnt/test/dat001 8192 1048576
```

## Shell Drivers

The shell wrappers launch one benchmark process per file and then summarize the timing results across all successful jobs.

When called with `--verbose`, the wrappers report each successful benchmark process's CPU-pinning status and relay each benchmark's per-I/O latency line before the final aggregate summary. `eread.sh` computes total volume from the actual bytes each job reports, so EOF and short reads are reflected in the summary.

### `ewrite.sh`

```bash
./ewrite.sh [--verbose] <directory> [first_index [last_index [block_count [block_size]]]]
```

Defaults:

- `first_index = 1`
- `last_index = 10`
- `block_count = 102400`
- `block_size = 1048576`

It creates files like:

- `dat01`
- `dat02`
- `dat03`

depending on the width implied by `last_index`.

Example:

```bash
./ewrite.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

The script reports:

- one per-file CPU-pinning-status line for each successful job when called with `--verbose`
- one per-file write-latency line for each successful job when called with `--verbose`
- one aggregate write-latency summary across all successful jobs, including standard deviation
- total elapsed wall-clock time
- jobs started and succeeded
- total GiB written
- average write time per job
- average `fdatasync()` time per job
- max write time per job
- max `fdatasync()` time per job
- aggregate throughput estimates

### `eread.sh`

```bash
./eread.sh [--verbose] <directory> [first_index [last_index [block_count [block_size]]]]
```

Defaults are the same as `ewrite.sh`.

Example:

```bash
./eread.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

The script reports:

- one per-file CPU-pinning-status line for each successful job when called with `--verbose`
- one per-file read-latency line for each successful job when called with `--verbose`
- one aggregate read-latency summary across all successful jobs, including standard deviation
- total elapsed wall-clock time
- jobs started and succeeded
- total GiB read
- average read time per job
- average cache-drop hint time per job
- max read time per job
- max cache-drop hint time per job
- aggregate throughput estimates

## Optional Parallel Writers

`ewrite` supports an environment variable:

```bash
DIRECT_RW_WRITERS=<N>
```

Behavior:

- if `DIRECT_RW_WRITERS` is not set, `ewrite` behaves as a single-threaded writer
- if `DIRECT_RW_WRITERS=4`, `ewrite` uses 4 threads to write disjoint contiguous regions of the same file in parallel
- if the value is invalid or less than 1, `ewrite` exits with an error

Example:

```bash
DIRECT_RW_WRITERS=4 ./ewrite /mnt/test/dat001 8192 1048576
```

Important details:

- the threaded path uses `pwrite()` with explicit offsets
- the file is split into contiguous block ranges, not interleaved round-robin blocks
- the file is preallocated before data writes begin
- the default single-threaded path also preallocates the file before data writes begin

## NUMA Behavior

NUMA behavior is disabled by default.

To enable it for either binary or either shell wrapper, set:

```bash
DIRECT_RW_NUMA=1
```

When enabled, the binaries try to keep execution and buffer placement close together on NUMA systems:

- the process first tries to pin itself to the CPU it is currently running on
- if NUMA is not available, allocation falls back to standard aligned memory
- if NUMA is available, the code prefers the NUMA node local to that CPU when enough free space exists
- otherwise it searches for another node with sufficient free space
- if NUMA allocation fails, it falls back to `posix_memalign()`

When disabled, the binaries skip CPU pinning and use standard aligned allocation.

The buffer is always aligned to `4096` bytes.

## Timing Semantics

### `ewrite`

The reported write time measures the main write phase, and currently includes file preallocation time because preallocation happens after the write timer starts.

The reported sync time measures:

- `fdatasync(fd)`

The final `POSIX_FADV_DONTNEED` call happens after the sync timer ends.

### `eread`

The reported read time measures the block read loop.

The reported cache-drop time measures only:

- `posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED)`

## Practical Notes

- `O_DIRECT` imposes alignment requirements on buffer address, I/O size, and often file offset
- not all filesystems behave the same with `O_DIRECT`
- `fdatasync()` cost may be near zero on some storage stacks and large on others
- using both many shell-level jobs and many per-process writer threads can create a very large concurrency fan-out
- for storage benchmarking, filesystem allocation policy can matter as much as raw device bandwidth

## Example Workflows

### Write 24 files in parallel

```bash
./ewrite.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

### Write 24 files in parallel, with 8 threads inside each `ewrite`

```bash
DIRECT_RW_WRITERS=8 ./ewrite.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

### Read back the same set

```bash
./eread.sh /mnt/fstor007/erbmi1/001 1 24 8192 1048576
```

## Output Style

Each C binary prints a few informational lines and ends with a machine-parsable CSV timing line:

- `ewrite`: `write_time,fdatasync_time`
- `eread`: `read_time,cache_drop_time,bytes_read`

The shell wrappers rely on that final CSV line when computing summaries.

When launched through the shell wrappers, each benchmark process also writes raw per-I/O latency samples to a temporary sidecar file so the wrapper can compute true aggregate latency percentiles across all successful jobs.

## Latency Statistics

Both binaries print per-I/O latency statistics before the final CSV timing line.

Reported fields:

- `avg`: arithmetic mean latency
- `stddev`: standard deviation across all per-I/O latency samples
- `min`: fastest I/O
- `max`: slowest I/O
- `p50`: median latency
- `p95`: 95th percentile latency
- `p99`: 99th percentile latency

The latency values are reported in milliseconds.

For `ewrite`, each sample corresponds to one block-sized `write()` or `pwrite()`.
For `eread`, each sample corresponds to one successful block-sized or final short `read()`.

## Limitations

- Linux-specific
- requires `libnuma`
- tuned for direct-I/O benchmarking rather than portability
- no command-line flag parsing library, only positional arguments
- no built-in verification of file contents beyond reporting the last two bytes in the benchmark buffer

## License

Add your preferred license here.
