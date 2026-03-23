#!/bin/bash
t_start=$(date +%s,%N)

started=0
succeeded=0
block_size=1048576
block_count=102400
path="$1"
pids=()
outfiles=()

sum_read=0
sum_cache_drop=0
max_read=0
max_cache_drop=0
max_total_job=0

if ! [ -d "$path" ]; then
  echo "...bust: path [$path] doesn't exist"
  exit 1
fi

if [ -n "$2" ]; then
  fstart="$2"
else
  fstart="1"
fi

if [ -n "$3" ]; then
  fend="$3"
else
  fend="10"
fi

pad=${#fend}

if [ -n "$4" ]; then
  block_count="$4"
fi

if [ -n "$5" ]; then
  block_size="$5"
fi

tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT

for s in $(seq "$fstart" "$fend"); do
  i=$(printf "%0${pad}d" "$s")
  outfile="$tmpdir/dat$i.out"
  "./eread" "$path/dat$i" "$block_count" "$block_size" >"$outfile" 2>&1 &
  pids+=("$!")
  outfiles+=("$outfile")
  ((started++))
done

for idx in "${!pids[@]}"; do
  pid="${pids[$idx]}"
  outfile="${outfiles[$idx]}"

  if wait "$pid"; then
    ((succeeded++))

    # Expect the final line to be: read_time,cache_drop_time
    csv_line=$(tail -n 1 "$outfile")
    read_time=$(echo "$csv_line" | cut -d',' -f1)
    cache_drop_time=$(echo "$csv_line" | cut -d',' -f2)

    if [ -n "$read_time" ] && [ -n "$cache_drop_time" ]; then
      sum_read=$(bc <<< "scale=9; $sum_read + $read_time")
      sum_cache_drop=$(bc <<< "scale=9; $sum_cache_drop + $cache_drop_time")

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

t_end=$(date +%s,%N)
_s1=$(echo "$t_start" | cut -d',' -f1)
_s2=$(echo "$t_start" | cut -d',' -f2)
_e1=$(echo "$t_end" | cut -d',' -f1)
_e2=$(echo "$t_end" | cut -d',' -f2)
time_cost=$(bc <<< "scale=9; $_e1 - $_s1 + ($_e2 - $_s2)/1000000000")

vol_per_job=$(bc <<< "scale=9; $block_size * $block_count / (1024*1024*1024)")
vol_total=$(bc <<< "scale=9; $vol_per_job * $succeeded")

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