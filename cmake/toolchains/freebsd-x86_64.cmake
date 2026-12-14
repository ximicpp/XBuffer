# FreeBSD x86-64 cross build on Linux with LLVM Clang and lld against a FreeBSD
# sysroot (the base system's headers and libraries: unpack ./usr/include, ./usr/lib
# and ./lib of a release's base.txz). Clang and libc++ as in the FreeBSD base system.
# CTest runs the programs through XBUFFER_FREEBSD_RUNNER when it is set (for example
# tools/freebsd_vm.sh run: a FreeBSD virtual machine that mounts the build tree at
# the same path); without it the programs are built only.
#
#   cmake -S . -B build/freebsd -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/freebsd-x86_64.cmake \
#         -DXBUFFER_FREEBSD_SYSROOT=/opt/freebsd15-sysroot
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(XBUFFER_FREEBSD_SYSROOT "$ENV{XBUFFER_FREEBSD_SYSROOT}" CACHE PATH "FreeBSD sysroot")
if(NOT XBUFFER_FREEBSD_SYSROOT)
    set(XBUFFER_FREEBSD_SYSROOT /opt/freebsd15-sysroot CACHE PATH "FreeBSD sysroot" FORCE)
endif()
set(XBUFFER_FREEBSD_TRIPLE x86_64-unknown-freebsd15.0 CACHE STRING "Clang target triple")
find_program(XBUFFER_FREEBSD_CXX NAMES clang++ clang++-19 clang++-18 REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_FREEBSD_CXX}")
set(CMAKE_CXX_COMPILER_TARGET "${XBUFFER_FREEBSD_TRIPLE}")
set(CMAKE_SYSROOT "${XBUFFER_FREEBSD_SYSROOT}")
set(CMAKE_CXX_FLAGS_INIT "-stdlib=libc++")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld -stdlib=libc++")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -stdlib=libc++")
set(XBUFFER_FREEBSD_RUNNER "$ENV{XBUFFER_FREEBSD_RUNNER}" CACHE STRING "Command that runs a FreeBSD program")
if(XBUFFER_FREEBSD_RUNNER)
    separate_arguments(_xbuffer_freebsd_runner UNIX_COMMAND "${XBUFFER_FREEBSD_RUNNER}")
    set(CMAKE_CROSSCOMPILING_EMULATOR ${_xbuffer_freebsd_runner})
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
