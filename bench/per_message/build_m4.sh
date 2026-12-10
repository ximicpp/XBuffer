#!/usr/bin/env bash
# Build the timing binaries on macOS (Apple silicon, Apple clang, Homebrew packages).
#   bench/per_message/build_m4.sh <out-dir>
# Needs Xcode command line tools, git, and from Homebrew: protobuf capnp flatbuffers msgpack-cxx
# zstd pkgconf. The other libraries come from Homebrew at whatever version is current there
# (results/<date>/README.md records the versions of a run); zpp_bits, cista and cereal are the same
# pinned commits as on x86-64. Writes <out-dir>/work/bin/{complexity_bench,slg_bench_all,toolchain.txt}.
set -euo pipefail
OUT=$(mkdir -p "${1:?usage: build_m4.sh <out-dir>}" && cd "$1" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
DEPS=$OUT/work/deps; BIN=$OUT/work/bin; GEN=$BIN/gen
CXX=${CXX:-clang++}; FLAGS="-std=c++23 -O3 -DNDEBUG"
mkdir -p "$DEPS" "$GEN"
while read -r name url commit; do
    [[ -d "$DEPS/$name/.git" ]] || git clone -q "$url" "$DEPS/$name"
    git -C "$DEPS/$name" checkout -q "$commit"
done <<'DEPS'
zpp_bits https://github.com/eyalz800/zpp_bits 4a57ecd68a481c2cd6e7ee94aaf83282a735fded
cista https://github.com/felixguendling/cista 015b94e66c4c0d7c1ef29742383a024c84fbbba1
cereal https://github.com/USCiLab/cereal ebef1e929807629befafbb2918ea1a08c7194554
DEPS
cd "$GEN"
CC=$SRC/bench/cppcon2024/schema; SLG=$SRC/bench/slg
protoc --cpp_out=. -I "$SLG/schema" "$SLG/schema/slg.proto"
flatc --cpp -o . "$SLG/schema/slg.fbs"
flatc --cpp -o . "$CC/character.fbs"
flatc --cpp -o . "$CC/rich_character.fbs"
cp "$CC/character.capnp" "$CC/rich_character.capnp" .
capnp compile -oc++ character.capnp
capnp compile -oc++ rich_character.capnp
protoc --proto_path="$CC" --cpp_out=. "$CC/character.proto"
protoc --proto_path="$CC" --cpp_out=. "$CC/rich_character.proto"
# Homebrew's msgpack-cxx is header-only and ships no pkg-config file.
PKG_CFLAGS="$(pkg-config --cflags protobuf capnp flatbuffers libzstd) -isystem $(brew --prefix msgpack-cxx)/include"
THIRD="-isystem $DEPS/zpp_bits -isystem $DEPS/cista/include -isystem $DEPS/cereal/include"
# shellcheck disable=SC2086
$CXX $FLAGS -I"$SRC" -I"$GEN" $THIRD $PKG_CFLAGS "$SRC/bench/cppcon2024/complexity_bench.cpp" \
    character.capnp.c++ character.pb.cc rich_character.capnp.c++ rich_character.pb.cc \
    -o "$BIN/complexity_bench" $(pkg-config --libs protobuf capnp libzstd) &
cc=$!
# shellcheck disable=SC2086
$CXX $FLAGS -DSLG_WITH_XBUFFER=1 -DSLG_WITH_ZPP_BITS=1 -DSLG_WITH_CISTA=1 -DSLG_WITH_PROTOBUF=1 \
    -DSLG_WITH_FLATBUFFERS=1 -DSLG_WITH_CEREAL=1 -I"$SRC" -I"$SLG/include" -I"$SLG/adapters" -I"$SLG/bench" \
    -I"$GEN" $THIRD $PKG_CFLAGS "$SLG/bench/slg_bench.cpp" slg.pb.cc \
    -o "$BIN/slg_bench_all" $(pkg-config --libs protobuf) &
slg=$!
wait $cc; wait $slg
{ sw_vers | tr '\n' ' '; echo; sysctl -n machdep.cpu.brand_string; $CXX --version | head -1; echo "flags $FLAGS"
  for p in protobuf capnp flatbuffers libzstd; do echo "$p $(pkg-config --modversion $p)"; done
  echo "msgpack-cxx $(brew list --versions msgpack-cxx | cut -d' ' -f2)"
  for name in zpp_bits cista cereal; do echo "$name $(git -C "$DEPS/$name" rev-parse HEAD)"; done
  echo "source $(git -C "$SRC" rev-parse HEAD)$(git -C "$SRC" diff --quiet HEAD -- . || echo ' (modified)')"
} > "$BIN/toolchain.txt"
cat "$BIN/toolchain.txt"
