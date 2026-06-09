#!/bin/bash
#
# profile.sh - profile the single-process ewrite/eread tools under strace and perf.
#
# Usage:
#   ./profile.sh [--skip-small] [--skip-big] <target-dir> [out-base-dir]
#
#   <target-dir>   directory on the filesystem to profile (must support O_DIRECT).
#                  Data files are created here and removed when the run finishes.
#   [out-base-dir] where to drop the results tarball (default: cwd).
#
# Environment overrides:
#   PROFILE_GB     bandwidth-run size per file in GiB (default 200)
#   PROFILE_BLOCK  bandwidth-run block size in bytes  (default 1048576)
#   DIRECT_RW_BIN  directory containing ewrite/eread/Makefile (default: script dir)
#
# Two phases (either can be skipped):
#   1. Coverage matrix: a small block-size sweep, single process, captured with
#      full strace + strace summary + perf stat + perf record. Fast.
#   2. Bandwidth run: one ~PROFILE_GB single-process write+read, captured with
#      perf stat + perf record only (no strace, which would distort a long run),
#      with caches dropped before each read pass.

t_start=$(date +%s)

PROFILE_GB="${PROFILE_GB:-200}"
PROFILE_BLOCK="${PROFILE_BLOCK:-1048576}"

run_small=1
run_big=1
positional=()
for arg in "$@"; do
  case "$arg" in
    --skip-small) run_small=0 ;;
    --skip-big)   run_big=0 ;;
    *)            positional+=("$arg") ;;
  esac
done

target="${positional[0]}"
out_base="${positional[1]:-$PWD}"

if [ -z "$target" ]; then
  echo "...bust: usage: $0 [--skip-small] [--skip-big] <target-dir> [out-base-dir]"
  exit 1
fi
if ! [ -d "$target" ]; then
  echo "...bust: target dir [$target] does not exist"
  exit 1
fi
if ! [ -w "$target" ]; then
  echo "...bust: target dir [$target] is not writable"
  exit 1
fi

script_dir=$(cd "$(dirname "$0")" && pwd)
bin_dir="${DIRECT_RW_BIN:-$script_dir}"
cd "$bin_dir" || exit 1

# -------- build (only if sources are present here) --------

if [ -f Makefile ]; then
  if ! make >/dev/null 2>build.log; then
    echo "...bust: build failed, see $bin_dir/build.log"
    cat build.log
    exit 1
  fi
  rm -f build.log
fi

if [ ! -x ./ewrite ] || [ ! -x ./eread ]; then
  echo "...bust: ewrite/eread not found in $bin_dir"
  echo "...info: run from the repo dir, or set DIRECT_RW_BIN=/path/to/repo"
  exit 1
fi

preflight=$(./ewrite 2>&1)
case "$preflight" in
  *"error while loading shared libraries"*|*"GLIBC_"*"not found"*)
    echo "...warn: ewrite cannot run in this environment:"
    echo "...warn:   $preflight"
    echo "...warn: load your normal runtime env before profiling; continuing anyway."
    ;;
esac

# -------- tool detection --------

have_strace=0
have_perf=0
command -v strace >/dev/null 2>&1 && have_strace=1
command -v perf   >/dev/null 2>&1 && have_perf=1
[ "$have_strace" -eq 0 ] && echo "...warn: strace not found, skipping strace captures"
[ "$have_perf" -eq 0 ] && echo "...warn: perf not found, skipping perf captures"

# -------- output layout --------

host=$(hostname -s 2>/dev/null || echo host)
stamp=$(date +%Y%m%d_%H%M%S)
run_name="profile_${host}_${stamp}"
outdir="$out_base/$run_name"
mkdir -p "$outdir/scenarios" || exit 1

data_file="$target/direct_rw_profile.dat"
trap 'rm -f "$data_file"' EXIT

# -------- system / environment info --------

{
  echo "==== run ===="
  echo "date:        $(date)"
  echo "host:        $(hostname 2>/dev/null)"
  echo "target dir:  $target"
  echo "bin dir:     $bin_dir"
  echo "profile_gb:  $PROFILE_GB"
  echo "block:       $PROFILE_BLOCK"
  echo
  echo "==== uname ===="; uname -a
  echo
  echo "==== toolchain ===="
  gcc --version 2>/dev/null | head -n 1
  echo "strace: $(command -v strace || echo missing)"
  echo "perf:   $(command -v perf || echo missing) $(perf --version 2>/dev/null)"
  echo "perf_event_paranoid: $(cat /proc/sys/kernel/perf_event_paranoid 2>/dev/null || echo unknown)"
  echo
  echo "==== cpu ===="; lscpu 2>/dev/null || grep -m1 'model name' /proc/cpuinfo
  echo
  echo "==== target filesystem ===="
  df -hT "$target" 2>/dev/null
  findmnt -T "$target" 2>/dev/null
} >"$outdir/env.txt" 2>&1

summary="$outdir/summary.txt"
{
  echo "direct_rw profile run: $run_name"
  echo "target: $target"
  echo
} >"$summary"

# -------- helpers --------

drop_caches() {
  sync
  [ -w /proc/sys/vm/drop_caches ] && echo 3 >/proc/sys/vm/drop_caches 2>/dev/null
  return 0
}

# perf_record <datafile> <report> -- <cmd...>
perf_record() {
  local data="$1"; shift
  local report="$1"; shift
  shift
  if [ "$have_perf" -eq 0 ]; then
    echo "perf not available" >"$report"
    return 0
  fi
  if perf record -g -o "$data" "$@" >/dev/null 2>"$report.err"; then
    perf report -i "$data" --stdio >"$report" 2>>"$report.err"
  else
    echo "perf record failed (see $(basename "$report.err"))" >"$report"
  fi
  [ -s "$report.err" ] || rm -f "$report.err"
}

append_summary() {  # <name> <bs> <bc> <sdir>
  local name="$1" bs="$2" bc="$3" sdir="$4"
  local w r
  w=$(tail -n 1 "$sdir/write.stdout.txt" 2>/dev/null)
  r=$(tail -n 1 "$sdir/read.stdout.txt" 2>/dev/null)
  {
    echo "[$name] bs=$bs bc=$bc vol=$((bs * bc)) bytes"
    echo "  write (write_time,sync_time): $w"
    echo "  read  (read_time,bytes):      $r"
    echo
  } >>"$summary"
}

# -------- coverage phase (small, strace + perf) --------

do_coverage() {  # <name> <bs> <bc>
  local name="$1" bs="$2" bc="$3"
  local sdir="$outdir/scenarios/$name"
  mkdir -p "$sdir"
  printf 'scenario: %s\nblock_size: %s\nblock_count: %s\nvolume: %s bytes\n' \
    "$name" "$bs" "$bc" "$((bs * bc))" >"$sdir/config.txt"

  echo "==> coverage $name (bs=$bs bc=$bc)"

  # WRITE
  ./ewrite "$data_file" "$bc" "$bs" >"$sdir/write.stdout.txt" 2>&1
  if [ "$have_strace" -eq 1 ]; then
    strace -f -tt -T -yy -s 256 -o "$sdir/write.strace.txt" ./ewrite "$data_file" "$bc" "$bs" >/dev/null 2>>"$sdir/write.strace.txt"
    strace -f -c -o "$sdir/write.strace-summary.txt" ./ewrite "$data_file" "$bc" "$bs" >/dev/null 2>>"$sdir/write.strace-summary.txt"
  fi
  if [ "$have_perf" -eq 1 ]; then
    perf stat -d -o "$sdir/write.perf-stat.txt" ./ewrite "$data_file" "$bc" "$bs" >/dev/null 2>>"$sdir/write.perf-stat.txt"
    perf_record "$sdir/write.perf.data" "$sdir/write.perf-report.txt" -- ./ewrite "$data_file" "$bc" "$bs"
  fi

  # READ
  ./eread "$data_file" "$bc" "$bs" >"$sdir/read.stdout.txt" 2>&1
  if [ "$have_strace" -eq 1 ]; then
    strace -f -tt -T -yy -s 256 -o "$sdir/read.strace.txt" ./eread "$data_file" "$bc" "$bs" >/dev/null 2>>"$sdir/read.strace.txt"
    strace -f -c -o "$sdir/read.strace-summary.txt" ./eread "$data_file" "$bc" "$bs" >/dev/null 2>>"$sdir/read.strace-summary.txt"
  fi
  if [ "$have_perf" -eq 1 ]; then
    perf stat -d -o "$sdir/read.perf-stat.txt" ./eread "$data_file" "$bc" "$bs" >/dev/null 2>>"$sdir/read.perf-stat.txt"
    perf_record "$sdir/read.perf.data" "$sdir/read.perf-report.txt" -- ./eread "$data_file" "$bc" "$bs"
  fi

  append_summary "$name" "$bs" "$bc" "$sdir"
}

# -------- bandwidth phase (large, perf only, no strace) --------

do_bandwidth() {  # <name> <bs> <bc>
  local name="$1" bs="$2" bc="$3"
  local sdir="$outdir/scenarios/$name"
  mkdir -p "$sdir"
  printf 'scenario: %s\nblock_size: %s\nblock_count: %s\nvolume: %s bytes\n' \
    "$name" "$bs" "$bc" "$((bs * bc))" >"$sdir/config.txt"

  echo "==> bandwidth $name (bs=$bs bc=$bc, ~$((bs * bc / 1073741824)) GiB) - reads may take several minutes"

  # WRITE (preallocated extents; write_time is the loop only)
  drop_caches
  if [ "$have_perf" -eq 1 ]; then
    perf stat -d -o "$sdir/write.perf-stat.txt" ./ewrite "$data_file" "$bc" "$bs" >"$sdir/write.stdout.txt" 2>>"$sdir/write.perf-stat.txt"
    perf_record "$sdir/write.perf.data" "$sdir/write.perf-report.txt" -- ./ewrite "$data_file" "$bc" "$bs"
  else
    ./ewrite "$data_file" "$bc" "$bs" >"$sdir/write.stdout.txt" 2>&1
  fi

  # READ (drop caches before each pass)
  drop_caches
  if [ "$have_perf" -eq 1 ]; then
    perf stat -d -o "$sdir/read.perf-stat.txt" ./eread "$data_file" "$bc" "$bs" >"$sdir/read.stdout.txt" 2>>"$sdir/read.perf-stat.txt"
    drop_caches
    perf_record "$sdir/read.perf.data" "$sdir/read.perf-report.txt" -- ./eread "$data_file" "$bc" "$bs"
  else
    ./eread "$data_file" "$bc" "$bs" >"$sdir/read.stdout.txt" 2>&1
  fi

  append_summary "$name" "$bs" "$bc" "$sdir"
}

# -------- run coverage --------

if [ "$run_small" -eq 1 ]; then
  do_coverage cov_4k   4096    256
  do_coverage cov_64k  65536   128
  do_coverage cov_1m   1048576 16
  do_coverage cov_4m   4194304 8
fi

# -------- run bandwidth --------

if [ "$run_big" -eq 1 ]; then
  bw_bytes=$((PROFILE_GB * 1073741824))
  bw_bc=$((bw_bytes / PROFILE_BLOCK))

  need_kib=$((PROFILE_GB * 1048576))
  avail_kib=$(df -Pk "$target" 2>/dev/null | awk 'NR==2{print $4}')
  if [ -n "$avail_kib" ] && [ "$avail_kib" -lt "$need_kib" ]; then
    echo "...warn: target has ${avail_kib} KiB free, need ~${need_kib} KiB for ${PROFILE_GB} GiB; skipping bandwidth run"
  else
    do_bandwidth "bw_${PROFILE_BLOCK}" "$PROFILE_BLOCK" "$bw_bc"
  fi
fi

# -------- bundle --------

tarball="$out_base/${run_name}.tar.gz"
if tar -czf "$tarball" -C "$out_base" "$run_name"; then
  t_end=$(date +%s)
  echo
  echo "...info: profile complete in $((t_end - t_start))s"
  echo "...info: results dir: $outdir"
  echo "...info: tarball:     $tarball"
  echo "...info: upload $tarball for review"
else
  echo "...bust: failed to create tarball"
  echo "...info: raw results are in $outdir"
  exit 1
fi
