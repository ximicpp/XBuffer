#!/usr/bin/env bash
# Builds seg_vector_ir.cpp and prints instruction counts per operation of
# XSegVector against XVector (callgrind, collected region only).
#   bench/varlen/run_seg_vector_ir.sh [compiler] [flags...]
# Default: g++ -O2. Cloud counts only; wall clock is measured on Apple M4.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
cxx=${1:-g++}
shift || true
flags=("$@")
[[ ${#flags[@]} -eq 0 ]] && flags=(-O2)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"$cxx" -std=c++20 "${flags[@]}" -DNDEBUG -I"$root" "$here/seg_vector_ir.cpp" -o "$out/seg_vector_ir" -lpthread

ir() {  # case n -> Ir of the collected region
    valgrind --tool=callgrind --collect-atstart=no --callgrind-out-file=/dev/null "$out/seg_vector_ir" "$1" "$2" 2>&1 |
        awk '/Collected/ {print $4}'
}
row() {  # op n
    local v s
    v=$(ir "$1.vec" "$2")
    s=$(ir "$1.seg" "$2")
    awk -v op="$1" -v n="$2" -v v="$v" -v s="$s" 'BEGIN {
        printf "| %s | %d | %.2f | %.2f | %+.2f | %.4f |\n", op, n, v / n, s / n, (s - v) / n, s / v }'
}
echo "compiler: $("$cxx" --version | head -1), flags: ${flags[*]}"
echo
echo "| Operation | n | XVector Ir/op | XSegVector Ir/op | Difference | Ratio |"
echo "| --- | --- | --- | --- | --- | --- |"
for n in 16 200 2048 16384 131072; do row push "$n"; done
for n in 200 2048 16384 131072; do row push_nb "$n"; done
for n in 16 200 2048 16384 131072; do row push_direct "$n"; done
for n in 16 200 2048 131072; do row push_rec12 "$n"; done
for op in get set index chunk iter; do
    for n in 1024 65536; do row "$op" "$n"; done
done
echo
p=$(ir index_model.pow2 65536)
d=$(ir index_model.div 65536)
awk -v p="$p" -v d="$d" 'BEGIN { printf "index model, 65536 reads: E = 1024 (shift) %.2f Ir/read, E = 341 (division) %.2f Ir/read\n", p / 65536, d / 65536 }'
echo
for n in 1024 4096 65536 1048576; do
    "$out/seg_vector_ir" copied.vec "$n"
    "$out/seg_vector_ir" copied.seg "$n"
done
