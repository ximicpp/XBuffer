# The oldest compilers that have run every test. Lower one only after such a run (docs/BUILD.md).
set(XBUFFER_OLDEST_GNU 13)
set(XBUFFER_OLDEST_Clang 18)
set(XBUFFER_OLDEST_AppleClang 21)
set(XBUFFER_OLDEST_MSVC 19.44)
if(NOT DEFINED XBUFFER_OLDEST_${CMAKE_CXX_COMPILER_ID})
    message(FATAL_ERROR "XBuffer builds with GCC, Clang, Apple clang and MSVC (found ${CMAKE_CXX_COMPILER_ID})")
elseif(CMAKE_CXX_COMPILER_VERSION VERSION_LESS "${XBUFFER_OLDEST_${CMAKE_CXX_COMPILER_ID}}")
    message(FATAL_ERROR "XBuffer needs ${CMAKE_CXX_COMPILER_ID} ${XBUFFER_OLDEST_${CMAKE_CXX_COMPILER_ID}} or newer "
        "(found ${CMAKE_CXX_COMPILER_VERSION})")
endif()

# C++26 reflection: GCC 16, or a P2996 Clang with the libc++ beside it. XBUFFER_HAS_REFLECTION says whether this compiler has
# it; then there is a target XBuffer::reflection.
set(XBUFFER_HAS_REFLECTION OFF)
set(XBUFFER_REFLECTION_LIBCXX "")
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16)
    set(XBUFFER_REFLECTION_OPTIONS -std=c++26 -freflection)
    try_compile(XBUFFER_REFLECTION_PROBE "${PROJECT_BINARY_DIR}/reflection-probe"
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/reflection_probe.cpp" COMPILE_DEFINITIONS ${XBUFFER_REFLECTION_OPTIONS})
    set(XBUFFER_HAS_REFLECTION ${XBUFFER_REFLECTION_PROBE})
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    set(XBUFFER_REFLECTION_OPTIONS -std=c++26 -freflection -fexpansion-statements -stdlib=libc++)
    get_filename_component(clang "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(clang "${clang}" DIRECTORY)
    if(IS_DIRECTORY "${clang}/include/c++/v1")
        set(XBUFFER_REFLECTION_LIBCXX "${clang}")
        set(libcxx -isystem "${clang}/include/c++/v1")
        set(library "-L${clang}/lib")
    endif()
    try_compile(XBUFFER_REFLECTION_PROBE "${PROJECT_BINARY_DIR}/reflection-probe"
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/reflection_probe.cpp"
        COMPILE_DEFINITIONS ${XBUFFER_REFLECTION_OPTIONS} ${libcxx} LINK_OPTIONS -stdlib=libc++ ${library})
    set(XBUFFER_HAS_REFLECTION ${XBUFFER_REFLECTION_PROBE})
endif()

# Without exceptions, as game engines build.
function(xbuffer_disable_exceptions target)
    set_target_properties(${target} PROPERTIES XBUFFER_NO_EXCEPTIONS ON)   # see CMakeLists.txt
    if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        target_compile_options(${target} PRIVATE /EHs-c-)
        target_compile_definitions(${target} PRIVATE _HAS_EXCEPTIONS=0)
    else()
        target_compile_options(${target} PRIVATE -fno-exceptions)
    endif()
endfunction()
