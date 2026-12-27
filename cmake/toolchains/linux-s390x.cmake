# Big-endian Linux (IBM Z, 64-bit) with the distribution's GCC (g++-s390x-linux-gnu), C++20 or C++23. The programs are
# static, and CTest runs them through qemu-s390x. Messages are converted: by contrib/portable, and those of include/xbuffer by
# XBuffer::big_endian (docs/rewrite/API.md, "Big-endian hosts").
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
set(XBUFFER_PORTABLE ON CACHE BOOL "Accept a big-endian host (contrib/portable/README.md)")
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
