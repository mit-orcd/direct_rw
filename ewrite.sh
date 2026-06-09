#!/bin/bash
t_start=$(date +%s,%N)

started=0
succeeded=0
block_size=1048576
block_count=102400
verbose=0
pids=()
outfiles=()

sum_write=0
sum_sync=0
max_write=0
max_sync=0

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
  "./ewrite" "$path/dat$i" "$block_count" "$block_size" >"$outfile" 2>&1 &
  pids+=("$!")
  outfiles+=("$outfile")
  ((started++))
done

for idx in "${!pids[@]}"; do
  pid="${pids[$idx]}"
  outfile="${outfiles[$idx]}"
  job_name=$(basename "$outfile" .out)

  if wait "$pid"; then
    ((succeeded++))

    # Expect the final line to be: write_time,fdatasync_time
    csv_line=$(tail -n 1 "$outfile")
    write_time=$(echo "$csv_line" | cut -d',' -f1)
    sync_time=$(echo "$csv_line" | cut -d',' -f2)

    if [ -n "$write_time" ] && [ -n "$sync_time" ]; then
      if [ "$verbose" -eq 1 ]; then
        echo "...info: $job_name write=$write_time s fdatasync=$sync_time s"
      fi

      sum_write=$(bc <<< "scale=9; $sum_write + $write_time")
      sum_sync=$(bc <<< "scale=9; $sum_sync + $sync_time")

      if [ "$(bc <<< "$write_time > $max_write")" -eq 1 ]; then
        max_write="$write_time"
      fi

      if [ "$(bc <<< "$sync_time > $max_sync")" -eq 1 ]; then
        max_sync="$sync_time"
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

printf '...info: %d/%d jobs ok, %.3f GiB written in %.3f s, %.3f GiB/s\n' \
  "$succeeded" "$started" "$vol_total" "$time_cost" "$rate_script"

if [ "$verbose" -eq 1 ]; then
  printf '...info: write/job avg %.3f s max %.3f s, fdatasync/job avg %.6f s max %.6f s\n' \
    "$avg_write" "$max_write" "$avg_sync" "$max_sync"
fi
