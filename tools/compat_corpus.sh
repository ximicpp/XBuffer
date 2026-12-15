#!/usr/bin/env bash
# Cross-version corpus check (tests/compat/README.md, docs/RELEASING.md section 3).
#
# Builds tests/compat/compat_corpus.cpp of the working tree against the headers
# of the working tree ("head") and of every release whose corpus is frozen in
# tests/compat/corpus, then:
#   - each build runs its self-test and writes its corpus;
#   - each release's fresh corpus holds every entry of its frozen corpus with
#     the same bytes and digests (the frozen file is what that release writes);
#   - every build reads every corpus: head's, and each release's frozen and
#     fresh one. So head reads what each release wrote and each release reads
#     what head writes, and the releases read each other.
#
#   tools/compat_corpus.sh [--work DIR] [--releases "v2.0.0 v2.1.0 ..."] [-j N]
#   tools/compat_corpus.sh --freeze vX.Y.Z [--work DIR]
#
# --releases: the releases to build (default: every tests/compat/corpus/*.xcorpus);
# their tags must be present (git fetch --tags), except the working tree's own
# version in a release PR, which head stands for.
# --freeze vX.Y.Z writes tests/compat/corpus/vX.Y.Z.xcorpus, from the tag when it
# exists, otherwise from the working tree when XBUFFER_VERSION is X.Y.Z (a
# release PR freezes the corpus of its own version), and reads it back.
# Compiler: $CXX (default g++) -std=c++20 -O1 $COMPAT_CXXFLAGS; the C++20 field
# lists, so any supported compiler. Writes REPORT.md (rows: the corpus, columns:
# the build that read it) and logs/ in the work directory (default
# build/compat-corpus). Exit status 0 when every build, comparison and read passed.
set -uo pipefail

REPO=$(git rev-parse --show-toplevel) || exit 2
cd "$REPO"
WORK=build/compat-corpus
RELEASES=""
FREEZE=""
JOBS=$(nproc)
while [[ $# -gt 0 ]]; do
    case "$1" in
        --work) WORK=$2; shift 2 ;;
        --releases) RELEASES=$2; shift 2 ;;
        --freeze) FREEZE=$2; shift 2 ;;
        -j) JOBS=$2; shift 2 ;;
        -h|--help) awk 'NR == 1 { next } /^#/ { print; next } { exit }' "$0"; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done
CXX=${CXX:-g++}
read -r -a FLAGS <<< "${COMPAT_CXXFLAGS:-}"
SRC=$REPO/tests/compat/compat_corpus.cpp
FROZEN=$REPO/tests/compat/corpus
mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
rm -rf "$WORK/src" "$WORK/bin" "$WORK/corpus" "$WORK/logs"
mkdir -p "$WORK/src" "$WORK/bin" "$WORK/corpus" "$WORK/logs"

log() { printf '[compat_corpus %s] %s\n' "$(date -u +%H:%M:%S)" "$*" >&2; }

# build <name> <headers directory>: bin/<name>, logs/build-<name>.log
build() {
    "$CXX" -std=c++20 -O1 ${FLAGS[@]+"${FLAGS[@]}"} -I"$2" "$SRC" -o "$WORK/bin/$1" > "$WORK/logs/build-$1.log" 2>&1
}
# extract <tag>: the tag's tree in src/<tag>
extract() {
    mkdir -p "$WORK/src/$1" && git archive "$1" | tar -x -C "$WORK/src/$1"
}
has_tag() { git rev-parse -q --verify "refs/tags/$1" > /dev/null; }

if [[ -n $FREEZE ]]; then
    [[ $FREEZE =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "--freeze takes a release tag such as v2.2.0" >&2; exit 2; }
    version=${FREEZE#v}
    if has_tag "$FREEZE"; then
        extract "$FREEZE" && build "$FREEZE" "$WORK/src/$FREEZE" || { cat "$WORK/logs/build-$FREEZE.log" >&2; exit 1; }
        bin=$WORK/bin/$FREEZE
    elif [[ $(tr -d '[:space:]' < XBUFFER_VERSION) == "$version" ]]; then
        build head "$REPO" || { cat "$WORK/logs/build-head.log" >&2; exit 1; }
        bin=$WORK/bin/head
    else
        echo "no tag $FREEZE and XBUFFER_VERSION is not $version" >&2
        exit 2
    fi
    [[ $("$bin" --version) == "$version" ]] || { echo "the build sees XBuffer $("$bin" --version), not $version" >&2; exit 1; }
    "$bin" || exit 1
    mkdir -p "$FROZEN"
    "$bin" --write "$FROZEN/$FREEZE.xcorpus" && "$bin" --read "$FROZEN/$FREEZE.xcorpus" || exit 1
    log "froze tests/compat/corpus/$FREEZE.xcorpus"
    exit 0
fi

if [[ -z $RELEASES ]]; then
    for f in "$FROZEN"/*.xcorpus; do [[ -e $f ]] && RELEASES="$RELEASES $(basename "$f" .xcorpus)"; done
fi
read -r -a releases <<< "$RELEASES"
(( ${#releases[@]} )) || { echo "no frozen corpus in tests/compat/corpus and no --releases" >&2; exit 2; }
# A release without a tag is allowed only when it is the working tree's own
# version (a release PR that froze its corpus before tagging): head builds it.
head_release=""
tagged=()
for r in "${releases[@]}"; do
    if has_tag "$r"; then
        tagged+=("$r")
    elif [[ $r == "v$(tr -d '[:space:]' < XBUFFER_VERSION)" ]]; then
        head_release=$r
    else
        echo "no tag $r here: git fetch origin --tags" >&2; exit 2
    fi
done

# Builds, at most JOBS at a time.
builds=(head ${tagged[@]+"${tagged[@]}"})
log "building ${builds[*]} with $("$CXX" --version | head -n 1)"
running=0
for b in "${builds[@]}"; do
    if (( running >= JOBS )); then wait -n; running=$((running - 1)); fi
    if [[ $b == head ]]; then
        ( build head "$REPO"; echo $? > "$WORK/logs/build-head.rc" ) &
    else
        ( extract "$b" && build "$b" "$WORK/src/$b"; echo $? > "$WORK/logs/build-$b.rc" ) &
    fi
    running=$((running + 1))
done
wait

status=0
declare -A built
rows=()
for b in "${builds[@]}"; do
    rc=1
    [[ -f $WORK/logs/build-$b.rc ]] && rc=$(cat "$WORK/logs/build-$b.rc")
    if (( rc != 0 )); then
        built[$b]=0; status=1
        rows+=("| build $b | **FAILED** (logs/build-$b.log) |")
        continue
    fi
    seen=$("$WORK/bin/$b" --version)
    if [[ $b != head && $seen != "${b#v}" ]]; then
        built[$b]=0; status=1
        rows+=("| build $b | **FAILED**: it sees XBuffer $seen |")
        continue
    fi
    built[$b]=1
    rows+=("| build $b | XBuffer $seen |")
done

# Self-tests and corpora.
corpora=()
for b in "${builds[@]}"; do
    (( built[$b] )) || continue
    name=$b; [[ $b != head ]] && name="$b fresh"
    out=$WORK/corpus/$b.xcorpus
    if "$WORK/bin/$b" > "$WORK/logs/self-$b.log" 2>&1 && "$WORK/bin/$b" --write "$out" >> "$WORK/logs/self-$b.log" 2>&1; then
        rows+=("| self-test $b, write | passed |")
        corpora+=("$name=$out")
    else
        rows+=("| self-test $b, write | **FAILED** (logs/self-$b.log) |"); status=1
    fi
done
for r in "${releases[@]}"; do
    corpora+=("$r frozen=$FROZEN/$r.xcorpus")
    b=$r fresh="$r fresh corpus"
    [[ $r == "$head_release" ]] && b=head fresh="head corpus"
    (( built[$b] )) || continue
    if [[ -f $WORK/corpus/$b.xcorpus ]] &&
       "$WORK/bin/$b" --compare "$FROZEN/$r.xcorpus" "$WORK/corpus/$b.xcorpus" > "$WORK/logs/compare-$r.log" 2>&1; then
        rows+=("| $r frozen corpus = $fresh | passed |")
    else
        rows+=("| $r frozen corpus = $fresh | **FAILED** (logs/compare-$r.log) |"); status=1
    fi
done

# Every build reads every corpus.
reads=0 failed=0
header="| corpus |"
rule="| --- |"
for b in "${builds[@]}"; do header="$header read by $b |"; rule="$rule --- |"; done
matrix=("$header" "$rule")
for c in "${corpora[@]}"; do
    name=${c%%=*} file=${c#*=}
    line="| $name |"
    for b in "${builds[@]}"; do
        if (( ! built[$b] )); then line="$line - |"; continue; fi
        tag=${name// /-}
        reads=$((reads + 1))
        if "$WORK/bin/$b" --read "$file" > "$WORK/logs/read-$tag-by-$b.log" 2>&1; then
            line="$line ok |"
        else
            line="$line **FAIL** |"; failed=$((failed + 1)); status=1
        fi
    done
    matrix+=("$line")
done

{
    echo "### Cross-version corpus (tools/compat_corpus.sh)"
    echo
    echo "head \`$(git rev-parse --short=12 HEAD)\`, releases ${releases[*]}, \`$("$CXX" --version | head -n 1)\`"
    echo
    echo "| Check | Result |"
    echo "| --- | --- |"
    printf '%s\n' "${rows[@]}"
    echo
    printf '%s\n' "${matrix[@]}"
} > "$WORK/REPORT.md"
cat "$WORK/REPORT.md"
echo "compat corpus: ${#builds[@]} builds (${builds[*]}), $reads reads, $failed failed"
exit $status
