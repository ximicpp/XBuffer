#!/usr/bin/env bash
# Builds tests/fuzz/validation_outcomes.cpp twice and gives both programs the same damaged wires: every
# typed load and reload must end the same way in both, error text included.
#
#   tools/validation_differential.sh BASE HEAD CASES SEED...
#
# BASE, HEAD  library directories; the same one twice to compare two sets of compiler flags
# CXX                      compiler (default g++)
# XBUFFER_DIFF_FLAGS       its flags (default -std=c++26 -freflection)
# XBUFFER_DIFF_BASE_FLAGS  the flags for BASE (default the same)
# XBUFFER_DIFF_OUT         directory for the programs and their results
# XBUFFER_DIFF_SAME_INPUTS=1  fail when the two libraries save the undamaged wires differently; without it
#                          the seed counts as not comparable, as between two wire formats
set -euo pipefail
(( $# >= 4 )) || { awk 'NR > 1 { if (!/^#/) exit; print }' "$0" >&2; exit 2; }
base=$1 head=$2 cases=$3
shift 3
out=${XBUFFER_DIFF_OUT:-$head/build/validation-differential}
read -r -a head_flags <<< "${XBUFFER_DIFF_FLAGS:--std=c++26 -freflection}"
read -r -a base_flags <<< "${XBUFFER_DIFF_BASE_FLAGS:-${head_flags[*]}}"
mkdir -p "$out"
build() {   # NAME LIBRARY FLAGS...
    "${CXX:-g++}" -O2 "${@:3}" "-I$2" "-I$head/tests/support" "$head/tests/fuzz/validation_outcomes.cpp" -o "$out/$1"
}
build base "$base" "${base_flags[@]}" & pid=$!
build head "$head" "${head_flags[@]}"
wait $pid
inputs() { grep -o 'inputs [0-9]*' "$1"; }
status=0
for seed in "$@"; do
    b=$out/base-$seed.txt h=$out/head-$seed.txt
    "$out/base" "$cases" "$seed" > "$b" & pid=$!
    "$out/head" "$cases" "$seed" > "$h"
    wait $pid
    if cmp -s "$b" "$h"; then
        echo "seed $seed: $cases cases, identical outcomes"
    elif [[ $(inputs "$b") != "$(inputs "$h")" && ${XBUFFER_DIFF_SAME_INPUTS:-0} != 1 ]]; then
        echo "seed $seed: the libraries save differently, not comparable"
    else
        echo "seed $seed: DIFFERENT"
        diff "$b" "$h" | head -n 40 || true
        status=1
    fi
done
exit $status
