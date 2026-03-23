#!/bin/bash
t_start=$(date +%s,%N)
started=0
succeeded=0
block_size=1048576
block_count=102400
path="$1"
pids=()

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

for s in $(seq "$fstart" "$fend"); do
  i=$(printf "%0${pad}d" "$s")
  if [ -f "$path/dat$i" ]; then
    "./eread" "$path/dat$i" "$block_count" "$block_size" &
    pids+=("$!")
    ((started++))
  else
    echo "...bust: file $path/dat$i doesn't exist"
  fi
done

for pid in "${pids[@]}"; do
  if wait "$pid"; then
    ((succeeded++))
  fi
done

t_end=$(date +%s,%N)
_s1=$(echo "$t_start" | cut -d',' -f1)
_s2=$(echo "$t_start" | cut -d',' -f2)
_e1=$(echo "$t_end" | cut -d',' -f1)
_e2=$(echo "$t_end" | cut -d',' -f2)
time_cost=$(bc <<< "scale=6; $_e1 - $_s1 + ($_e2 - $_s2)/1000000000")

vol=$(bc <<< "scale=6; $block_size * $block_count / (1024*1024*1024)")
vol_total=$(bc <<< "scale=6; $vol * $succeeded")

if [ "$succeeded" -gt 0 ] && [ "$(bc <<< "$time_cost > 0")" -eq 1 ]; then
  rate=$(bc <<< "scale=6; $vol_total / $time_cost")
else
  rate="0"
fi

echo "...info: $time_cost s elapsed, $started jobs started, $succeeded jobs succeeded, $vol_total GiB read, $rate GiB/s"