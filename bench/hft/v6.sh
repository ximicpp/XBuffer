#!/bin/bash
# Trading plan V6: the state layer at the size of the US options market
# (v6_bench.cpp). Builds the program and runs its cases.
#
#   bench/hft/v6.sh [--out DIR] [--time] [--ir] [--clone] [--reps N] [--jobs N] [--cpu N]
#
# --time runs the timed cases, one process at a time, pinned to CPU (taskset,
# where there is one): the market (8 shards, and the whole market in one
# shard), replay (xo and the hand-written pool, REPS runs), snapshot to
# ready (xo and zpp_bits), touched_only deltas (also from a buffer with 512
# and 1,536 MiB more room, with a touches baseline, and with the sequence
# number touched once per period), resident memory.
# --clone the snapshot stalls of the whole market in one buffer (none, save,
# clone, clone_into a prefaulted standby, fork), also with 640 and 1,536 MiB
# more room (GB-scale buffers). --ir counts instructions with callgrind,
# JOBS processes at a time. No option: --time. All write JSON lines to DIR;
# tools/v6_summarize.py turns them into tables. Record only; not a gate.
#
# Dependencies (paths by environment variable):
#   P2996_ROOT        P2996 Clang + libc++            (/opt/p2996-toolchain)
#   ZPP_BITS_INCLUDE  dir with zpp_bits.h (v4.7.6)    (/home/user/deps/zpp_bits)
#   ZSTD_ROOT         zstd (include/, lib/) for the byte counts after zstd-3
#                     (not timed); the system's when unset
set -euo pipefail
cd "$(dirname "$0")/../.."
P2996_ROOT=${P2996_ROOT:-/opt/p2996-toolchain}
DEPS=${DEPS:-/home/user/deps}
ZPP_BITS_INCLUDE=${ZPP_BITS_INCLUDE:-$DEPS/zpp_bits}
OUT=build/hft_v6 TIME=0 IR=0 CLONE=0 REPS=3 JOBS=4 CPU=2
while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT=$2; shift 2 ;;
    --time) TIME=1; shift ;;
    --ir) IR=1; shift ;;
    --clone) CLONE=1; shift ;;
    --reps) REPS=$2; shift 2 ;;
    --jobs) JOBS=$2; shift 2 ;;
    --cpu) CPU=$2; shift 2 ;;
    *) sed -n '2,24p' "$0" >&2; exit 2 ;;
  esac
done
[ "$TIME$IR$CLONE" = 000 ] && TIME=1
mkdir -p "$OUT"

BOOST=$(grep -o 'external/boost/libs/[^|]*' cmake/XBufferDependencyLock.cmake | sort -u | sed 's/^/-isystem /')
SYSROOT=""
[ "$(uname)" = Darwin ] && SYSROOT="-isysroot $(xcrun --show-sdk-path)"
ZI="" ZL=""
[ -n "${ZSTD_ROOT:-}" ] && ZI="-I$ZSTD_ROOT/include" && ZL="-L$ZSTD_ROOT/lib -Wl,-rpath,$ZSTD_ROOT/lib"
ZSTD_CFLAGS="-DHFT_NO_ZSTD" ZSTD_LIBS=""
if printf '#include <zstd.h>\nint main(){return ZSTD_versionNumber()==0;}\n' |
   "$P2996_ROOT/bin/clang++" -x c++ - $SYSROOT $ZI $ZL -lzstd -o "$OUT/zstd_probe" 2> /dev/null; then
  ZSTD_CFLAGS="$ZI" ZSTD_LIBS="$ZL -lzstd"
fi
TRIPLE_RPATH=""
for t in x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu; do
  [ -d "$P2996_ROOT/lib/$t" ] && TRIPLE_RPATH="-Wl,-rpath,$P2996_ROOT/lib/$t"
done
build() {  # build OUTPUT [flags...]
  local out=$1; shift
  "$P2996_ROOT/bin/clang++" -O2 -DNDEBUG -std=c++26 -freflection -fexpansion-statements -stdlib=libc++ $SYSROOT "$@" \
    -I. -Ibench/hft/include -isystem "$ZPP_BITS_INCLUDE" $BOOST $ZSTD_CFLAGS bench/hft/v6_bench.cpp -o "$out" \
    -L"$P2996_ROOT/lib" -Wl,-rpath,"$P2996_ROOT/lib" $TRIPLE_RPATH $ZSTD_LIBS
}
build "$OUT/v6_bench"
[ "$IR" = 1 ] && build "$OUT/v6_bench_ir" -DHFT_IR -g

PIN=""
command -v taskset > /dev/null && PIN="taskset -c $CPU"
B="$OUT/v6_bench"
SHARDS="0 1 2 3 4 5 6 7"
WHOLE="--shards 1"  # the whole market in one buffer

if [ "$TIME" = 1 ]; then
  : > "$OUT/time.jsonl"
  $PIN "$B" --case universe >> "$OUT/time.jsonl"
  $PIN "$B" --case universe $WHOLE >> "$OUT/time.jsonl"
  for r in $(seq "$REPS"); do
    for s in $SHARDS; do
      for f in xo pool; do $PIN "$B" --case replay --shard "$s" --form "$f" >> "$OUT/time.jsonl"; done
    done
    for f in xo pool; do $PIN "$B" --case replay --shard 0 --form "$f" $WHOLE >> "$OUT/time.jsonl"; done
  done
  for s in $SHARDS; do
    for f in xo zpp; do $PIN "$B" --case snapshot --shard "$s" --format "$f" --repeat 11 >> "$OUT/time.jsonl"; done
  done
  for f in xo zpp; do $PIN "$B" --case snapshot --shard 0 --format "$f" --repeat 11 $WHOLE >> "$OUT/time.jsonl"; done
  for s in $SHARDS; do $PIN "$B" --case delta --shard "$s" >> "$OUT/time.jsonl"; done
  for pad in 512 1536; do $PIN "$B" --case delta --shard 2 --pad-mb "$pad" >> "$OUT/time.jsonl"; done
  for s in 0 2; do
    $PIN "$B" --case delta --shard "$s" --record touches >> "$OUT/time.jsonl"
    $PIN "$B" --case delta --shard "$s" --seq-touch period >> "$OUT/time.jsonl"
  done
  $PIN "$B" --case delta --shard 0 $WHOLE >> "$OUT/time.jsonl"
  $PIN "$B" --case rss >> "$OUT/time.jsonl"
  $PIN "$B" --case rss --prefault 0 >> "$OUT/time.jsonl"
  $PIN "$B" --case rss $WHOLE >> "$OUT/time.jsonl"
fi

if [ "$CLONE" = 1 ]; then
  : > "$OUT/clone.jsonl"
  for pad in 0 640 1536; do
    for m in none save clone clone_into fork; do
      $PIN "$B" --case clone --mode "$m" --pad-mb "$pad" --window-s 1 $WHOLE >> "$OUT/clone.jsonl"
    done
  done
  for m in none save clone clone_into fork; do $PIN "$B" --case clone --shard 0 --mode "$m" >> "$OUT/clone.jsonl"; done
fi

if [ "$IR" = 1 ]; then
  mkdir -p "$OUT/cg"
  cg() {  # cg NAME PHASE args...
    local n=$1 ph=$2; shift 2
    local f="$OUT/cg/$n.$ph"
    rm -f "$f"
    # Same glibc setting as tools/perf_gate (rep movsb/stosb counted per byte otherwise).
    GLIBC_TUNABLES=glibc.cpu.x86_rep_movsb_threshold=0x7fffffffffffffff:glibc.cpu.x86_rep_stosb_threshold=0x7fffffffffffffff \
      valgrind --tool=callgrind --collect-atstart=no --callgrind-out-file="$f" \
      "$OUT/v6_bench_ir" "$@" --ir "$ph" > "$f.json" 2> "$f.log"
    local ir
    ir=$(awk '/^summary:/ {print $2}' "$f")
    [ -n "$ir" ] && printf '{"name":"%s","phase":"%s","ir":%s,"run":%s}\n' "$n" "$ph" "$ir" "$(cat "$f.json")"
    return 0
  }
  export -f cg
  export OUT
  {
    for s in $SHARDS; do
      for f in xo pool; do echo "replay.s$s.$f apply --case replay --shard $s --form $f"; done
      for f in xo zpp; do
        for ph in snapshot ready; do echo "snapshot.s$s.$f $ph --case snapshot --shard $s --format $f --repeat 2"; done
      done
      echo "snapshot.s$s.zpp orders --case snapshot --shard $s --format zpp --repeat 2"
      for ph in apply_touch encode reader; do echo "delta.s$s $ph --case delta --shard $s"; done
    done
    for f in xo pool; do echo "replay.all.$f apply --case replay --form $f $WHOLE"; done
    for pad in 512 1536; do
      for ph in apply_touch encode; do echo "delta.s2.pad$pad $ph --case delta --shard 2 --pad-mb $pad"; done
    done
    for s in 0 2; do
      echo "delta.s$s.touches encode --case delta --shard $s --record touches"
      for ph in apply_touch encode reader; do echo "delta.s$s.seqperiod $ph --case delta --shard $s --seq-touch period"; done
    done
  } | xargs -P "$JOBS" -L 1 bash -c 'cg "$@"' _ > "$OUT/ir.jsonl"
fi

python3 bench/hft/tools/v6_summarize.py "$OUT"
