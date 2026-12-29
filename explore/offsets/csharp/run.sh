#!/bin/sh
# run.sh DIR [CORES]: builds both native libraries and the benchmark below DIR and runs it on two cores.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$here/../../..
mkdir -p "$1/lib"
cmake -S "$root/csharp/native" -B "$1/core" -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$1/core" --parallel > /dev/null
find "$1/core" -name 'libxbuffer_core.so' -exec cp {} "$1/lib" \;
g++ -std=c++20 -O3 -DNDEBUG -mavx -shared -fPIC -fvisibility=hidden -Wno-invalid-offsetof "$here/native.cpp" \
    -o "$1/lib/liboffsets_native.so"
dotnet build "$here/Bench.csproj" -c Release "-p:NativeDirectory=$1/lib" -o "$1/bench" -v quiet -nologo
taskset -c "${2:-2,3}" dotnet "$1/bench/Bench.dll"
