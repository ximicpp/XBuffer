# iPhone (arm64, iOS 15+) with Xcode's Apple clang and the iphoneos SDK, C++20 or C++23. A phone runs no
# command-line programs, so this builds only.
#
#   cmake -S . -B build/iphone -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios-device.cmake
#
# Below iOS 17, XBUFFER_USE_PMR automatically falls back to header-only XMemoryResource.
set(CMAKE_SYSTEM_NAME iOS)
set(CMAKE_OSX_SYSROOT iphoneos)
set(CMAKE_OSX_ARCHITECTURES arm64)
# The libc++ of the current Xcode SDK (27.2) warns in every translation unit below iOS 15.0
# ("The selected platform is no longer supported by libc++").
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0 CACHE STRING "Minimum iOS deployment version" FORCE)
endif()
set(CMAKE_MACOSX_BUNDLE OFF)
