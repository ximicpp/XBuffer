# Windows x64 on Linux with the real MSVC compiler (cl.exe, link.exe, lib.exe) under wine, C++20 or C++23.
# tools/msvc-wine starts it and translates the paths between the two sides.
#
#   cmake -S . -B build/msvc -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/msvc-wine-x86_64.cmake
#
# $XBUFFER_MSVC_ROOT (default /opt/msvc) has VC/Tools/MSVC/<version> and Windows Kits/10, as Visual Studio installs
# them (tools/msvc-wine/fetch_msvc.py gets them); the newest version of each is used.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)
if(NOT XBUFFER_MSVC_LAUNCHERS)   # msvc-wine-x86.cmake has set them
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
    set(XBUFFER_MSVC_LAUNCHERS "${CMAKE_CURRENT_LIST_DIR}/../../tools/msvc-wine")
endif()
get_filename_component(XBUFFER_MSVC_LAUNCHERS "${XBUFFER_MSVC_LAUNCHERS}" ABSOLUTE)
set(CMAKE_C_COMPILER "${XBUFFER_MSVC_LAUNCHERS}/cl")
set(CMAKE_CXX_COMPILER "${XBUFFER_MSVC_LAUNCHERS}/cl")
set(CMAKE_LINKER "${XBUFFER_MSVC_LAUNCHERS}/link")
set(CMAKE_AR "${XBUFFER_MSVC_LAUNCHERS}/lib")
find_program(XBUFFER_LLVM_RC NAMES llvm-rc llvm-rc-21 llvm-rc-20 llvm-rc-19 llvm-rc-18 REQUIRED)
set(CMAKE_RC_COMPILER "${XBUFFER_LLVM_RC}")
# The programs here need no manifest, and the tools that make one (rc.exe, mt.exe) are not in the tree.
string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " /MANIFEST:NO")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "/MANIFEST:NO")

# Microsoft's C and C++ libraries go into the program: wine's own DLLs must not stand in for them.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/msvc-z7.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
