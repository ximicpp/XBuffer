#!/usr/bin/env bash
# Wall-clock times per message on a quiet Apple silicon Mac, with the binaries of build_m4.sh.
#   bench/per_message/run_m4.sh <out-dir> [step ...]
# Steps, default the first two:
#   character    complexity_bench, CC_RUNS processes (seeds 1..n)      -> apple-m4/character_summary.md
#   slg          bench/slg demo cases at SCALE, BATCHES batches of one process per format, the order
#                rotated per batch, CYCLES cycles each                 -> apple-m4/slg_stage_medians.tsv
#   gameserver   demo/gameserver end to end; GS_BIN names the directory with gs_logic, gs_gateway and
#                gs_bot (demo/gameserver/README.md builds them), redis-server is on PATH
#                                                                      -> apple-m4/gameserver/*.txt
# Env: CC_RUNS=9 BATCHES=5 SCALE=M CYCLES=21 SEED=20261021 MAX_LOAD=2 (a process starts once the
#      1-minute load average is at most this; after 10 minutes it starts anyway and says so in
#      apple-m4/loadlog.txt). A process that fails stops the run.
set -euo pipefail
OUT=$(mkdir -p "${1:?usage: run_m4.sh <out-dir> [step ...]}" && cd "$1" && pwd); shift
STEPS=("$@"); [[ ${#STEPS[@]} -gt 0 ]] || STEPS=(character slg)
CC_RUNS=${CC_RUNS:-9}; BATCHES=${BATCHES:-5}; SCALE=${SCALE:-M}; CYCLES=${CYCLES:-21}; SEED=${SEED:-20261021}
MAX_LOAD=${MAX_LOAD:-2}
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
BIN=$OUT/work/bin; RUNS=$OUT/work/runs; RES=$OUT/apple-m4; LOG=$RES/loadlog.txt
mkdir -p "$RES" "$RUNS/character" "$RUNS/slg"
cp "$BIN/toolchain.txt" "$RES/toolchain.txt" 2>/dev/null || true

gate() {
    local waited=0 load
    while :; do
        load=$(sysctl -n vm.loadavg | awk '{print $2}')
        if awk "BEGIN{exit !($load<=$MAX_LOAD)}"; then echo "$(date +%T) $1 load1=$load waited=${waited}s" >> "$LOG"; return; fi
        if (( waited >= 600 )); then echo "$(date +%T) $1 load1=$load waited=${waited}s GAVE UP WAITING, ran anyway" >> "$LOG"; return; fi
        sleep 15; waited=$((waited + 15))
    done
}

character() {
    local n
    for n in $(seq 1 "$CC_RUNS"); do
        gate "character_run$n"
        "$BIN/complexity_bench" --seed "$n" > "$RUNS/character/run$n.txt"
    done
    python3 "$SRC/bench/cppcon2024/summarize_complexity.py" "$RUNS"/character/run*.txt > "$RES/character_summary.md"
}

slg() {
    local formats=(xbuffer_trusted xbuffer zpp_bits cista_unchecked cista protobuf flatbuffers flatbuffers_noverify cereal)
    local b i f n=${#formats[@]} common=(--mode bench --scale "$SCALE" --cycles "$CYCLES" --seed "$SEED")
    for b in $(seq 1 "$BATCHES"); do
        for i in $(seq 0 $((n - 1))); do
            f=${formats[$(( (i + b - 1) % n ))]}
            gate "slg_${f}_$b"
            SLG_REUSE=1 SLG_CASES=demo SLG_NATIVE_OFF=1 "$BIN/slg_bench_all" "${common[@]}" --formats "$f" \
                --out "$RUNS/slg/head_${f}_$b.jsonl" > "$RUNS/slg/head_${f}_$b.log" 2>&1
        done
        gate "slg_native_$b"
        SLG_REUSE=1 SLG_CASES=demo "$BIN/slg_bench_all" "${common[@]}" --formats xbuffer_trusted \
            --out "$RUNS/slg/native_xbuffer_trusted_$b.jsonl" > "$RUNS/slg/native_xbuffer_trusted_$b.log" 2>&1
    done
    python3 "$HERE/stage_medians.py" "$RUNS/slg" > "$RES/slg_stage_medians.tsv"
}

gameserver() {
    local tools=$SRC/demo/gameserver/tools n out=$RES/gameserver
    : "${GS_BIN:?gameserver: set GS_BIN to the directory with gs_logic, gs_gateway and gs_bot}"
    mkdir -p "$out" "$RUNS/gs"
    ulimit -n 65536 2>/dev/null || ulimit -n "$(ulimit -Hn)"
    gate gs_a; OUT_DIR=$RUNS/gs/a "$tools/run_demo.sh" "$GS_BIN" 1000 30 10 2 4 > "$out/a.txt" 2>&1
    gate gs_b; OUT_DIR=$RUNS/gs/b "$tools/run_demo.sh" "$GS_BIN" 2000 20 50 2 4 > "$out/b.txt" 2>&1
    for n in 1 2 3; do gate "gs_perf$n"; OUT_DIR=$RUNS/gs/perf$n "$tools/run_faults.sh" "$GS_BIN" perf > "$out/perf$n.txt" 2>&1; done
    gate gs_baseline; OUT_DIR=$RUNS/gs/baseline "$tools/run_faults.sh" "$GS_BIN" baseline > "$out/baseline.txt" 2>&1
}

for step in "${STEPS[@]}"; do
    case $step in
        character) character ;;
        slg) slg ;;
        gameserver) gameserver ;;
        *) echo "unknown step: $step" >&2; exit 2 ;;
    esac
done
