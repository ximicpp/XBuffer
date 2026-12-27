# Big-endian Linux (IBM Z, 64-bit) with the distribution's GCC (g++-s390x-linux-gnu). The programs are static, and CTest runs
# them through qemu-s390x. Programs link XBuffer::big_endian and convert their messages (docs/API.md, "Big-endian hosts").
#
#   cmake -S . -B build/s390x -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-s390x.cmake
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
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
