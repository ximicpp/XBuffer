# The native library of the C# version: one library for every message type. In
# this repository's build it is built with the tests; alone, for a package:
#   cmake -S csharp/native -B build-native -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.20)
project(xbuffer_core LANGUAGES CXX)

set(XBUFFER_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

add_library(xbuffer_core SHARED xbuffer_core.cpp)
target_include_directories(xbuffer_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
if(TARGET xbuffer_common)
    target_link_libraries(xbuffer_core PRIVATE xbuffer_common)
else()
    target_include_directories(xbuffer_core SYSTEM PRIVATE "${XBUFFER_ROOT}/external/typelayout/include")
    target_compile_features(xbuffer_core PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(xbuffer_core PRIVATE /utf-8 /EHsc /Zc:__cplusplus)
        if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(xbuffer_core PRIVATE /Zc:preprocessor)
        endif()
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(xbuffer_core PRIVATE Threads::Threads)
endif()
target_compile_definitions(xbuffer_core PRIVATE XBUFFER_CORE_BUILD)
set_target_properties(xbuffer_core PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# Nothing but xc_* leaves the library, templates of the C++ library included.
if(APPLE)
    target_link_options(xbuffer_core PRIVATE "LINKER:-exported_symbol,_xc_*")
elseif(UNIX)
    target_link_options(xbuffer_core PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
    set_target_properties(xbuffer_core PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
endif()
