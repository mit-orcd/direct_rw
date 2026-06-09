#!/bin/bash
t_start=$(date +%s,%N)

started=0
succeeded=0
block_size=1048576
block_count=102400
verbose=0
pids=()
outfiles=()

sum_read=0
total_bytes_read=0
max_read=0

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
  "./eread" "$path/dat$i" "$block_count" "$block_size" >"$outfile" 2>&1 &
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

    # Expect the final line to be: read_time,bytes_read
    csv_line=$(tail -n 1 "$outfile")
    read_time=$(echo "$csv_line" | cut -d',' -f1)
    bytes_read=$(echo "$csv_line" | cut -d',' -f2)

    if [ -n "$read_time" ] && [ -n "$bytes_read" ]; then
      if [ "$verbose" -eq 1 ]; then
        echo "...info: $job_name read=$read_time s bytes=$bytes_read"
      fi

      sum_read=$(bc <<< "scale=9; $sum_read + $read_time")
      total_bytes_read=$(bc <<< "$total_bytes_read + $bytes_read")

      if [ "$(bc <<< "$read_time > $max_read")" -eq 1 ]; then
        max_read="$read_time"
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

vol_total=$(bc <<< "scale=9; $total_bytes_read / (1024*1024*1024)")

if [ "$succeeded" -gt 0 ]; then
  avg_read=$(bc <<< "scale=9; $sum_read / $succeeded")
else
  avg_read="0"
fi

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$time_cost > 0")" -eq 1 ]; then
  rate_script=$(bc <<< "scale=9; $vol_total / $time_cost")
else
  rate_script="0"
fi

printf '...info: %d/%d jobs ok, %.3f GiB read in %.3f s, %.3f GiB/s\n' \
  "$succeeded" "$started" "$vol_total" "$time_cost" "$rate_script"

if [ "$verbose" -eq 1 ]; then
  printf '...info: read/job avg %.3f s max %.3f s\n' "$avg_read" "$max_read"
fi
