# 32-bit x86 Linux with the host's GCC (g++-13-multilib), C++20 or C++23. The programs run on the host.
#
#   cmake -S . -B build/i386 -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-i386.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i386)
find_program(XBUFFER_I386_CXX NAMES g++-13 g++ REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_I386_CXX}")
# 64-bit integers and double at multiples of 8, as everywhere else: without the option they are at multiples of 4 in a record.
# SSE2: the extra precision of x87 changes float results.
set(CMAKE_CXX_FLAGS_INIT "-m32 -malign-double -msse2 -mfpmath=sse")
