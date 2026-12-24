# Android armeabi-v7a (32-bit): as android-arm64.cmake.
#
#   cmake -S . -B build/android-armv7 -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/android-armv7.cmake -DANDROID_NDK=<ndk>
set(ANDROID_ABI armeabi-v7a)
include("${CMAKE_CURRENT_LIST_DIR}/android-arm64.cmake")
