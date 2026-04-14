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

sum_write=0
sum_sync=0
max_write=0
max_sync=0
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
  DIRECT_RW_LATENCY_FILE="$latfile" "./ewrite" "$path/dat$i" "$block_count" "$block_size" >"$outfile" 2>&1 &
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

      latency_line=$(grep -F "...info: write latency ms" "$outfile" | tail -n 1)
      if [ -n "$latency_line" ]; then
        echo "...info: $job_name $latency_line"
      fi
    fi

    # Expect the final line to be: write_time,fdatasync_time
    csv_line=$(tail -n 1 "$outfile")
    write_time=$(echo "$csv_line" | cut -d',' -f1)
    sync_time=$(echo "$csv_line" | cut -d',' -f2)

    if [ -n "$write_time" ] && [ -n "$sync_time" ]; then
      sum_write=$(bc <<< "scale=9; $sum_write + $write_time")
      sum_sync=$(bc <<< "scale=9; $sum_sync + $sync_time")

      if [ "$(bc <<< "$write_time > $max_write")" -eq 1 ]; then
        max_write="$write_time"
      fi

      if [ "$(bc <<< "$sync_time > $max_sync")" -eq 1 ]; then
        max_sync="$sync_time"
      fi

      job_total=$(bc <<< "scale=9; $write_time + $sync_time")
      if [ "$(bc <<< "$job_total > $max_total_job")" -eq 1 ]; then
        max_total_job="$job_total"
      fi
    else
      echo "...warn: could not parse timing output from $outfile"
      cat "$outfile"
    fi
  else
    echo "...warn: ewrite failed, output follows:"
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
    echo "...info: aggregate write latency ms $latency_summary"
  fi
fi

t_end=$(date +%s,%N)
_s1=$(echo "$t_start" | cut -d',' -f1)
_s2=$(echo "$t_start" | cut -d',' -f2)
_e1=$(echo "$t_end" | cut -d',' -f1)
_e2=$(echo "$t_end" | cut -d',' -f2)
time_cost=$(bc <<< "scale=9; $_e1 - $_s1 + ($_e2 - $_s2)/1000000000")

vol_per_job=$(bc <<< "scale=9; $block_size * $block_count / (1024*1024*1024)")
vol_total=$(bc <<< "scale=9; $vol_per_job * $succeeded")

if [ "$succeeded" -gt 0 ]; then
  avg_write=$(bc <<< "scale=9; $sum_write / $succeeded")
  avg_sync=$(bc <<< "scale=9; $sum_sync / $succeeded")
else
  avg_write="0"
  avg_sync="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$time_cost > 0")" -eq 1 ]; then
  rate_script=$(bc <<< "scale=9; $vol_total / $time_cost")
else
  rate_script="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$max_write > 0")" -eq 1 ]; then
  rate_write_phase=$(bc <<< "scale=9; $vol_total / $max_write")
else
  rate_write_phase="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$max_total_job > 0")" -eq 1 ]; then
  rate_write_plus_sync=$(bc <<< "scale=9; $vol_total / $max_total_job")
else
  rate_write_plus_sync="0"
fi

echo "...info: $time_cost s script elapsed, $started jobs started, $succeeded jobs succeeded, $vol_total GiB written"
echo "...info: avg write time/job: $avg_write s, avg fdatasync time/job: $avg_sync s"
echo "...info: max write time/job: $max_write s, max fdatasync time/job: $max_sync s, max total time/job: $max_total_job s"
echo "...info: script throughput: $rate_script GiB/s"
echo "...info: write-phase throughput estimate: $rate_write_phase GiB/s"
echo "...info: write+fdatasync throughput estimate: $rate_write_plus_sync GiB/s"
