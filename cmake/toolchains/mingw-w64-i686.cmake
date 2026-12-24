# 32-bit Windows: as mingw-w64-x86_64.cmake, C++20 or C++23. wine needs its 32-bit part (Debian and Ubuntu:
# wine32:i386, then a new prefix).
#
#   cmake -S . -B build/mingw-i686 -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-i686.cmake
set(CMAKE_SYSTEM_PROCESSOR X86)
set(XBUFFER_MINGW_TRIPLE i686-w64-mingw32)
# SSE2: the extra precision of x87 changes float results.
set(CMAKE_CXX_FLAGS_INIT "-msse2 -mfpmath=sse")
# 4 GiB of address space instead of 2: tests reserve a few hundred MiB for a pinned buffer.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--large-address-aware")
include("${CMAKE_CURRENT_LIST_DIR}/mingw-w64-x86_64.cmake")
