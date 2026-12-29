#!/usr/bin/env bash
# Compiles both benchmarks into OUT: build.sh OUT DEPS. DEPS has the checkouts of zpp_bits and cista; the other rivals are
# installed, or in DEPS/installed where run.sh NATIVE=1 puts them. Env: CXX.
set -euo pipefail
OUT=$1 DEPS=$2 CXX=${CXX:-g++}
SRC=$(cd "$(dirname "$0")/../.." && pwd); SCHEMA=$SRC/bench/cppcon2024/schema
FLAGS="-std=c++23 -O3 -DNDEBUG -w -I$SRC/include -I$OUT/gen -isystem $DEPS/zpp_bits -isystem $DEPS/cista/include"
LIBS="-lprotobuf -lcapnp -lkj -lzstd -pthread"
if [[ -d $DEPS/installed ]]; then
  export PATH=$DEPS/installed/bin:$PATH
  FLAGS="$FLAGS -isystem $DEPS/installed/include"; LIBS="-L$DEPS/installed/lib $LIBS"
fi
mkdir -p "$OUT/gen" && cd "$OUT/gen"
flatc --cpp -o . "$SCHEMA"/character.fbs "$SCHEMA"/rich_character.fbs
cp "$SCHEMA"/*.capnp . && capnp compile -oc++ character.capnp rich_character.capnp
protoc --proto_path="$SCHEMA" --cpp_out=. "$SCHEMA"/character.proto "$SCHEMA"/rich_character.proto
$CXX $FLAGS "$SRC/bench/cppcon2024/complexity_bench.cpp" character.capnp.c++ character.pb.cc \
  rich_character.capnp.c++ rich_character.pb.cc -o "$OUT/complexity_bench" $LIBS &
$CXX $FLAGS "$SRC/bench/cppcon2024/cppcon2024_bench.cpp" character.capnp.c++ character.pb.cc -o "$OUT/cppcon2024_bench" $LIBS
wait $!
{ $CXX --version | head -1
  if [[ -d $DEPS/installed ]]; then echo "protobuf 3.21.12, capnproto 1.1.0, flatbuffers 23.5.26, msgpack-cxx 7.0.0, zstd 1.5.7, from source"
  else dpkg-query -W libprotobuf-dev libcapnp-dev libflatbuffers-dev libmsgpack-cxx-dev libzstd-dev; fi; } > "$OUT/toolchain.txt"
