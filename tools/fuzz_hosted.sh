#!/usr/bin/env bash
# One libFuzzer target with a stock Clang that carries the libFuzzer runtime
# (Ubuntu: clang-18 and libclang-rt-18-dev): the C++20 field-list build with
# ASan+UBSan. This is what .github/workflows/nightly-fuzz.yml runs for each
# target on GitHub's hosted runners; it needs no submodule, no Docker image
# and no P2996 toolchain. tools/fuzz_libfuzzer.sh is the long form (P2996
# Clang, both backends, findings reports) and tools/fuzz_prerelease.sh the
# release round.
#
#   tools/fuzz_hosted.sh TARGET --seconds N --corpus DIR --out DIR
#                        [--cxx clang++-18] [--build DIR] [-j N]
#
#   seeds -> replay of the kept corpus, the seeds and
#   tests/fuzz/regressions/TARGET (-runs=0) -> fuzz (-fork=N, --seconds)
#   -> merge into --corpus
#
# --corpus DIR is the corpus kept between runs (one file per input; made when
# missing). After the run it holds the merged corpus.
# --out DIR gets build.log, seeds.log, replay.log, fuzz.log, merge.log and
# artifacts/: every crash, leak, timeout and out-of-memory input.
#
# Exit status: 0 no findings; 1 findings (OUT/artifacts is not empty) or a
# fuzzer that did not finish; 2 bad arguments or a failed build.
set -uo pipefail

KNOWN='v2_wire wire_schemas delta_sync shared_delta schema_family schema_handshake id_index portable_reverse inplace_receive delta_wire_path'
# The limits of tools/fuzz_libfuzzer.sh: fuzzing, merging and replay.
FUZZ_FLAGS='-max_len=262144 -rss_limit_mb=2048 -timeout=30'

usage() {
  echo "usage: $0 TARGET --seconds N>=10 --corpus DIR --out DIR [--cxx COMPILER] [--build DIR] [-j N]" >&2
  echo "targets: $KNOWN" >&2
  exit 2
}

T=${1:-}
case " $KNOWN " in *" $T "*) shift ;; *) usage ;; esac
SECS='' CORPUS='' OUT='' CXX=clang++-18 BUILD='' JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
while [ $# -gt 0 ]; do
  case "$1" in
    --seconds|--corpus|--out|--cxx|--build|-j) [ -n "${2:-}" ] || usage ;;
  esac
  case "$1" in
    --seconds) SECS=$2; shift 2 ;;
    --corpus) CORPUS=$2; shift 2 ;;
    --out) OUT=$2; shift 2 ;;
    --cxx) CXX=$2; shift 2 ;;
    --build) BUILD=$2; shift 2 ;;
    -j) JOBS=$2; shift 2 ;;
    *) usage ;;
  esac
done
[[ "$SECS" =~ ^[0-9]+$ ]] && [ "$SECS" -ge 10 ] && [ -n "$CORPUS" ] && [ -n "$OUT" ] || usage
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || usage

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd) || exit 2
mkdir -p "$CORPUS" "$OUT" && CORPUS=$(cd "$CORPUS" && pwd) && OUT=$(cd "$OUT" && pwd) || exit 2
BUILD=${BUILD:-$ROOT/build/fuzz-hosted}
ARTS=$OUT/artifacts WORK=$OUT/work SEEDS=$OUT/seeds
rm -rf "$ARTS" "$WORK" "$SEEDS" "$OUT/merged" && mkdir -p "$ARTS" "$WORK" "$SEEDS" "$OUT/merged" || exit 2

# The program that writes the target's seeds, and its arguments before the directory.
case "$T" in
  v2_wire) SEEDER=test_v2_fuzz SEED_ARGS=--write-corpus ;;
  wire_schemas|schema_family|schema_handshake) SEEDER=fuzz_${T}_seeds SEED_ARGS='' ;;
  delta_wire_path) SEEDER=fuzz_delta_sync_replay SEED_ARGS=--write-seeds ;;
  *) SEEDER=fuzz_${T}_replay SEED_ARGS=--write-seeds ;;
esac

GENERATOR=()
command -v ninja > /dev/null 2>&1 && GENERATOR=(-G Ninja)
echo "== $T: $("$CXX" --version | head -n 1), $SECS s, -fork=$JOBS"
{ cmake -S "$ROOT" -B "$BUILD" ${GENERATOR[@]+"${GENERATOR[@]}"} -DCMAKE_BUILD_TYPE=Debug -DXBUFFER_CXX_STANDARD=20 \
    -DCMAKE_CXX_COMPILER="$CXX" \
    "-DCMAKE_CXX_FLAGS=-O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer" \
    -DXBUFFER_BUILD_FUZZERS=ON -DXBUFFER_BUILD_EXAMPLES=OFF -DXBUFFER_BUILD_TOOLS=OFF &&
  cmake --build "$BUILD" --parallel "$JOBS" --target "fuzz_$T" "$SEEDER"; } > "$OUT/build.log" 2>&1 ||
  { echo "== $T: build failed, see build.log"; tail -n 40 "$OUT/build.log"; exit 2; }
BIN=$BUILD/bin/Debug
FUZZER=$BIN/fuzz_$T

SYMBOLIZER=$(command -v llvm-symbolizer-18 || command -v llvm-symbolizer || true)
SAN=halt_on_error=1${SYMBOLIZER:+:external_symbolizer_path=$SYMBOLIZER}
export ASAN_OPTIONS=detect_leaks=1:$SAN UBSAN_OPTIONS=print_stacktrace=1:$SAN

# shellcheck disable=SC2086
"$BIN/$SEEDER" $SEED_ARGS "$SEEDS" > "$OUT/seeds.log" 2>&1 ||
  { echo "== $T: writing the seeds failed, see seeds.log"; tail -n 20 "$OUT/seeds.log"; exit 2; }
INPUTS=("$CORPUS" "$SEEDS")
[ -d "$ROOT/tests/fuzz/regressions/$T" ] && INPUTS+=("$ROOT/tests/fuzz/regressions/$T")
echo "== $T: corpus $(find "$CORPUS" -type f | wc -l) files, seeds $(find "$SEEDS" -type f | wc -l)"

# Fork mode skips a crashing initial input without a word, so everything the
# run starts from is executed once in a single process first.
# shellcheck disable=SC2086
"$FUZZER" -runs=0 $FUZZ_FLAGS -artifact_prefix="$ARTS/" "${INPUTS[@]}" > "$OUT/replay.log" 2>&1 ||
  echo "== $T: replay failed (exit $?), see replay.log"

# shellcheck disable=SC2086
timeout -s KILL $((SECS * 2 + 600)) "$FUZZER" -max_total_time="$SECS" $FUZZ_FLAGS \
  -fork="$JOBS" -ignore_crashes=1 -ignore_ooms=1 -ignore_timeouts=1 -use_value_profile=1 \
  -print_final_stats=1 -artifact_prefix="$ARTS/" "$WORK" "${INPUTS[@]}" > "$OUT/fuzz.log" 2>&1
FUZZ_EXIT=$?
echo "== $T: fuzzer exit $FUZZ_EXIT"
grep -E '^(stat::|INFO: fuzzed for)' "$OUT/fuzz.log" | tail -n 8

# An input the merge trips on lands in OUT, not in artifacts: the fuzz step
# has already reported it.
# shellcheck disable=SC2086
if "$FUZZER" -merge=1 -use_value_profile=1 $FUZZ_FLAGS -artifact_prefix="$OUT/merge-" \
     "$OUT/merged" "$CORPUS" "$WORK" "$SEEDS" > "$OUT/merge.log" 2>&1; then
  find "$CORPUS" -mindepth 1 -delete && cp -R "$OUT/merged/." "$CORPUS/" && rm -rf "$OUT/merged" "$WORK"
  echo "== $T: merged corpus $(find "$CORPUS" -type f | wc -l) files"
else
  echo "== $T: merge failed, corpus left as it was, see merge.log"
fi

FOUND=$(find "$ARTS" -type f | wc -l)
if [ "$FOUND" -gt 0 ]; then
  echo "== $T: $FOUND finding(s):"
  ls -l "$ARTS"
  echo "reproduce: $FUZZER $FUZZ_FLAGS <input>"
  exit 1
fi
[ "$FUZZ_EXIT" = 0 ] || { echo "== $T: the fuzzer did not finish, see fuzz.log"; tail -n 30 "$OUT/fuzz.log"; exit 1; }
echo "== $T: no findings"
