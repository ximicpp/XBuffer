#!/usr/bin/env bash
# Per-message x86-64 instruction counts and wire bytes of the game model (bench/slg, demo cases), and
# instruction counts of the character benchmark (bench/cppcon2024/complexity_bench.cpp).
#   bench/per_message/run_x86.sh <out-dir> [step ...]
# Steps, default all, in this order:
#   build                 images, the other libraries at pinned commits, three binaries
#   slg-ir                per-stage instruction counts, every format   -> x86-64/slg-ir/<scale>/
#   slg-ir-default-glibc  the same for Protocol Buffers and XBuffer with glibc's own copy
#                         thresholds                                    -> x86-64/slg-ir/<scale>-default-glibc/
#   slg-bytes             bytes per message, raw and zstd-3            -> x86-64/slg-bytes/<scale>/
#   character-ir          instruction counts of the character benchmark, both glibc settings
#                                                                       -> x86-64/character-ir/
#   tables                summary.md (with the Apple M4 columns when <out-dir>/apple-m4 exists)
# Env: SCALE=M CYCLES=6 SKIP=4 STRIDE=7 SEED=20261021 (bench/slg), CC_SEED=1 CC_ITERS=256 (character
#      benchmark), JOBS=3 (callgrind runs at a time). Needs git, python3 and docker, with network for
#      the build step. See README.md for what is counted and why.
set -euo pipefail
OUT=$(mkdir -p "${1:?usage: run_x86.sh <out-dir> [step ...]}" && cd "$1" && pwd); shift
STEPS=("$@"); [[ ${#STEPS[@]} -gt 0 ]] || STEPS=(build slg-ir slg-ir-default-glibc slg-bytes character-ir tables)
SCALE=${SCALE:-M}; CYCLES=${CYCLES:-6}; SKIP=${SKIP:-4}; STRIDE=${STRIDE:-7}; SEED=${SEED:-20261021}
CC_SEED=${CC_SEED:-1}; CC_ITERS=${CC_ITERS:-256}; JOBS=${JOBS:-3}
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
BASE_IMAGE=xo-cppcon24; IMAGE=xo-per-message
WORK=$OUT/work; BIN=$WORK/bin; DEPS=$WORK/deps; RES=$OUT/x86-64
# callgrind counts one instruction per byte that `rep movsb` or `rep stosb` moves, and glibc uses
# them for large copies. The main runs raise both thresholds so that copies run the vector loops,
# as the performance gate does (tools/perf_gate/perf_gate.py IR_ENV).
TUNABLES=glibc.cpu.x86_rep_movsb_threshold=1073741824:glibc.cpu.x86_rep_stosb_threshold=1073741824
CALLGRIND=(valgrind --tool=callgrind --collect-atstart=no --dump-instr=no --callgrind-out-file=/out/cg.out --log-file=/out/vg.log)
log() { echo "[per-message] $*" >&2; }

build() {
    log "images $BASE_IMAGE (GCC 16.2 and the Debian packages) and $IMAGE (+ valgrind)"
    docker build -q -t "$BASE_IMAGE" "$SRC/bench/cppcon2024" > /dev/null
    docker build -q -t "$IMAGE" "$HERE" > /dev/null
    log "other libraries at pinned commits (zpp_bits v4.7.6, cista v0.16, cereal v1.3.2)"
    mkdir -p "$DEPS" "$BIN"
    while read -r name url commit; do
        [[ -d "$DEPS/$name/.git" ]] || git clone -q "$url" "$DEPS/$name"
        git -C "$DEPS/$name" checkout -q "$commit"
    done <<'DEPS'
zpp_bits https://github.com/eyalz800/zpp_bits 4a57ecd68a481c2cd6e7ee94aaf83282a735fded
cista https://github.com/felixguendling/cista 015b94e66c4c0d7c1ef29742383a024c84fbbba1
cereal https://github.com/USCiLab/cereal ebef1e929807629befafbb2918ea1a08c7194554
DEPS
    log "build slg_bench_ir, slg_bench_z, complexity_bench_ir"
    docker run --rm --network none -v "$SRC":/src:ro -v "$DEPS":/deps:ro -v "$BIN":/out "$IMAGE" bash -c '
        set -e; mkdir -p /out/gen && cd /out/gen
        protoc --cpp_out=. -I /src/bench/slg/schema /src/bench/slg/schema/slg.proto
        flatc --cpp -o . /src/bench/slg/schema/slg.fbs
        flatc --cpp -o . /src/bench/cppcon2024/schema/character.fbs
        flatc --cpp -o . /src/bench/cppcon2024/schema/rich_character.fbs
        cp /src/bench/cppcon2024/schema/character.capnp . && capnp compile -oc++ character.capnp
        cp /src/bench/cppcon2024/schema/rich_character.capnp . && capnp compile -oc++ rich_character.capnp
        protoc --proto_path=/src/bench/cppcon2024/schema --cpp_out=. /src/bench/cppcon2024/schema/character.proto
        protoc --proto_path=/src/bench/cppcon2024/schema --cpp_out=. /src/bench/cppcon2024/schema/rich_character.proto
        CXX="g++ -std=c++26 -freflection -O3 -DNDEBUG"
        SLG="-DSLG_WITH_XBUFFER=1 -DSLG_WITH_ZPP_BITS=1 -DSLG_WITH_CISTA=1 -DSLG_WITH_PROTOBUF=1 -DSLG_WITH_FLATBUFFERS=1 -DSLG_WITH_CEREAL=1"
        SLG="$SLG -I/src -I/src/bench/slg/include -I/src/bench/slg/adapters -I/src/bench/slg/bench -I/out/gen"
        SLG="$SLG -isystem /deps/zpp_bits -isystem /deps/cista/include -isystem /deps/cereal/include"
        # Instruction counts: per-stage dumps, no compression pass. Bytes: zstd-3 and lz4, no hooks.
        $CXX $SLG -DSLG_IR_COUNT=1 -DSLG_IR_PER_STAGE=1 /src/bench/slg/bench/slg_bench.cpp slg.pb.cc \
            -o /out/slg_bench_ir -pthread -lprotobuf & ir=$!
        $CXX $SLG -DSLG_WITH_COMPRESSION=1 /src/bench/slg/bench/slg_bench.cpp slg.pb.cc \
            -o /out/slg_bench_z -pthread -lprotobuf -lzstd -llz4 & z=$!
        wait $ir; wait $z
        $CXX -DCC_IR_COUNT=1 -I/src -I/out/gen -isystem /deps/zpp_bits -isystem /deps/cista/include \
            /src/bench/cppcon2024/complexity_bench.cpp \
            character.capnp.c++ character.pb.cc rich_character.capnp.c++ rich_character.pb.cc \
            -o /out/complexity_bench_ir -lprotobuf -lcapnp -lkj -lzstd -pthread
        { g++ --version | head -1; valgrind --version
          dpkg-query -W libprotobuf-dev libcapnp-dev libflatbuffers-dev libmsgpack-cxx-dev libzstd-dev liblz4-dev; } > /out/toolchain.txt'
    mkdir -p "$RES"
    { cat "$BIN/toolchain.txt"
      for name in zpp_bits cista cereal; do echo "$name $(git -C "$DEPS/$name" rev-parse HEAD)"; done
      echo "source $(git -C "$SRC" rev-parse HEAD)$(git -C "$SRC" diff --quiet HEAD -- . || echo ' (modified)')"
    } > "$RES/toolchain.txt"
}

# slg_ir_one <result-dir> <format> <native|app> <tunables|default>
# One format in one process under callgrind. "app" skips XBuffer's byte-level delta stages
# (SLG_NATIVE_OFF=1), as the formal runs do: the application-level rows of every format come from
# such processes, the byte-level rows (N*, LN) from a process with them on.
slg_ir_one() {
    local res=$1 fmt=$2 native=$3 glibc=$4 tag=$2; [[ $native == native ]] && tag=$fmt.native
    local run=$WORK/runs/$(basename "$res")/$tag
    local envs=(-e SLG_REUSE=1 -e SLG_CASES=demo -e SLG_XBUFFER_CAP_MIB=16 -e "SLG_IR_KEYS=*"
                -e "SLG_IR_SKIP_CYCLES=$SKIP" -e SLG_IR_DUMP=1 -e "SLG_IR_STRIDE=$STRIDE")
    [[ $native == native ]] || envs+=(-e SLG_NATIVE_OFF=1)
    [[ $glibc == default ]] || envs+=(-e "GLIBC_TUNABLES=$TUNABLES")
    rm -rf "$run"; mkdir -p "$run" "$res"
    docker run --rm --network none "${envs[@]}" -v "$BIN":/b:ro -v "$run":/out "$IMAGE" "${CALLGRIND[@]}" \
        /b/slg_bench_ir --mode bench --scale "$SCALE" --cycles "$CYCLES" --seed "$SEED" --formats "$fmt" \
        --out /out/raw.jsonl > "$run/stdout.txt" 2>&1
    python3 "$HERE/agg_slg_ir.py" "$run" "$SKIP" > "$res/$tag.json"
    find "$run" -name 'cg.out*' -delete
    log "done $(basename "$res") $tag"
}

# Run the queued "<format> <native|app>" lines, JOBS at a time; fail if any run failed.
slg_ir_all() {
    local res=$1 glibc=$2 fmt native pids=() rc=0 pid
    while read -r fmt native; do
        while (( $(jobs -rp | wc -l) >= JOBS )); do sleep 2; done
        slg_ir_one "$res" "$fmt" "$native" "$glibc" & pids+=($!)
    done
    for pid in "${pids[@]}"; do wait "$pid" || rc=1; done
    return $rc
}

slg_ir() {
    log "slg-ir: scale $SCALE, cycles $CYCLES (counted from $SKIP), every ${STRIDE}th call of a stage"
    slg_ir_all "$RES/slg-ir/$SCALE" tunables <<'RUNS'
xbuffer_trusted app
xbuffer app
protobuf app
flatbuffers app
flatbuffers_noverify app
zpp_bits app
cista_unchecked app
cista app
cereal app
xbuffer_trusted native
xbuffer native
RUNS
}

slg_ir_default_glibc() {
    log "slg-ir-default-glibc: the same runs with glibc's own rep movsb/stosb thresholds"
    slg_ir_all "$RES/slg-ir/$SCALE-default-glibc" default <<'RUNS'
protobuf app
xbuffer_trusted app
xbuffer_trusted native
RUNS
}

# Bytes need no callgrind. The raw rows also carry wall-clock times of this container, which are
# not results (x86-64 reports instruction counts only), so only the byte and count rows are kept.
slg_bytes() {
    log "slg-bytes: scale $SCALE, $CYCLES cycles"
    local res=$RES/slg-bytes/$SCALE run=$WORK/runs/slg-bytes fmt envs
    mkdir -p "$res" "$run"
    for fmt in xbuffer_trusted protobuf flatbuffers zpp_bits cista_unchecked cereal; do
        envs=(-e SLG_REUSE=1 -e SLG_CASES=demo)
        [[ $fmt == xbuffer_trusted ]] || envs+=(-e SLG_NATIVE_OFF=1)
        docker run --rm --network none "${envs[@]}" -v "$BIN":/b:ro -v "$run":/out "$IMAGE" \
            /b/slg_bench_z --mode bench --scale "$SCALE" --cycles "$CYCLES" --seed "$SEED" --formats "$fmt" \
            --out "/out/$fmt.jsonl" > "$run/$fmt.stdout.txt" 2>&1
        grep -v '"ns":' "$run/$fmt.jsonl" > "$res/$fmt.jsonl"
        log "done slg-bytes $fmt"
    done
}

character_ir_one() {
    local tag=$1 glibc=$2 run=$WORK/runs/character-ir/$1 envs=(-e "CC_IR=$CC_ITERS")
    [[ $glibc == default ]] || envs+=(-e "GLIBC_TUNABLES=$TUNABLES")
    rm -rf "$run"; mkdir -p "$run" "$RES/character-ir"
    docker run --rm --network none "${envs[@]}" -v "$BIN":/b:ro -v "$run":/out "$IMAGE" bash -c \
        "${CALLGRIND[*]} /b/complexity_bench_ir --seed $CC_SEED > /out/run.txt 2> /out/stderr.txt"
    python3 "$HERE/agg_character_ir.py" "$run" "$CC_ITERS" > "$RES/character-ir/$tag.json"
    find "$run" -name 'cg.out*' -delete
    log "done character-ir $tag"
}

character_ir() {
    log "character-ir: seed $CC_SEED, 64 warm-up and $CC_ITERS counted iterations per operation"
    local rc=0
    character_ir_one "seed$CC_SEED" tunables & local a=$!
    character_ir_one "seed${CC_SEED}_default_glibc" default & local b=$!
    wait "$a" || rc=1; wait "$b" || rc=1
    return $rc
}

tables() {
    python3 "$HERE/tables.py" "$OUT" --scale "$SCALE" > "$OUT/summary.md"
    log "wrote $OUT/summary.md"
}

for step in "${STEPS[@]}"; do
    case $step in
        build) build ;;
        slg-ir) slg_ir ;;
        slg-ir-default-glibc) slg_ir_default_glibc ;;
        slg-bytes) slg_bytes ;;
        character-ir) character_ir ;;
        tables) tables ;;
        *) echo "unknown step: $step" >&2; exit 2 ;;
    esac
done
