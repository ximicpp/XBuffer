#!/usr/bin/env bash
# Checks the checked-out tree on a Linux x86-64 host and writes REPORT.md for the pull request.
#
#   tools/local_validate.sh [--steps "NAME ..." | --release] [--base REV] [--work DIR] [-j N] [--columns K]
#
# Without --steps: what a change of the library needs before it merges (docs/PERF_GATE.md), "meta asan ir
# p2996-ir asm compat". --release: every step (docs/RELEASING.md); to share it out over several machines,
# name each one's part with --steps. Steps that compare use --base (default: where HEAD left main).
#
#   meta        tools/check_repo.py
#   compat      tools/compat_corpus.sh: HEAD and the releases read what the others wrote
#   fuzz        test_v2_fuzz: 200,000 cases for each of two seeds, 20,000 with ASan and UBSan
#   diff        tools/validation_differential.sh: HEAD against the base; reflection against field lists;
#               exceptions on against off
#   ir          tools/perf_gate/perf_gate.py: instructions of the base and of HEAD, GCC 16
#   p2996-ir    the same with P2996 Clang
#   asm         tools/perf_gate/asm_equal.py, which reports whether the benchmark programs have the same
#               machine code, and type_size.py, the code size of one more message type; both compilers
#   demo, gameserver, trading   the programs of demo/, built with GCC 16 and run
#
# The other steps are columns: tools/native_targets.sh builds one configuration, runs all its tests and
# reads the wire corpus of the GCC 16 C++26 build. Up to K run at the same time (default 4).
#
#   gcc asan tsan p2996           C++26 reflection: GCC 16; with ASan and UBSan; with TSan; P2996 Clang
#   gcc16-c++20 gcc16-c++23 gcc16-c++26d p2996-c++20    field lists
#   gcc13-c++20 clang18-c++20     field lists, also as -asan (apt: g++-13 clang-18 libclang-rt-18-dev)
#   msvc-c++20 msvc-c++23 msvc-x86-c++20 clang-cl-c++20 MSVC under wine (tools/msvc-wine/fetch_msvc.py
#                                 /opt/msvc; apt: wine, for x86 wine32:i386, for clang-cl clang-19 lld-19)
#   mingw-c++20 mingw-i686-c++20  apt: g++-mingw-w64-x86-64-posix g++-mingw-w64-i686-posix, wine
#   armhf-c++20 s390x-c++20       apt: g++-arm-linux-gnueabihf g++-s390x-linux-gnu qemu-user-static
#   ndk29-c++20 ndk30-c++20 ndk-armv7-c++20             /opt/android-ndk-r29 and -r30, qemu-user-static
#   freebsd-c++20                 tools/freebsd_vm.py with /opt/freebsd15-sysroot (base.txz) and
#                                 /opt/freebsd/*.qcow2 (apt: qemu-system-x86 qemu-utils lld)
#
# GCC 16 runs in its Docker image, P2996 Clang in $P2996_ROOT (default /opt/p2996-toolchain). A step whose
# tools are missing fails. Exit status: 0 when every step passed; a warning of an instruction gate passes.
set -uo pipefail

REPO=$(git rev-parse --show-toplevel) && cd "$REPO" || exit 2
IMAGE=mirror.gcr.io/library/gcc@sha256:27470de79376e1033091a1f2cbfa805a10d790dcbd980389a07c4d6dc3606240
P2996_ROOT=${P2996_ROOT:-/opt/p2996-toolchain}
CACHE=${XBUFFER_VALIDATE_CACHE:-$HOME/.cache/xbuffer-validate}
MERGE_STEPS="meta asan ir p2996-ir asm compat"
PLAIN_STEPS="meta compat fuzz diff ir p2996-ir asm demo gameserver trading"
COLUMNS_ALL="gcc asan tsan p2996 gcc16-c++20 gcc16-c++23 gcc16-c++26d p2996-c++20
    gcc13-c++20 gcc13-c++20-asan clang18-c++20 clang18-c++20-asan
    msvc-c++20 msvc-c++23 msvc-x86-c++20 clang-cl-c++20 mingw-c++20 mingw-i686-c++20
    armhf-c++20 s390x-c++20 ndk29-c++20 ndk30-c++20 ndk-armv7-c++20 freebsd-c++20"

STEPS=$MERGE_STEPS BASE='' WORK='' JOBS=$(nproc) PARALLEL=4
while (( $# )); do
    case $1 in
        --steps) STEPS=${2//,/ }; shift 2 ;;
        --release) STEPS="$PLAIN_STEPS $COLUMNS_ALL"; shift ;;
        --base) BASE=$2; shift 2 ;;
        --work) WORK=$2; shift 2 ;;
        -j) JOBS=$2; shift 2 ;;
        --columns) PARALLEL=$2; shift 2 ;;
        *) awk 'NR > 1 { if (!/^#/) exit; print }' "$0" >&2; exit 2 ;;
    esac
done
for s in $STEPS; do
    [[ " $PLAIN_STEPS "$COLUMNS_ALL" " =~ [[:space:]]"$s"[[:space:]] ]] || { echo "unknown step: $s" >&2; exit 2; }
done
chosen() { [[ " $STEPS " =~ [[:space:]]"$1"[[:space:]] ]]; }
HEAD=$(git rev-parse HEAD)
if [[ -z $BASE ]]; then git fetch -q origin main; BASE=$(git merge-base HEAD origin/main) || exit 2; fi
BASE=$(git rev-parse "$BASE^{commit}") || exit 2
WORK=${WORK:-$HOME/xbuffer-validate-${HEAD:0:7}}
rm -rf "$WORK/results"
mkdir -p "$WORK/logs" "$WORK/results" "$CACHE"
WORK=$(cd "$WORK" && pwd)

# ---------------------------------------------------------------- tools

# A CMake that knows C++26, for this host and inside the image.
CMAKE=cmake-4.2.3-linux-x86_64
if [[ ! -x $CACHE/$CMAKE/bin/cmake ]]; then
    curl -fsSL -o "$CACHE/$CMAKE.tar.gz" "https://github.com/Kitware/CMake/releases/download/v4.2.3/$CMAKE.tar.gz" &&
        echo "5bb505d5e0cca0480a330f7f27ccf52c2b8b5214c5bba97df08899f5ef650c23  $CACHE/$CMAKE.tar.gz" | sha256sum -c --quiet &&
        tar -xzf "$CACHE/$CMAKE.tar.gz" -C "$CACHE" || exit 2
fi
export PATH="$CACHE/$CMAKE/bin:$PATH" WINEDEBUG=-all
export ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1

in_gcc() {   # COMMAND: in the GCC 16 image, with the directories at their own paths
    docker run --rm -v "$REPO:$REPO" -v "$WORK:$WORK" -v "$CACHE:$CACHE" -w "$REPO" -e PATH="$CACHE/$CMAKE/bin:/usr/local/bin:/usr/bin:/bin" \
        -e ASAN_OPTIONS -e UBSAN_OPTIONS -e TSAN_OPTIONS "$IMAGE" bash -c "$1"
}
program() { find "$WORK/$1/bin" -name "$2" -type f 2>/dev/null | head -n 1; }
target() {   # COLUMN PROGRAM: builds one test program of a GCC 16 column unless it is there, prints its path
    [[ -n $(program "$1" "$2") ]] ||
        in_gcc "cmake -S . -B '$WORK/$1' -DCMAKE_CXX_COMPILER=g++ $(cmake_flags "$1") && cmake --build '$WORK/$1' --target $2 --parallel $JOBS" >&2 || return 1
    program "$1" "$2"
}
cmake_flags() {   # COLUMN: its build type and sanitizers, quoted for a shell
    local type=Release san=''
    case $1 in
        asan|*-asan) type=Debug san="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" ;;
        tsan) type=RelWithDebInfo san=-fsanitize=thread ;;
    esac
    echo "-DCMAKE_BUILD_TYPE=$type '-DCMAKE_CXX_FLAGS=$san'"
}

# ---------------------------------------------------------------- steps
# Each prints what it found on its last line, which REPORT.md shows.

step_meta() { tools/check_repo.py; }

step_compat() {
    git fetch -q --tags origin
    tools/compat_corpus.sh --work "$WORK/compat" -j "$JOBS"
}

step_fuzz() {
    local release asan
    release=$(target gcc test_v2_fuzz) && asan=$(target asan test_v2_fuzz) || return 1
    in_gcc "'$release' 200000 1 & a=\$!; '$release' 200000 2 & b=\$!; '$asan' 20000 7 & c=\$!; wait \$a && wait \$b && wait \$c" &&
        echo "420000 cases, no inconsistency"
}

step_diff() {
    local cases='200000 1 2' scrub='-DXBUFFER_SCRUB_POPPED=1 -DXBUFFER_SCRUB_ERASED=1' reflection='-std=c++26 -freflection'
    rm -rf "$WORK/base" && mkdir "$WORK/base" && git archive "$BASE" | tar -x -C "$WORK/base" || return 1
    # Reflection against field lists: with scrubbing, because without it a vacated slot keeps whatever bytes
    # the optimizer left there.
    in_gcc "set -e; diff=tools/validation_differential.sh
        XBUFFER_DIFF_OUT='$WORK/diff/base' \$diff '$WORK/base' . $cases
        export XBUFFER_DIFF_SAME_INPUTS=1
        XBUFFER_DIFF_OUT='$WORK/diff/fields' XBUFFER_DIFF_BASE_FLAGS='$reflection $scrub' XBUFFER_DIFF_FLAGS='-std=c++20 $scrub' \$diff . . $cases
        XBUFFER_DIFF_OUT='$WORK/diff/exceptions' XBUFFER_DIFF_BASE_FLAGS='$reflection -fno-exceptions' \$diff . . $cases" &&
        echo "base and HEAD, reflection and field lists, exceptions on and off: identical outcomes"
}

# The benchmark programs of the base and of HEAD, once per compiler.
CEREAL=$CACHE/cereal
gate_cxx() { if [[ $1 == gcc16 ]]; then echo "$WORK/g++"; else echo "$P2996_ROOT/bin/clang++"; fi; }
gate_build() {
    local work="$WORK/ir-$1" static=''
    [[ -f $work/build-$1.json ]] && return
    if [[ ! -d $CEREAL/include ]]; then
        git clone -q https://github.com/USCiLab/cereal.git "$CEREAL" &&
            git -C "$CEREAL" checkout -q ebef1e929807629befafbb2918ea1a08c7194554 || return 1
    fi
    mkdir -p "$CACHE/include" && cp -r /usr/include/valgrind "$CACHE/include/" || return 1
    if [[ $1 == gcc16 ]]; then
        static=-static
        printf '#!/bin/sh\nexec docker run --rm -i -v "%s:%s" -v "%s:%s" -v "%s:%s" -w "$PWD" %s g++ "$@"\n' \
            "$REPO" "$REPO" "$WORK" "$WORK" "$CACHE" "$CACHE" "$IMAGE" > "$WORK/g++"
        chmod +x "$WORK/g++"
    fi
    rm -rf "$work"
    tools/perf_gate/perf_gate.py prepare --work "$work" --repo "$REPO" --base "$BASE" --head "$HEAD" &&
        (cd "$work" && P2996_ROOT=$P2996_ROOT "$REPO/tools/perf_gate/perf_gate.py" build --work "$work" --compiler "$1" \
            --cxx "$(gate_cxx "$1")" --cereal "$CEREAL/include" --extra-flags "$static -isystem $CACHE/include" --jobs "$JOBS")
}
gate() {
    local work="$WORK/ir-$1" rc
    gate_build "$1" && tools/perf_gate/perf_gate.py measure --work "$work" --compiler "$1" --jobs "$JOBS" || return 1
    rm -f "$WORK/ir-$1.md"
    tools/perf_gate/perf_gate.py compare --work "$work" --compiler "$1" --summary "$WORK/ir-$1.md" --json "$work/gate.json"
    rc=$?
    python3 -c 'import json, sys; print("verdict:", json.load(open(sys.argv[1]))["verdict"])' "$work/gate.json"
    return $rc
}
step_ir() { gate gcc16; }
step_p2996-ir() { gate p2996; }

step_asm() {
    local c rc=0
    for c in gcc16 p2996; do
        gate_build $c || return 1
        tools/perf_gate/asm_equal.py gate --work "$WORK/ir-$c" --compiler $c --summary "$WORK/asm-$c.md" --json "$WORK/asm-$c.json"
        (( $? == 2 )) && rc=1
        tools/perf_gate/type_size.py --compiler $c --cxx "$(gate_cxx $c)" --work "$WORK/ir-$c/size" || rc=1
    done
    python3 -c 'import json, sys; print("machine code", ", ".join(json.load(open(f))["verdict"] for f in sys.argv[1:]))' "$WORK"/asm-*.json
    return $rc
}

demo_build() {   # NAME CMAKE_FLAGS TARGETS
    in_gcc "cmake -S . -B '$WORK/$1' -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ -DXBUFFER_BUILD_TESTS=ON -DXBUFFER_BUILD_TOOLS=OFF -DXBUFFER_BUILD_EXAMPLES=OFF $2 &&
        cmake --build '$WORK/$1' --parallel $JOBS --target $3"
}

step_demo() {
    local zstd="$CACHE/zstd-1.5.7.tar.gz"
    [[ -f $zstd ]] || curl -fsSL -o "$zstd" https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz || return 1
    demo_build demo "-DXBUFFER_BUILD_DEMOS=ON -DMAPDEMO_ZSTD_URL=$zstd" "mapdemo_a mapdemo_b mapdemo_client mapdemo_client_v1 mapdemo_selftest" &&
        in_gcc "MAPDEMO_CLIENT2='$WORK/demo/bin/Release/mapdemo_client_v1' demo/mapstate/tools/run_all_tiers.sh '$WORK/demo/bin/Release' '$WORK/demo-results'"
}

# The host's Redis with its libraries, for the image, which has none.
redis_bundle() {
    local dir=$1 name path
    mkdir -p "$dir/bin" "$dir/lib"
    for name in redis-server redis-cli; do
        path=$(command -v $name) || { echo "no $name (apt: redis-server)"; return 1; }
        cp -L "$path" $(ldd "$path" | awk '$3 ~ /^\// && $3 !~ /\/(libc|libm|libpthread|libdl|librt)\.so/ { print $3 }') "$dir/lib/"
        printf '#!/bin/sh\nexec env LD_LIBRARY_PATH="%s/lib" "%s/lib/%s" "$@"\n' "$dir" "$dir" $name > "$dir/bin/$name"
        chmod +x "$dir/bin/$name"
    done
}

step_gameserver() {
    local redis="$CACHE/redis"
    [[ -x $redis/bin/redis-cli ]] || redis_bundle "$redis" || return 1
    demo_build gameserver "-DXBUFFER_BUILD_GAMESERVER_DEMO=ON -DGS_REDIS_SERVER=$redis/bin/redis-server -DGS_REDIS_CLI=$redis/bin/redis-cli" \
        "gs_logic gs_logic_v1 gs_gateway gs_bot gs_unit_tests gs_client gs_client_noexc gs_client_tests gs_client_tests_noexc" &&
        in_gcc "PATH='$redis/bin':\$PATH ctest --test-dir '$WORK/gameserver' -L demo --output-on-failure --timeout 1800"
}

step_trading() {
    demo_build trading -DXBUFFER_BUILD_TRADING_DEMO=ON "td_gateway td_state td_state_v2 td_strategy td_risk td_replay" &&
        in_gcc "ctest --test-dir '$WORK/trading' -L demo -V --timeout 600"
}

# ---------------------------------------------------------------- columns

column() {   # NAME: its build is $WORK/NAME
    local s=$1 std=${1##*c++} libcxx=-stdlib=libc++ flags
    [[ $s == *c++* ]] && std=${std:0:2} || std=26
    eval "flags=($(cmake_flags "$s"))"
    native() { tools/native_targets.sh "$1" --std $std --build "$WORK/$s" --ref "$WORK/corpus" -j $COLUMN_JOBS "${@:2}"; }
    gcc16() { in_gcc "tools/native_targets.sh host --std $std --build '$WORK/$s' --ref '$WORK/corpus' -j $COLUMN_JOBS -DCMAKE_CXX_COMPILER=g++ $(cmake_flags "$s") $*"; }
    case $s in
        gcc16-c++26d) gcc16 -DXBUFFER_SCHEMA_BACKEND=describe ;;
        gcc|asan|tsan|gcc16-*) gcc16 ;;
        p2996*)
            native host "-DCMAKE_CXX_COMPILER=$P2996_ROOT/bin/clang++" "-DCMAKE_CXX_FLAGS=$libcxx" \
                "-DCMAKE_EXE_LINKER_FLAGS=$libcxx -Wl,-rpath,$P2996_ROOT/lib/x86_64-unknown-linux-gnu" ;;
        gcc13-*) native host -DCMAKE_CXX_COMPILER=g++-13 "${flags[@]}" ;;
        clang18-*) native host -DCMAKE_CXX_COMPILER=clang++-18 "${flags[@]}" ;;
        msvc-x86-*) native msvc-wine-x86 ;;
        msvc-*) native msvc-wine-x86_64 ;;
        clang-cl-*) native clang-cl-x86_64 ;;
        mingw-i686-*) native mingw-w64-i686 ;;
        mingw-*) native mingw-w64-x86_64 ;;
        armhf-*) native linux-armhf ;;
        s390x-*) native linux-s390x ;;
        ndk29-*) ANDROID_NDK=/opt/android-ndk-r29 native android-arm64 ;;
        ndk30-*) ANDROID_NDK=/opt/android-ndk-r30 native android-arm64 ;;
        ndk-armv7-*) ANDROID_NDK=/opt/android-ndk-r29 native android-armv7 ;;
        freebsd-*)
            local vm=(--state "$WORK/freebsd-vm") rc=1
            tools/freebsd_vm.py start "${vm[@]}" --image /opt/freebsd/*.qcow2 --share "$REPO" --share "$WORK" --cpus "$COLUMN_JOBS" &&
                { XBUFFER_FREEBSD_RUNNER="$REPO/tools/freebsd_vm.py run ${vm[*]} --" native freebsd-x86_64; rc=$?; }
            tools/freebsd_vm.py stop "${vm[@]}" > /dev/null
            return $rc ;;
    esac
}

corpus() {
    local writer
    rm -rf "$WORK/corpus"
    writer=$(target gcc test_cross_compiler_wire) && in_gcc "'$writer' --write '$WORK/corpus'"
}

# ---------------------------------------------------------------- run

run() {   # NAME COMMAND...
    local name=$1 start=$SECONDS result=pass
    "${@:2}" > "$WORK/logs/$name.log" 2>&1 || result=FAIL
    printf '| %s | %s | %d | %s |\n' "$name" $result $(( (SECONDS - start + 30) / 60 )) \
        "$(tail -n 1 "$WORK/logs/$name.log" | cut -c 1-300)" | tee "$WORK/results/$name" >&2
}
columns=()
for s in $COLUMNS_ALL; do chosen "$s" && columns+=("$s"); done
needs_image=0 needs_typelayout=0
for s in $STEPS; do
    case $s in meta|compat|p2996-ir) ;; *) needs_image=1 ;; esac
    case $s in gcc|asan|tsan|p2996|*-c++26) needs_typelayout=1 ;; esac
done
if (( needs_typelayout )); then git submodule update -q --init --depth 1 external/typelayout || exit 2; fi
if (( needs_image )); then
    docker info > /dev/null 2>&1 || { (nohup dockerd > /tmp/dockerd.log 2>&1 &); timeout 60 sh -c 'until docker info; do sleep 1; done' > /dev/null 2>&1; }
    docker image inspect "$IMAGE" > /dev/null 2>&1 || docker pull -q "$IMAGE" || exit 2
fi
for s in meta compat; do chosen $s && run $s "step_$s"; done
if (( ${#columns[@]} )); then
    (( PARALLEL > ${#columns[@]} )) && PARALLEL=${#columns[@]}
    COLUMN_JOBS=$(( JOBS / PARALLEL > 0 ? JOBS / PARALLEL : 1 ))
    corpus > "$WORK/logs/corpus.log" 2>&1 || { tail "$WORK/logs/corpus.log"; exit 1; }
    for s in "${columns[@]}"; do
        while (( $(jobs -rp | wc -l) >= PARALLEL )); do wait -n; done
        run "$s" column "$s" &
    done
    wait
fi
for s in $PLAIN_STEPS; do case $s in meta|compat) ;; *) chosen "$s" && run "$s" "step_$s" ;; esac; done

{
    echo "\`tools/local_validate.sh\` on ${HEAD:0:12}$(git diff --quiet HEAD || echo ' with uncommitted changes'), base ${BASE:0:12}"
    printf '\n| Step | Result | Minutes | Detail |\n| --- | --- | --- | --- |\n'
    for s in $PLAIN_STEPS $COLUMNS_ALL; do cat "$WORK/results/$s" 2> /dev/null; done
    for f in "$WORK"/asm-*.md "$WORK"/ir-*.md; do
        [[ -f $f ]] && printf '\n<details><summary>%s</summary>\n\n%s\n\n</details>\n' "$(basename "$f" .md)" "$(cat "$f")"
    done
} > "$WORK/REPORT.md"
cat "$WORK/REPORT.md"
echo "$WORK/REPORT.md, logs in $WORK/logs" >&2
! grep -q '| FAIL |' "$WORK"/results/*
