# Android arm64-v8a with the NDK's Clang and libc++, C++20 or C++23.
#
#   cmake -S . -B build/android -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/android-arm64.cmake -DANDROID_NDK=<ndk>
#
# ANDROID_NDK (cache or environment, also ANDROID_NDK_ROOT and ANDROID_NDK_HOME) is the root of an NDK, r26 or newer.
# libc++ is part of each program.
#
# XBUFFER_ANDROID_QEMU=ON makes the programs static, and CTest runs them through qemu on a Linux host: no device and
# no emulator, but Android's dynamic loader is not tested.
if(NOT ANDROID_NDK)
    foreach(var ANDROID_NDK ANDROID_NDK_ROOT ANDROID_NDK_HOME)
        if(DEFINED ENV{${var}} AND NOT "$ENV{${var}}" STREQUAL "")
            set(ANDROID_NDK "$ENV{${var}}")
            break()
        endif()
    endforeach()
endif()
if(NOT ANDROID_NDK OR NOT EXISTS "${ANDROID_NDK}/build/cmake/android.toolchain.cmake")
    message(FATAL_ERROR "Set ANDROID_NDK to the root of an Android NDK (r26 or newer)")
endif()
set(ANDROID_NDK "${ANDROID_NDK}" CACHE PATH "Android NDK root")
if(NOT ANDROID_ABI)   # android-armv7.cmake has set it
    set(ANDROID_ABI arm64-v8a)
endif()
# API 28 (Android 9): the tests' failure-injection allocators call aligned_alloc.
if(NOT ANDROID_PLATFORM)
    set(ANDROID_PLATFORM android-28)
endif()
set(ANDROID_STL c++_static)
option(XBUFFER_ANDROID_QEMU "Static programs, which CTest runs through qemu" OFF)
# try_compile() reads this file again in a new project.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ANDROID_NDK ANDROID_PLATFORM XBUFFER_ANDROID_QEMU)

if(XBUFFER_ANDROID_QEMU)
    # Set before the NDK file: it creates this cache entry empty, then prepends its own flags.
    set(CMAKE_EXE_LINKER_FLAGS "-static" CACHE STRING "Flags used by the linker.")
    set(XBUFFER_CORE_LIBRARY STATIC CACHE STRING "SHARED or STATIC")   # a static program loads no shared library
endif()
include("${ANDROID_NDK}/build/cmake/android.toolchain.cmake")
# ninja and qemu are programs of the host, not of the NDK.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)

if(XBUFFER_ANDROID_QEMU)
    if(ANDROID_ABI STREQUAL "armeabi-v7a")
        find_program(XBUFFER_QEMU_PROGRAM NAMES qemu-arm-static qemu-arm REQUIRED)
    else()
        find_program(XBUFFER_QEMU_PROGRAM NAMES qemu-aarch64-static qemu-aarch64 REQUIRED)
    endif()
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_QEMU_PROGRAM}")
endif()
