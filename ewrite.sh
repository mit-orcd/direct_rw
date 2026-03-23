#!/bin/bash
t_start=$(date +%s,%N)

started=0
succeeded=0
block_size=1048576
block_count=102400
path="$1"
pids=()
outfiles=()

sum_write=0
sum_sync=0
max_write=0
max_sync=0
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
  "./ewrite" "$path/dat$i" "$block_count" "$block_size" >"$outfile" 2>&1 &
  pids+=("$!")
  outfiles+=("$outfile")
  ((started++))
done

for idx in "${!pids[@]}"; do
  pid="${pids[$idx]}"
  outfile="${outfiles[$idx]}"

  if wait "$pid"; then
    ((succeeded++))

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