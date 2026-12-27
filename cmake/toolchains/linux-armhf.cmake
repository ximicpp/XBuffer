# 32-bit Linux (ARMv7, hard float) with the distribution's GCC (g++-arm-linux-gnueabihf), C++20 or C++23. The programs
# are static, and CTest runs them through qemu-arm.
#
#   cmake -S . -B build/armhf -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-armhf.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)
find_program(XBUFFER_ARMHF_CXX NAMES arm-linux-gnueabihf-g++ REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_ARMHF_CXX}")
# GCC notes that 7.1 changed how it passes std::vector iterators: no two compilers meet here.
# GCC 13 sees the second field of a constant record of two floats as the end of a string that is too short.
set(CMAKE_CXX_FLAGS_INIT "-Wno-psabi -Wno-array-bounds")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
set(XBUFFER_CORE_LIBRARY STATIC CACHE STRING "SHARED or STATIC")   # a static program loads no shared library
find_program(XBUFFER_QEMU_ARM NAMES qemu-arm-static qemu-arm)
if(XBUFFER_QEMU_ARM)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_QEMU_ARM}")
endif()
set(CMAKE_FIND_ROOT_PATH /usr/arm-linux-gnueabihf)
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
