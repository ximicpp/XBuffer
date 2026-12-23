# Windows x86 (32-bit) build on Linux with the real MSVC compiler (the
# x64-hosted cl.exe, link.exe and lib.exe for the x86 target) running under
# wine, through tools/msvc-wine/x86 (the launchers of msvc-wine-x86_64.cmake,
# with the x86 compiler and libraries). The static CRT (/MT) is linked, so CTest
# runs the programs through wine (32-bit: wine32) without any MSVC runtime DLL.
# A 32-bit little-endian host needs no switch (docs/BUILD_AND_PLATFORMS.md,
# 32-bit hosts); MSVC x86 aligns 8-byte members to 8 and uses SSE2.
#
#   cmake -S . -B build/msvc-x86 -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/msvc-wine-x86.cmake
#
# $XBUFFER_MSVC_ROOT (default /opt/msvc) holds VC/Tools/MSVC/<version> with
# bin/Hostx64/x86 and lib/x86, and Windows Kits/10 with the x86 libraries
# (tools/msvc-wine/fetch_msvc.py fetches both targets); the newest version of
# each is used.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR X86)
set(CMAKE_SYSTEM_VERSION 10.0)

get_filename_component(XBUFFER_MSVC_WINE "${CMAKE_CURRENT_LIST_DIR}/../../tools/msvc-wine/x86" ABSOLUTE)
set(CMAKE_C_COMPILER "${XBUFFER_MSVC_WINE}/cl")
set(CMAKE_CXX_COMPILER "${XBUFFER_MSVC_WINE}/cl")
set(CMAKE_LINKER "${XBUFFER_MSVC_WINE}/link")
set(CMAKE_AR "${XBUFFER_MSVC_WINE}/lib")
find_program(XBUFFER_LLVM_RC NAMES llvm-rc llvm-rc-21 llvm-rc-20 llvm-rc-19 llvm-rc-18 REQUIRED)
set(CMAKE_RC_COMPILER "${XBUFFER_LLVM_RC}")
# No manifest step (rc.exe and mt.exe are not in the tree): console test programs
# and the C# version's native library need none.
# Large-address-aware: 4 GiB of address space under 64-bit Windows (and wine)
# instead of 2 GiB; tests reserve pinned buffers of a few hundred MiB.
set(CMAKE_EXE_LINKER_FLAGS_INIT "/MANIFEST:NO /LARGEADDRESSAWARE")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "/MANIFEST:NO")

# Static CRT and STL (/MT): see msvc-flags.cmake.
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/msvc-flags.cmake")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
find_program(XBUFFER_WINE NAMES wine wine64)
if(XBUFFER_WINE)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_WINE}")
endif()
