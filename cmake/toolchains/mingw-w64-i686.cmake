# Windows x86 (32-bit) cross build on Linux with MinGW-w64 GCC (posix threads,
# libstdc++), the field-list build (XBUFFER_CXX_STANDARD=20 or 23). A 32-bit
# host builds with XBUFFER_PORTABLE (contrib/portable/README.md), which this
# file turns on, and with SSE2 floating point (x87 excess precision changes
# float results, not bytes). The top-level build links programs statically on
# MinGW, so CTest runs them through wine, whose prefix needs the 32-bit DLLs
# (Debian and Ubuntu: wine32:i386, then a fresh prefix).
#
#   cmake -S . -B build/mingw-i686 -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-i686.cmake
#
# The compiler is searched in $XBUFFER_MINGW_ROOT/bin, then PATH. Debian and
# Ubuntu name their posix-thread compiler with a -posix suffix; the
# win32-thread one lacks std::thread.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR X86)
set(XBUFFER_MINGW_TRIPLE i686-w64-mingw32)
set(XBUFFER_MINGW_HINTS "")
if(DEFINED ENV{XBUFFER_MINGW_ROOT})
    list(APPEND XBUFFER_MINGW_HINTS "$ENV{XBUFFER_MINGW_ROOT}/bin")
endif()
find_program(XBUFFER_MINGW_CXX NAMES ${XBUFFER_MINGW_TRIPLE}-g++-posix ${XBUFFER_MINGW_TRIPLE}-g++
    HINTS ${XBUFFER_MINGW_HINTS} REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_MINGW_CXX}")
get_filename_component(XBUFFER_MINGW_BIN "${XBUFFER_MINGW_CXX}" DIRECTORY)
find_program(XBUFFER_MINGW_WINDRES NAMES ${XBUFFER_MINGW_TRIPLE}-windres HINTS "${XBUFFER_MINGW_BIN}")
if(XBUFFER_MINGW_WINDRES)
    set(CMAKE_RC_COMPILER "${XBUFFER_MINGW_WINDRES}")
endif()
get_filename_component(XBUFFER_MINGW_PREFIX "${XBUFFER_MINGW_BIN}" DIRECTORY)
set(CMAKE_FIND_ROOT_PATH "${XBUFFER_MINGW_PREFIX}/${XBUFFER_MINGW_TRIPLE}" /usr/${XBUFFER_MINGW_TRIPLE})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
find_program(XBUFFER_WINE NAMES wine wine64)
if(XBUFFER_WINE)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_WINE}")
endif()
set(CMAKE_CXX_FLAGS_INIT "-msse2 -mfpmath=sse")
# Large-address-aware: 4 GiB of address space under 64-bit Windows (and wine)
# instead of 2 GiB; tests reserve pinned buffers of a few hundred MiB.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--large-address-aware")
set(XBUFFER_PORTABLE ON CACHE BOOL "Accept 32-bit hosts (XBUFFER_PORTABLE=1, contrib/portable/README.md)")
