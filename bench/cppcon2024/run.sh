#!/usr/bin/env bash
# One command: get the rivals, build both benchmarks, run them, summarize.
#   bench/cppcon2024/run.sh <out-dir>
# Env: RUNS=9 (process runs, median taken per metric), QUICK=1 (short smoke run),
#      NATIVE=1 (no docker: builds the rivals from source with CXX, clang++ if not given; what macOS does),
#      CPU=2 (docker --cpuset-cpus). Needs git, python3 and the network for the first build, and docker or cmake.
# Writes rich.md (complexity_bench: RichCharacter) and flat.md (cppcon2024_bench: the Character of the talk).
set -euo pipefail
OUT=$(mkdir -p "${1:?usage: run.sh <out-dir>}" && cd "$1" && pwd)
RUNS=${RUNS:-9}; CPU=${CPU:-2}; QUICK=${QUICK:-0}
NATIVE=${NATIVE:-$([[ $(uname) == Darwin ]] && echo 1 || echo 0)}
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
IMAGE=xo-cppcon24
log() { echo "[cppcon2024] $*" >&2; }

log "rivals"
mkdir -p "$OUT/deps" "$OUT/bin"
get() {  # name, repository, commit or tag
  [[ -d "$OUT/deps/$1/.git" ]] && return
  git init -q "$OUT/deps/$1"
  git -C "$OUT/deps/$1" fetch -q --depth 1 "https://github.com/$2" "$3"
  git -C "$OUT/deps/$1" checkout -q --detach FETCH_HEAD
}
get zpp_bits eyalz800/zpp_bits 4a57ecd68a481c2cd6e7ee94aaf83282a735fded   # v4.7.6
get cista felixguendling/cista 015b94e66c4c0d7c1ef29742383a024c84fbbba1   # v0.16

if [[ $NATIVE == 1 ]]; then
  export CXX=${CXX:-clang++}
  build() {  # name, directory with its CMakeLists.txt, options
    local name=$1 from=$2; shift 2
    [[ -f "$OUT/deps/$name/done" ]] && return
    log "build $name"
    { cmake -S "$OUT/deps/$from" -B "$OUT/deps/$name/build" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
        -DCMAKE_INSTALL_PREFIX="$OUT/deps/installed" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@" &&
      cmake --build "$OUT/deps/$name/build" -j 8 --target install; } > "$OUT/deps/$name.log" 2>&1 ||
      { tail -20 "$OUT/deps/$name.log" >&2; exit 1; }
    touch "$OUT/deps/$name/done"
  }
  # The versions of the Dockerfile.
  get protobuf protocolbuffers/protobuf v21.12;  build protobuf protobuf -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_WITH_ZLIB=OFF
  get capnproto capnproto/capnproto v1.1.0;      build capnproto capnproto -DBUILD_TESTING=OFF -DWITH_OPENSSL=OFF -DWITH_ZLIB=OFF
  get flatbuffers google/flatbuffers v23.5.26;   build flatbuffers flatbuffers -DFLATBUFFERS_BUILD_TESTS=OFF
  get msgpack msgpack/msgpack-c cpp-7.0.0;       build msgpack msgpack -DMSGPACK_USE_BOOST=OFF -DMSGPACK_BUILD_TESTS=OFF
  get zstd facebook/zstd v1.5.7;                 build zstd zstd/build/cmake -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_SHARED=OFF
  within() { "$@"; }
else
  log "image $IMAGE (GCC 16.2 + Debian rivals)"
  docker build -q -t "$IMAGE" "$HERE" > /dev/null
  within() {
    docker run --rm --network none ${PINNED:+--cpuset-cpus="$CPU"} -v "$SRC":"$SRC":ro -v "$OUT":"$OUT" "$IMAGE" "$@"
  }
fi

log "build"
within bash "$HERE/build.sh" "$OUT/bin" "$OUT/deps"
git -C "$SRC" rev-parse HEAD > "$OUT/bin/commit.txt"

ARGS=(); [[ $QUICK == 1 ]] && ARGS=(--quick)
PINNED=1
for i in $(seq 1 "$RUNS"); do
  log "run $i/$RUNS"
  within "$OUT/bin/complexity_bench" --seed "$i" ${ARGS[@]+"${ARGS[@]}"} > "$OUT/rich$i.txt"
  within "$OUT/bin/cppcon2024_bench" ${ARGS[@]+"${ARGS[@]}"} > "$OUT/flat$i.txt"
done
python3 "$HERE/summarize_complexity.py" "$OUT"/rich*.txt > "$OUT/rich.md"
python3 "$HERE/summarize.py" "$OUT"/flat*.txt > "$OUT/flat.md"
log "$OUT/rich.md and $OUT/flat.md"
