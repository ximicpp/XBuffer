# iOS simulator (arm64) with Xcode's Apple clang and the iOS simulator SDK, C++20 or
# C++23.
#
#   cmake -S . -B build/iossim -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios-simulator.cmake
#
# CTest runs each program with `xcrun simctl spawn`, on the simulator device named by
# XBUFFER_IOS_SIM_DEVICE (a UDID, or "booted" for the one already booted).
# Below iOS 17, XBUFFER_USE_PMR automatically falls back to header-only XMemoryResource.
set(CMAKE_SYSTEM_NAME iOS)
set(CMAKE_OSX_SYSROOT iphonesimulator)
set(CMAKE_OSX_ARCHITECTURES arm64)
# A cache entry: project() would otherwise create an empty one over a plain variable.
# The libc++ of the current Xcode SDK (27.2) warns in every translation unit below iOS 15.0
# ("The selected platform is no longer supported by libc++").
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0 CACHE STRING "Minimum iOS deployment version" FORCE)
endif()
# Plain executables, not app bundles, so simctl spawn can run them.
set(CMAKE_MACOSX_BUNDLE OFF)
set(XBUFFER_IOS_SIM_DEVICE booted CACHE STRING "Simulator device for CTest (UDID or booted)")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES XBUFFER_IOS_SIM_DEVICE)
find_program(XBUFFER_XCRUN xcrun REQUIRED)
set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_XCRUN};simctl;spawn;${XBUFFER_IOS_SIM_DEVICE}")
