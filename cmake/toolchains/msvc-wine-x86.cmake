# 32-bit Windows: msvc-wine-x86_64.cmake with the x64-hosted compiler for x86 and the x86 libraries. wine needs its
# 32-bit part (wine32).
#
#   cmake -S . -B build/msvc-x86 -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/msvc-wine-x86.cmake
set(CMAKE_SYSTEM_PROCESSOR X86)
set(XBUFFER_MSVC_LAUNCHERS "${CMAKE_CURRENT_LIST_DIR}/../../tools/msvc-wine/x86")
# 4 GiB of address space instead of 2: tests reserve a few hundred MiB for a pinned buffer.
set(CMAKE_EXE_LINKER_FLAGS_INIT "/LARGEADDRESSAWARE")
include("${CMAKE_CURRENT_LIST_DIR}/msvc-wine-x86_64.cmake")
