#!/usr/bin/env bash
# Ir of each (shape, size, op) row on x86-64 under callgrind; TSV to stdout.
set -uo pipefail
B=${1:?bench binary built with -DBE_BENCH_CALLGRIND=1}
OUT=${2:-cg-out}
mkdir -p "$OUT"
printf 'shape\tsize\tused\top\tn\tir_per_op\n'
for size in small medium large; do
  case $size in small) n=50 ;; medium) n=10 ;; large) n=3 ;; esac
  for shape in blob u32 rec48 strings map player view shard; do
    [[ $shape == player && $size != small ]] && continue
    for op in recv_admit recv_full save_dense to_host to_wire copy; do
      f=$OUT/cg.$shape.$size.$op
      used=$(valgrind --tool=callgrind --collect-atstart=no --callgrind-out-file="$f" "$B" $shape $size $op $n 2>/dev/null | tail -1)
      tot=$(sed -n 's/^totals: *\([0-9]*\).*/\1/p' "$f")
      [[ -z "$tot" ]] && tot=$(sed -n 's/^summary: *\([0-9]*\).*/\1/p' "$f")
      printf '%s\t%s\t%s\t%s\t%s\t%s\n' $shape $size "$used" $op $n "$(python3 -c "print(round(${tot:-0}/$n))")"
    done
  done
done
