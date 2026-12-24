# The native library of the C# version: one library for every message type. In
# this repository's build it is built with the tests. Alone, as the packages
# carry it (.github/workflows/native.yml), with the tests that run on its target:
#   cmake -S csharp/native -B build-native -DCMAKE_BUILD_TYPE=Release [-DXBUFFER_CORE_TESTS=ON]
# Up to 3.30: with the older policies project() drops the processor that the iOS
# toolchain files set (CMP0126).
cmake_minimum_required(VERSION 3.20...3.30)
project(xbuffer_core LANGUAGES CXX)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)     # there are none, and not every Clang comes with clang-scan-deps

set(library SHARED)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(library STATIC)     # part of the game's own program
endif()
set(XBUFFER_CORE_LIBRARY ${library} CACHE STRING "SHARED or STATIC")

# xbuffer_headers: the C++ library for this one and its tests.
add_library(xbuffer_headers INTERFACE)
if(TARGET xbuffer_common)
    target_link_libraries(xbuffer_headers INTERFACE xbuffer_common)
else()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    target_include_directories(xbuffer_headers INTERFACE "${root}")
    target_compile_features(xbuffer_headers INTERFACE cxx_std_20)
    find_package(Threads REQUIRED)
    target_link_libraries(xbuffer_headers INTERFACE Threads::Threads)

    # Nothing a player's machine may lack: the C and C++ run-time libraries go
    # into the library (Android: -DANDROID_STL=c++_static).
    if(MSVC)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(xbuffer_headers INTERFACE /utf-8 /EHsc /Zc:__cplusplus)
        if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(xbuffer_headers INTERFACE /Zc:preprocessor)
        endif()
    elseif(APPLE)
        target_link_options(xbuffer_headers INTERFACE "LINKER:-dead_strip")
    else()
        target_compile_options(xbuffer_headers INTERFACE -ffunction-sections -fdata-sections)
        target_link_options(xbuffer_headers INTERFACE "LINKER:--gc-sections" "LINKER:-s")
        if(ANDROID)
            target_link_options(xbuffer_headers INTERFACE "LINKER:-z,max-page-size=16384")
        else()
            target_link_options(xbuffer_headers INTERFACE -static-libstdc++ -static-libgcc)
        endif()
    endif()
endif()

if(APPLE AND XBUFFER_CORE_LIBRARY STREQUAL "STATIC")
    # One object whose only global names are xc_*: a game may hold the C++
    # library too, in another version.
    add_library(xbuffer_core_code OBJECT xbuffer_core.cpp)
    set(code xbuffer_core_code)
    set(only "${CMAKE_CURRENT_BINARY_DIR}/xbuffer_core_only.o")
    add_custom_command(OUTPUT "${only}"
        COMMAND xcrun ld -r -arch ${CMAKE_OSX_ARCHITECTURES} -exported_symbol "_xc_*" -o "${only}" $<TARGET_OBJECTS:xbuffer_core_code>
        DEPENDS xbuffer_core_code $<TARGET_OBJECTS:xbuffer_core_code> VERBATIM)
    add_library(xbuffer_core STATIC "${only}")
    set_source_files_properties("${only}" PROPERTIES EXTERNAL_OBJECT ON GENERATED ON)
    set_target_properties(xbuffer_core PROPERTIES LINKER_LANGUAGE CXX)
else()
    set(code xbuffer_core)
    add_library(xbuffer_core ${XBUFFER_CORE_LIBRARY} xbuffer_core.cpp)
    if(XBUFFER_CORE_LIBRARY STREQUAL "STATIC")
        target_compile_definitions(xbuffer_core PUBLIC XBUFFER_CORE_STATIC)
    endif()
endif()
target_include_directories(xbuffer_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(${code} PRIVATE xbuffer_headers)
target_compile_definitions(${code} PRIVATE XBUFFER_CORE_BUILD)
set_target_properties(${code} PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON)

# Nothing but xc_* leaves the library, templates of the C++ library included.
if(XBUFFER_CORE_LIBRARY STREQUAL "SHARED")
    if(APPLE)
        target_link_options(xbuffer_core PRIVATE "LINKER:-exported_symbol,_xc_*" "LINKER:-x")
    elseif(UNIX)
        target_link_options(xbuffer_core PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
        set_target_properties(xbuffer_core PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
    endif()
endif()

option(XBUFFER_CORE_TESTS "The tests of the native library, in a build of its own" OFF)
if(XBUFFER_CORE_TESTS)
    enable_testing()
    add_subdirectory(../tests/native tests)
endif()
