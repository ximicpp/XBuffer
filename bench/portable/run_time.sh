#!/usr/bin/env bash
# Wall-clock ns per call of each (shape, size, op) row; TSV to stdout.
# Usage: run_time.sh BENCH_BINARY   (built with -DBE_BENCH_TIME=1)
set -uo pipefail
B=$1
printf 'shape\tsize\tused\top\tn\tns_per_op\n'
for size in small medium large; do
  case $size in small) n=2000 ;; medium) n=200 ;; large) n=20 ;; esac
  for shape in blob u32 rec48 strings map player view shard; do
    [ "$shape" = player ] && [ "$size" != small ] && continue
    for op in recv_admit recv_full save_dense to_host to_wire copy; do
      err=$("$B" $shape $size $op $n 2>&1 >/dev/null)
      used=$(printf '%s\n' "$err" | sed -n 's/^used \([0-9]*\) bytes/\1/p')
      ns=$(printf '%s\n' "$err" | sed -n 's/^ns //p')
      printf '%s\t%s\t%s\t%s\t%s\t%s\n' $shape $size "$used" $op $n "$ns"
    done
  done
done
