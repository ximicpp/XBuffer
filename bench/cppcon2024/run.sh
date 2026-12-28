#!/usr/bin/env bash
# One command: build the toolchain image, build both benchmarks, run them pinned, summarize.
#   bench/cppcon2024/run.sh <out-dir>
# Env: RUNS=9 (process runs, median taken per metric), CPU=2 (docker --cpuset-cpus),
#      QUICK=1 (short smoke run). Needs git, python3, docker with network for the first build.
# Writes rich.md (complexity_bench: RichCharacter) and flat.md (cppcon2024_bench: the Character of the talk).
set -euo pipefail
OUT=$(mkdir -p "${1:?usage: run.sh <out-dir>}" && cd "$1" && pwd)
RUNS=${RUNS:-9}; CPU=${CPU:-2}; QUICK=${QUICK:-0}
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
IMAGE=xo-cppcon24
log() { echo "[cppcon2024] $*" >&2; }

log "image $IMAGE (GCC 16.2 + Debian rivals)"
docker build -q -t "$IMAGE" "$HERE" > /dev/null

log "rivals cloned on the host (zpp_bits v4.7.6, cista v0.16)"
mkdir -p "$OUT/deps"
while read -r name url commit; do
  [[ -d "$OUT/deps/$name/.git" ]] || git clone -q "$url" "$OUT/deps/$name"
  git -C "$OUT/deps/$name" checkout -q "$commit"
done <<'DEPS'
zpp_bits https://github.com/eyalz800/zpp_bits 4a57ecd68a481c2cd6e7ee94aaf83282a735fded
cista https://github.com/felixguendling/cista 015b94e66c4c0d7c1ef29742383a024c84fbbba1
DEPS

log "build"
mkdir -p "$OUT/bin"
docker run --rm --network none -v "$SRC":/src:ro -v "$OUT/deps":/deps:ro -v "$OUT/bin":/out "$IMAGE" bash -c '
  set -e; mkdir -p /out/gen && cd /out/gen
  SCHEMA=/src/bench/cppcon2024/schema
  FLAGS="-std=c++23 -O3 -DNDEBUG -I/src/include -I/out/gen -isystem /deps/zpp_bits -isystem /deps/cista/include"
  LIBS="-lprotobuf -lcapnp -lkj -lzstd -pthread"
  flatc --cpp -o . $SCHEMA/character.fbs $SCHEMA/rich_character.fbs
  cp $SCHEMA/*.capnp . && capnp compile -oc++ character.capnp rich_character.capnp
  protoc --proto_path=$SCHEMA --cpp_out=. $SCHEMA/character.proto $SCHEMA/rich_character.proto
  g++ $FLAGS /src/bench/cppcon2024/complexity_bench.cpp character.capnp.c++ character.pb.cc \
    rich_character.capnp.c++ rich_character.pb.cc -o /out/complexity_bench $LIBS
  g++ $FLAGS /src/bench/cppcon2024/cppcon2024_bench.cpp character.capnp.c++ character.pb.cc -o /out/cppcon2024_bench $LIBS
  { g++ --version | head -1; dpkg-query -W libprotobuf-dev libcapnp-dev libflatbuffers-dev libmsgpack-cxx-dev libzstd-dev; } > /out/toolchain.txt'
git -C "$SRC" rev-parse HEAD > "$OUT/bin/commit.txt"

ARGS=(); [[ $QUICK == 1 ]] && ARGS=(--quick)
run() { docker run --rm --network none --cpuset-cpus="$CPU" -v "$OUT/bin":/out:ro "$IMAGE" "$@" "${ARGS[@]}"; }
for i in $(seq 1 "$RUNS"); do
  log "run $i/$RUNS on cpu $CPU"
  run /out/complexity_bench --seed "$i" > "$OUT/rich$i.txt"
  run /out/cppcon2024_bench > "$OUT/flat$i.txt"
done
python3 "$HERE/summarize_complexity.py" "$OUT"/rich*.txt > "$OUT/rich.md"
python3 "$HERE/summarize.py" "$OUT"/flat*.txt > "$OUT/flat.md"
log "$OUT/rich.md and $OUT/flat.md"
