#!/usr/bin/env bash
# Builds the library's tests for one target, runs them all with CTest and checks the wire corpus of
# tests/test_cross_compiler_wire.cpp.
#
#   tools/native_targets.sh TARGET [--std 20|23|26] [--build DIR] [--ref DIR | --write-ref DIR] [-j N] [CMake arguments]
#
# TARGET       host: the host's compiler; otherwise a file of cmake/toolchains/ without .cmake. Its first
#              lines name the tools it needs and how CTest runs the programs (wine, qemu, a simulator).
# --ref        a corpus that another build wrote: this build must load it, and write and edit the same
#              cases to the same bytes
# --write-ref  write the corpus of this build; on a little-endian host
#
# Default: C++20, build/native-TARGET-c++STD, all cores. The logs stay in the build directory.
# Runs under the bash 3.2 of macOS too (an empty array needs ${a[@]+"${a[@]}"}).
set -euo pipefail

usage() { awk 'NR > 1 { if (!/^#/) exit; print }' "$0" >&2; exit 2; }
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
TARGET=${1:-}; [[ -n $TARGET && $TARGET != -* ]] || usage
shift
STD=20 BUILD='' REF='' WRITE='' JOBS=$(getconf _NPROCESSORS_ONLN) ARGS=()
while (( $# )); do
    case $1 in
        --std) STD=$2; shift 2 ;;
        --build) BUILD=$2; shift 2 ;;
        --ref) REF=$(cd "$2" && pwd); shift 2 ;;
        --write-ref) mkdir -p "$2"; WRITE=$(cd "$2" && pwd); shift 2 ;;
        -j) JOBS=$2; shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
case $TARGET in
    host) ;;
    android-*) ARGS+=(-DXBUFFER_ANDROID_QEMU=ON) ;;
    # wine 9.0 aborts at startup when TMPDIR is set (Ubuntu 24.04).
    mingw-*|msvc-*|clang-cl-*) unset TMPDIR; export WINEDEBUG=${WINEDEBUG:-fixme-all} ;;
esac
if [[ $TARGET != host ]]; then
    toolchain=$REPO/cmake/toolchains/$TARGET.cmake
    [[ -f $toolchain ]] || { echo "no $toolchain" >&2; exit 2; }
    ARGS+=("-DCMAKE_TOOLCHAIN_FILE=$toolchain")
fi
if command -v ninja > /dev/null; then ARGS+=(-G Ninja); fi
BUILD=${BUILD:-$REPO/build/native-$TARGET-c++$STD}
mkdir -p "$BUILD"
BUILD=$(cd "$BUILD" && pwd)

step() {   # NAME COMMAND...: its output goes to NAME.log
    local name=$1; shift
    "$@" > "$BUILD/$name.log" 2>&1 || { tail -n 60 "$BUILD/$name.log"; echo "$TARGET: $name failed, see $BUILD/$name.log"; exit 1; }
}
step configure cmake -S "$REPO" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release "-DXBUFFER_CXX_STANDARD=$STD" ${ARGS[@]+"${ARGS[@]}"}
step build cmake --build "$BUILD" --parallel "$JOBS"
step ctest ctest --test-dir "$BUILD" --no-tests=error --output-on-failure --timeout 1800 --parallel "$JOBS"
corpus=''
if [[ -n $REF$WRITE ]]; then
    # The command as CTest runs it, with its emulator.
    wire=$(ctest --test-dir "$BUILD" --show-only=json-v1 | python3 -c 'import json, shlex, sys
print(*(shlex.join(t["command"]) for t in json.load(sys.stdin)["tests"] if t["name"] == "test_cross_compiler_wire"))')
    if [[ -n $REF ]]; then eval "step corpus $wire --read '$REF'"; corpus=', the corpus of the reference build loads and is the same bytes here'; fi
    if [[ -n $WRITE ]]; then eval "step write-corpus $wire --write '$WRITE'"; corpus="$corpus, corpus written"; fi
fi
echo "$TARGET C++$STD: $(grep -E '^[0-9]+% tests passed' "$BUILD/ctest.log")$corpus"
