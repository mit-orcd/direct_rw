#!/bin/bash
t_start=$(date +%s,%N)

started=0
succeeded=0
block_size=1048576
block_count=102400
verbose=0
pids=()
outfiles=()
latfiles=()
success_latfiles=()

sum_read=0
sum_cache_drop=0
total_bytes_read=0
max_read=0
max_cache_drop=0
max_total_job=0

args=()
for arg in "$@"; do
  case "$arg" in
    --verbose)
      verbose=1
      ;;
    *)
      args+=("$arg")
      ;;
  esac
done

path="${args[0]}"

if ! [ -d "$path" ]; then
  echo "...bust: path [$path] doesn't exist"
  exit 1
fi

if [ -n "${args[1]}" ]; then
  fstart="${args[1]}"
else
  fstart="1"
fi

if [ -n "${args[2]}" ]; then
  fend="${args[2]}"
else
  fend="10"
fi

pad=${#fend}

if [ -n "${args[3]}" ]; then
  block_count="${args[3]}"
fi

if [ -n "${args[4]}" ]; then
  block_size="${args[4]}"
fi

tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT

for s in $(seq "$fstart" "$fend"); do
  i=$(printf "%0${pad}d" "$s")
  outfile="$tmpdir/dat$i.out"
  latfile="$tmpdir/dat$i.lat"
  DIRECT_RW_LATENCY_FILE="$latfile" "./eread" "$path/dat$i" "$block_count" "$block_size" >"$outfile" 2>&1 &
  pids+=("$!")
  outfiles+=("$outfile")
  latfiles+=("$latfile")
  ((started++))
done

for idx in "${!pids[@]}"; do
  pid="${pids[$idx]}"
  outfile="${outfiles[$idx]}"
  latfile="${latfiles[$idx]}"
  job_name=$(basename "$outfile" .out)

  if wait "$pid"; then
    ((succeeded++))
    success_latfiles+=("$latfile")

    if [ "$verbose" -eq 1 ]; then
      pin_line=$(grep -F "...info: pinned process to CPU" "$outfile" | tail -n 1)
      if [ -n "$pin_line" ]; then
        pinned_cpu=$(echo "$pin_line" | awk '{print $NF}')
        echo "...info: $job_name pinned to CPU $pinned_cpu"
      elif grep -Fq "...info: NUMA disabled, using default aligned allocation" "$outfile"; then
        echo "...info: $job_name not pinned (NUMA disabled)"
      else
        echo "...warn: $job_name did not report CPU pinning status"
      fi

      latency_line=$(grep -F "...info: read latency ms" "$outfile" | tail -n 1)
      if [ -n "$latency_line" ]; then
        echo "...info: $job_name $latency_line"
      fi
    fi

    # Expect the final line to be: read_time,cache_drop_time,bytes_read
    csv_line=$(tail -n 1 "$outfile")
    read_time=$(echo "$csv_line" | cut -d',' -f1)
    cache_drop_time=$(echo "$csv_line" | cut -d',' -f2)
    bytes_read=$(echo "$csv_line" | cut -d',' -f3)

    if [ -n "$read_time" ] && [ -n "$cache_drop_time" ] && [ -n "$bytes_read" ]; then
      sum_read=$(bc <<< "scale=9; $sum_read + $read_time")
      sum_cache_drop=$(bc <<< "scale=9; $sum_cache_drop + $cache_drop_time")
      total_bytes_read=$(bc <<< "$total_bytes_read + $bytes_read")

      if [ "$(bc <<< "$read_time > $max_read")" -eq 1 ]; then
        max_read="$read_time"
      fi

      if [ "$(bc <<< "$cache_drop_time > $max_cache_drop")" -eq 1 ]; then
        max_cache_drop="$cache_drop_time"
      fi

      job_total=$(bc <<< "scale=9; $read_time + $cache_drop_time")
      if [ "$(bc <<< "$job_total > $max_total_job")" -eq 1 ]; then
        max_total_job="$job_total"
      fi
    else
      echo "...warn: could not parse timing output from $outfile"
      cat "$outfile"
    fi
  else
    echo "...warn: eread failed, output follows:"
    cat "$outfile"
  fi
done

if [ "${#success_latfiles[@]}" -gt 0 ]; then
  latency_summary=$(sort -n "${success_latfiles[@]}" 2>/dev/null | awk '
    {
      values[++count] = $1
      sum += $1
      sumsq += ($1 * $1)
      if (count == 1 || $1 < min) min = $1
      if (count == 1 || $1 > max) max = $1
    }
    END {
      if (count == 0)
        exit 1

      p50_idx = int((count - 1) * 50 / 100) + 1
      p95_idx = int((count - 1) * 95 / 100) + 1
      p99_idx = int((count - 1) * 99 / 100) + 1

      mean = sum / count
      variance = (sumsq / count) - (mean * mean)
      if (variance < 0)
        variance = 0
      stddev = sqrt(variance)

      printf "samples=%d avg=%.6f stddev=%.6f min=%.6f p50=%.6f p95=%.6f p99=%.6f max=%.6f\n", count, mean, stddev, min, values[p50_idx], values[p95_idx], values[p99_idx], max
    }
  ')
  if [ -n "$latency_summary" ]; then
    echo "...info: aggregate read latency ms $latency_summary"
  fi
fi

t_end=$(date +%s,%N)
_s1=$(echo "$t_start" | cut -d',' -f1)
_s2=$(echo "$t_start" | cut -d',' -f2)
_e1=$(echo "$t_end" | cut -d',' -f1)
_e2=$(echo "$t_end" | cut -d',' -f2)
time_cost=$(bc <<< "scale=9; $_e1 - $_s1 + ($_e2 - $_s2)/1000000000")

vol_total=$(bc <<< "scale=9; $total_bytes_read / (1024*1024*1024)")

if [ "$succeeded" -gt 0 ]; then
  avg_read=$(bc <<< "scale=9; $sum_read / $succeeded")
  avg_cache_drop=$(bc <<< "scale=9; $sum_cache_drop / $succeeded")
else
  avg_read="0"
  avg_cache_drop="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$time_cost > 0")" -eq 1 ]; then
  rate_script=$(bc <<< "scale=9; $vol_total / $time_cost")
else
  rate_script="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$max_read > 0")" -eq 1 ]; then
  rate_read_phase=$(bc <<< "scale=9; $vol_total / $max_read")
else
  rate_read_phase="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$max_total_job > 0")" -eq 1 ]; then
  rate_read_plus_cache_drop=$(bc <<< "scale=9; $vol_total / $max_total_job")
else
  rate_read_plus_cache_drop="0"
fi

echo "...info: $time_cost s script elapsed, $started jobs started, $succeeded jobs succeeded, $vol_total GiB read"
echo "...info: avg read time/job: $avg_read s, avg cache-drop time/job: $avg_cache_drop s"
echo "...info: max read time/job: $max_read s, max cache-drop time/job: $max_cache_drop s, max total time/job: $max_total_job s"
echo "...info: script throughput: $rate_script GiB/s"
echo "...info: read-phase throughput estimate: $rate_read_phase GiB/s"
echo "...info: read+cache-drop throughput estimate: $rate_read_plus_cache_drop GiB/s"
