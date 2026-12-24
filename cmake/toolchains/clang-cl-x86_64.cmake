# Windows x64 on Linux with clang-cl and lld-link, and the headers and libraries of MSVC and the Windows SDK, as a
# Visual Studio build with clang-cl has them. C++20 or C++23.
#
#   cmake -S . -B build/clang-cl -G Ninja -DXBUFFER_CXX_STANDARD=20 \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-cl-x86_64.cmake
#
# $XBUFFER_MSVC_ROOT (default /opt/msvc) is as in msvc-wine-x86_64.cmake. A case-sensitive file system also needs
# lowercase names for its headers and libraries (tools/msvc-wine/case_links.py).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_SYSTEM_VERSION 10.0)

set(XBUFFER_MSVC_ROOT "$ENV{XBUFFER_MSVC_ROOT}")
if(NOT XBUFFER_MSVC_ROOT)
    set(XBUFFER_MSVC_ROOT /opt/msvc)
endif()
file(GLOB XBUFFER_MSVC_VERSIONS LIST_DIRECTORIES true "${XBUFFER_MSVC_ROOT}/VC/Tools/MSVC/*")
file(GLOB XBUFFER_WINSDK_VERSIONS LIST_DIRECTORIES true "${XBUFFER_MSVC_ROOT}/Windows Kits/10/Include/*")
if(NOT XBUFFER_MSVC_VERSIONS OR NOT XBUFFER_WINSDK_VERSIONS)
    message(FATAL_ERROR "No MSVC toolset or Windows SDK under ${XBUFFER_MSVC_ROOT}")
endif()
list(SORT XBUFFER_MSVC_VERSIONS COMPARE NATURAL ORDER DESCENDING)
list(SORT XBUFFER_WINSDK_VERSIONS COMPARE NATURAL ORDER DESCENDING)
list(GET XBUFFER_MSVC_VERSIONS 0 XBUFFER_MSVC_DIR)
list(GET XBUFFER_WINSDK_VERSIONS 0 XBUFFER_WINSDK_INCLUDE)
get_filename_component(XBUFFER_WINSDK_VERSION "${XBUFFER_WINSDK_INCLUDE}" NAME)
set(XBUFFER_WINSDK_LIB "${XBUFFER_MSVC_ROOT}/Windows Kits/10/Lib/${XBUFFER_WINSDK_VERSION}")

macro(xbuffer_find_llvm var name)
    find_program(${var} NAMES ${name} ${name}-21 ${name}-20 ${name}-19 REQUIRED)
endmacro()
xbuffer_find_llvm(XBUFFER_CLANG_CL clang-cl)
xbuffer_find_llvm(XBUFFER_LLD_LINK lld-link)
xbuffer_find_llvm(XBUFFER_LLVM_LIB llvm-lib)
xbuffer_find_llvm(XBUFFER_LLVM_RC llvm-rc)
xbuffer_find_llvm(XBUFFER_LLVM_MT llvm-mt)
set(CMAKE_C_COMPILER "${XBUFFER_CLANG_CL}")
set(CMAKE_CXX_COMPILER "${XBUFFER_CLANG_CL}")
set(CMAKE_LINKER "${XBUFFER_LLD_LINK}")
set(CMAKE_AR "${XBUFFER_LLVM_LIB}")
set(CMAKE_RC_COMPILER "${XBUFFER_LLVM_RC}")
set(CMAKE_MT "${XBUFFER_LLVM_MT}")

# _MSC_VER of the toolset the headers come from (14.44 -> 1944).
get_filename_component(XBUFFER_MSVC_VERSION "${XBUFFER_MSVC_DIR}" NAME)
string(REGEX MATCH "^14\\.([0-9]+)" _ "${XBUFFER_MSVC_VERSION}")
set(XBUFFER_MSC_VER "19.${CMAKE_MATCH_1}")

set(XBUFFER_MSVC_SYSTEM_FLAGS "--target=x86_64-pc-windows-msvc -fms-compatibility-version=${XBUFFER_MSC_VER}")
foreach(dir "${XBUFFER_MSVC_DIR}/include" "${XBUFFER_WINSDK_INCLUDE}/ucrt" "${XBUFFER_WINSDK_INCLUDE}/um"
            "${XBUFFER_WINSDK_INCLUDE}/shared" "${XBUFFER_WINSDK_INCLUDE}/winrt")
    string(APPEND XBUFFER_MSVC_SYSTEM_FLAGS " \"-imsvc${dir}\"")
endforeach()
set(CMAKE_C_FLAGS_INIT "${XBUFFER_MSVC_SYSTEM_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${XBUFFER_MSVC_SYSTEM_FLAGS}")
set(XBUFFER_MSVC_LINK_FLAGS "")
foreach(dir "${XBUFFER_MSVC_DIR}/lib/x64" "${XBUFFER_WINSDK_LIB}/ucrt/x64" "${XBUFFER_WINSDK_LIB}/um/x64")
    string(APPEND XBUFFER_MSVC_LINK_FLAGS " \"/libpath:${dir}\"")
endforeach()
set(CMAKE_EXE_LINKER_FLAGS_INIT "${XBUFFER_MSVC_LINK_FLAGS}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${XBUFFER_MSVC_LINK_FLAGS}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${XBUFFER_MSVC_LINK_FLAGS}")

# Microsoft's C and C++ libraries go into the program: wine's own DLLs must not stand in for them.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/msvc-z7.cmake")
set(CMAKE_FIND_ROOT_PATH "${XBUFFER_MSVC_ROOT}")
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
