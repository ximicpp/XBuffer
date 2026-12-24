cmake_minimum_required(VERSION 3.20)
include(cmake/XBufferVersion.cmake)
project(XBuffer VERSION ${XBUFFER_VERSION_NUMERIC} LANGUAGES CXX)

# In another project only the library itself, unless it asks for more.
set(XBUFFER_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(XBUFFER_TOP_LEVEL ON)
endif()
option(XBUFFER_BUILD_TESTS "Build the tests" ${XBUFFER_TOP_LEVEL})
option(XBUFFER_BUILD_TOOLS "Build the programs of tools/ and bench/" ${XBUFFER_TOP_LEVEL})
option(XBUFFER_BUILD_EXAMPLES "Build the examples" ${XBUFFER_TOP_LEVEL})
option(XBUFFER_BUILD_GAMESERVER_DEMO "Build demo/gameserver: the servers on Linux and macOS, the client also on Windows" OFF)
option(XBUFFER_BUILD_FUZZERS "Build the libFuzzer programs of tests/fuzz (needs a Clang with -fsanitize=fuzzer)" OFF)
option(XBUFFER_INSTALL "Generate the install rules" ${XBUFFER_TOP_LEVEL})

# Settings of the library (xbuffer_config.hpp), for every target that links XBuffer::xbuffer.
option(XBUFFER_HARDENED "Every hardening switch (docs/V2_THREAT_MODEL.md section 4)" OFF)
option(XBUFFER_SCRUB "Zero removed content, earlier content and padding (docs/DEPLOYMENT.md section 4.1)" OFF)
option(XBUFFER_PORTABLE "Accept a big-endian host (contrib/portable/README.md)" OFF)
# For tests of the library.
option(XBUFFER_STRESS_LAYOUT "Lay the content out at every growth that finds a free block" OFF)

include(cmake/XBufferToolchain.cmake)
if(NOT DEFINED XBUFFER_CXX_STANDARD)
    xbuffer_why_no_reflection(reason)
    if(reason)
        message(STATUS "${reason}")
        set(XBUFFER_CXX_STANDARD 20)
    else()
        set(XBUFFER_CXX_STANDARD 26)
    endif()
endif()
set(XBUFFER_CXX_STANDARD ${XBUFFER_CXX_STANDARD} CACHE STRING
    "20 or 23: one XBUFFER_RECORD line for each record; 26: reflection. The same bytes")
set_property(CACHE XBUFFER_CXX_STANDARD PROPERTY STRINGS 20 23 26)
set(XBUFFER_SCHEMA_BACKEND auto CACHE STRING "auto, or describe: the XBUFFER_RECORD lines in a C++26 build too")
set_property(CACHE XBUFFER_SCHEMA_BACKEND PROPERTY STRINGS auto describe)
xbuffer_check_toolchain()

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT XBUFFER_CXX_STANDARD STREQUAL "26"
   AND XBUFFER_TOP_LEVEL)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Oldest macOS" FORCE)
endif()

find_package(Threads REQUIRED)
add_library(xbuffer_common INTERFACE)
add_library(XBuffer::xbuffer ALIAS xbuffer_common)
set_target_properties(xbuffer_common PROPERTIES EXPORT_NAME xbuffer)
xbuffer_configure_interface(xbuffer_common)

# ---------------------------------------------------------------- the project's own programs

function(configure_xbuffer_target target)
    target_link_libraries(${target} PRIVATE xbuffer_common)
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin/$<CONFIG>)
endfunction()

if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    # /EHsc and NDEBUG by target, not in CMAKE_CXX_FLAGS: cl warns when /EHs-c- or /UNDEBUG overrides them.
    string(REGEX REPLACE "(^| )/EHsc( |$)" " " CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    add_compile_options("$<$<NOT:$<BOOL:$<TARGET_PROPERTY:XBUFFER_NO_EXCEPTIONS>>>:/EHsc>")
    foreach(config RELEASE RELWITHDEBINFO MINSIZEREL)
        string(REGEX REPLACE "(^| )[/-]DNDEBUG( |$)" " " CMAKE_CXX_FLAGS_${config} "${CMAKE_CXX_FLAGS_${config}}")
    endforeach()
    add_compile_definitions(
        "$<$<AND:$<NOT:$<CONFIG:Debug>>,$<NOT:$<BOOL:$<TARGET_PROPERTY:XBUFFER_TEST_ASSERTIONS>>>>:NDEBUG>")
endif()
if(MSVC)
    add_compile_options(/utf-8)
endif()
if(MINGW AND XBUFFER_TOP_LEVEL)
    # The operator new of a program does not replace that of the libstdc++ DLL: tests count allocations.
    add_link_options(-static)
endif()

# TypeLayout writes the type signatures of tools/sigs and checks the admission rules (test_admission_typelayout).
if(XBUFFER_CXX_STANDARD STREQUAL "26" AND NOT XBUFFER_SCHEMA_BACKEND STREQUAL "describe")
    if(EXISTS "${PROJECT_SOURCE_DIR}/external/typelayout/include")
        add_library(typelayout INTERFACE)
        target_include_directories(typelayout SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/external/typelayout/include")
    else()
        message(STATUS "No signature tools and no test_admission_typelayout: they need "
            "git submodule update --init external/typelayout")
    endif()
endif()
if(XBUFFER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(csharp/tests)
endif()
if(XBUFFER_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(XBUFFER_BUILD_TOOLS)
    add_subdirectory(tools)
endif()
if(XBUFFER_BUILD_GAMESERVER_DEMO)
    add_subdirectory(demo/gameserver)
endif()
if(XBUFFER_INSTALL)
    include(cmake/XBufferInstall.cmake)
endif()
