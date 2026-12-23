# Linux armhf (32-bit ARMv7, hard float) cross build on Linux with the
# distribution's GCC (g++-arm-linux-gnueabihf), static, CTest through
# qemu-arm. A 32-bit little-endian host needs no switch (docs/BUILD_AND_PLATFORMS.md,
# 32-bit hosts). The field-list build only (XBUFFER_CXX_STANDARD=20 or 23).
#
#   cmake -S . -B build/armhf -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-armhf.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)
find_program(XBUFFER_ARMHF_CXX NAMES arm-linux-gnueabihf-g++ REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_ARMHF_CXX}")
# GCC notes the ABI change of GCC 7.1 for std::vector iterators on every
# -Werror target (-Wpsabi): nothing this build passes between objects of two compilers.
set(CMAKE_CXX_FLAGS_INIT "-Wno-psabi")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
# A static program cannot use the shared native library of the C# version.
set(XBUFFER_CORE_LIBRARY STATIC CACHE STRING "SHARED or STATIC")
find_program(XBUFFER_QEMU_ARM NAMES qemu-arm-static qemu-arm)
if(XBUFFER_QEMU_ARM)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_QEMU_ARM}")
endif()
set(CMAKE_FIND_ROOT_PATH /usr/arm-linux-gnueabihf)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
