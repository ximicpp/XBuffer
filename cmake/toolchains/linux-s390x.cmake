# Linux s390x (IBM Z, 64-bit big-endian) cross build on Linux with the
# distribution's GCC (g++-s390x-linux-gnu), static, CTest through
# qemu-s390x. A big-endian host builds with XBUFFER_PORTABLE (contrib/portable/README.md),
# which this file turns on: images stay in host order and contrib/portable converts
# at the boundary. The field-list build only (XBUFFER_CXX_STANDARD=20 or 23).
#
#   cmake -S . -B build/s390x -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-s390x.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR s390x)
find_program(XBUFFER_S390X_CXX NAMES s390x-linux-gnu-g++ REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_S390X_CXX}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
find_program(XBUFFER_QEMU_S390X NAMES qemu-s390x-static qemu-s390x)
if(XBUFFER_QEMU_S390X)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_QEMU_S390X}")
endif()
set(CMAKE_FIND_ROOT_PATH /usr/s390x-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(XBUFFER_PORTABLE ON CACHE BOOL "Accept 32-bit and big-endian hosts (XBUFFER_PORTABLE=1, contrib/portable/README.md)")
