#!/bin/bash
#
# sweep.sh - scaling sweep for ewrite.sh / eread.sh.
#
# For each stream count, writes N files in parallel, drops caches (so reads do
# not get served from cache or fight write-back), reads them back, and records
# the aggregate GiB/s reported by each driver. Prints a streams-vs-throughput
# table at the end.
#
# Usage:
#   ./sweep.sh [--no-drop] [--clean] <directory> [block_count [block_size]]
#
#   <directory>    target dir (must support O_DIRECT)
#   block_count    blocks per file  (default: ewrite.sh default, 102400 = 100 GiB at 1 MiB)
#   block_size     bytes per block  (default: ewrite.sh default, 1048576)
#
# Options:
#   --no-drop      do not sync/drop caches between write and read
#   --clean        remove the data files (dat*) from the target dir at the end
#
# Environment:
#   STREAMS        space-separated stream counts (default "1 2 4 8 16 32 64")
#   SETTLE         seconds to sleep after dropping caches (default 0)

STREAMS="${STREAMS:-1 2 4 8 16 32 64}"
SETTLE="${SETTLE:-0}"

drop=1
clean=0
positional=()
for arg in "$@"; do
  case "$arg" in
    --no-drop) drop=0 ;;
    --clean)   clean=1 ;;
    *)         positional+=("$arg") ;;
  esac
done

target="${positional[0]}"
block_count="${positional[1]}"
block_size="${positional[2]}"

if [ -z "$target" ]; then
  echo "...bust: usage: $0 [--no-drop] [--clean] <directory> [block_count [block_size]]"
  exit 1
fi
if ! [ -d "$target" ]; then
  echo "...bust: target dir [$target] does not exist"
  exit 1
fi

script_dir=$(cd "$(dirname "$0")" && pwd)
cd "$script_dir" || exit 1

if [ ! -x ./ewrite.sh ] || [ ! -x ./eread.sh ] || [ ! -x ./ewrite ] || [ ! -x ./eread ]; then
  echo "...bust: ewrite.sh/eread.sh/ewrite/eread must be present and executable in $script_dir"
  exit 1
fi

# Extra positional args (block_count/block_size) forwarded to the drivers.
extra=()
[ -n "$block_count" ] && extra+=("$block_count")
[ -n "$block_size" ] && extra+=("$block_size")

drop_caches() {
  [ "$drop" -eq 1 ] || return 0
  sync
  [ -w /proc/sys/vm/drop_caches ] && echo 3 >/proc/sys/vm/drop_caches 2>/dev/null
  [ "$SETTLE" -gt 0 ] && sleep "$SETTLE"
  return 0
}

# rate <summary-line> -> the GiB/s value (token before "GiB/s")
rate() {
  echo "$1" | awk '{for (i = 1; i <= NF; i++) if ($i == "GiB/s") print $(i - 1)}'
}

results=()

for n in $STREAMS; do
  echo "==> streams=$n: writing $n file(s)..."
  w_out=$(./ewrite.sh "$target" 1 "$n" "${extra[@]}")
  w_sum=$(echo "$w_out" | grep -F "GiB written" | tail -n 1)
  w_rate=$(rate "$w_sum")
  echo "    $w_sum"

  drop_caches

  echo "==> streams=$n: reading $n file(s)..."
  r_out=$(./eread.sh "$target" 1 "$n" "${extra[@]}")
  r_sum=$(echo "$r_out" | grep -F "GiB read" | tail -n 1)
  r_rate=$(rate "$r_sum")
  echo "    $r_sum"

  results+=("$n|${w_rate:-NA}|${r_rate:-NA}")
done

if [ "$clean" -eq 1 ]; then
  rm -f "$target"/dat* 2>/dev/null
  echo "...info: removed data files from $target"
fi

echo
echo "==== scaling sweep (GiB/s) ===="
printf '%8s  %12s  %12s\n' "streams" "write" "read"
printf '%8s  %12s  %12s\n' "-------" "------------" "------------"
for row in "${results[@]}"; do
  IFS='|' read -r n w r <<<"$row"
  printf '%8s  %12s  %12s\n' "$n" "$w" "$r"
done
