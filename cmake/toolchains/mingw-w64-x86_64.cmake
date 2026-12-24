# Windows x64 on Linux with MinGW-w64 GCC and libstdc++. GCC 16 builds the reflection library too, an older one
# C++20 and C++23. The programs are linked statically (CMakeLists.txt).
#
#   cmake -S . -B build/mingw -G Ninja [-DXBUFFER_CXX_STANDARD=20] \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-x86_64.cmake
#
# The compiler is searched in $XBUFFER_MINGW_ROOT/bin, /opt/mingw-gcc16/bin and PATH. It must have POSIX threads
# (Debian and Ubuntu: the one with the suffix -posix): the other has no std::thread.
set(CMAKE_SYSTEM_NAME Windows)
if(NOT XBUFFER_MINGW_TRIPLE)   # mingw-w64-i686.cmake has set it
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
    set(XBUFFER_MINGW_TRIPLE x86_64-w64-mingw32)
endif()
find_program(XBUFFER_MINGW_CXX NAMES ${XBUFFER_MINGW_TRIPLE}-g++-posix ${XBUFFER_MINGW_TRIPLE}-g++
    HINTS ENV XBUFFER_MINGW_ROOT /opt/mingw-gcc16 PATH_SUFFIXES bin REQUIRED)
set(CMAKE_CXX_COMPILER "${XBUFFER_MINGW_CXX}")
get_filename_component(XBUFFER_MINGW_BIN "${XBUFFER_MINGW_CXX}" DIRECTORY)
find_program(XBUFFER_MINGW_WINDRES NAMES ${XBUFFER_MINGW_TRIPLE}-windres HINTS "${XBUFFER_MINGW_BIN}")
if(XBUFFER_MINGW_WINDRES)
    set(CMAKE_RC_COMPILER "${XBUFFER_MINGW_WINDRES}")
endif()
get_filename_component(XBUFFER_MINGW_PREFIX "${XBUFFER_MINGW_BIN}" DIRECTORY)
set(CMAKE_FIND_ROOT_PATH "${XBUFFER_MINGW_PREFIX}/${XBUFFER_MINGW_TRIPLE}" /usr/${XBUFFER_MINGW_TRIPLE})
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
