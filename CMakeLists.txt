cmake_minimum_required(VERSION 3.20)
include(cmake/XBufferVersion.cmake)
project(XBuffer VERSION ${XBUFFER_VERSION_NUMERIC} LANGUAGES CXX)

# In another project only the library itself, unless it asks for more.
set(XBUFFER_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(XBUFFER_TOP_LEVEL ON)
endif()
option(XBUFFER_BUILD_TESTS "Build the tests" ${XBUFFER_TOP_LEVEL})
option(XBUFFER_BUILD_EXAMPLES "Build the examples" ${XBUFFER_TOP_LEVEL})
option(XBUFFER_BUILD_GAMESERVER_DEMO "Build demo/gameserver: the servers on Linux and macOS, the client also on Windows" OFF)
option(XBUFFER_INSTALL "Generate the install rules" ${XBUFFER_TOP_LEVEL})

include(cmake/XBufferToolchain.cmake)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT XBUFFER_HAS_REFLECTION
   AND XBUFFER_TOP_LEVEL)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Oldest macOS" FORCE)
endif()
add_subdirectory(include)
if(XBUFFER_INSTALL)
    include(cmake/XBufferInstall.cmake)
endif()

# ---------------------------------------------------------------- the project's own programs

if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    # /EHsc by target, not in CMAKE_CXX_FLAGS: cl warns when /EHs-c- overrides it (xbuffer_disable_exceptions).
    string(REGEX REPLACE "(^| )/EHsc( |$)" " " CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    add_compile_options("$<$<NOT:$<BOOL:$<TARGET_PROPERTY:XBUFFER_NO_EXCEPTIONS>>>:/EHsc>")
endif()
if(MSVC)
    add_compile_options(/utf-8)
endif()
if(MINGW AND XBUFFER_TOP_LEVEL)
    # The operator new of a program does not replace that of the libstdc++ DLL: tests count allocations.
    add_link_options(-static)
endif()
if(XBUFFER_BUILD_TESTS)
    enable_testing()
    # The other tests still use the library of rewrite/core. They come back into the build with their part of
    # the plan in docs/DESIGN.md.
    add_subdirectory(tests/api)
    add_subdirectory(tests/format)
    add_subdirectory(tests/public)
    add_subdirectory(tests/extensions)
    add_subdirectory(csharp/tests)
    add_subdirectory(python/tests)
endif()
if(XBUFFER_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(XBUFFER_BUILD_GAMESERVER_DEMO)
    add_subdirectory(demo/gameserver)
endif()
