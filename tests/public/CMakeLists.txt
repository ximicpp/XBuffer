# Tests of the core through its public interface. The files here that no line below names still use the library of rewrite/core;
# they come back one by one.

# The tests count in 64 bits, which is only right on 64-bit hosts: no warnings about conversions on others. tests/api compiles
# the headers with them everywhere.
function(xbuffer_public_options target)
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3 /bigobj $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>:/wd4244>)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>:-Wconversion>)
    endif()
    set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
endfunction()

# The heap of the library in the hands of the test, where the linker can do that: heap.hpp.
function(xbuffer_public_heap target)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(${target} PRIVATE TEST_HEAP=1)
        foreach(function IN LISTS ARGN)
            target_link_options(${target} PRIVATE -Wl,--wrap=${function})
        endforeach()
    endif()
endfunction()

# xbuffer_public_test(NAME [SOURCE file] [HEAP] [BARE] [ARGUMENTS argument...])
#   SOURCE  NAME.cpp if it is left out
#   HEAP    uses heap.hpp
#   BARE    without exceptions and without RTTI, as many clients build
function(xbuffer_public_test name)
    cmake_parse_arguments(test "HEAP;BARE" "SOURCE" "ARGUMENTS" ${ARGN})
    if(NOT test_SOURCE)
        set(test_SOURCE ${name}.cpp)
    endif()
    add_executable(${name} ${test_SOURCE})
    add_test(NAME ${name} COMMAND ${name} ${test_ARGUMENTS})
    target_link_libraries(${name} PRIVATE XBuffer::core Threads::Threads)
    xbuffer_public_options(${name})
    if(test_BARE)
        xbuffer_disable_exceptions(${name})
        target_compile_options(${name} PRIVATE $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    endif()
    if(test_HEAP)
        xbuffer_public_heap(${name} malloc calloc realloc aligned_alloc)
    endif()
endfunction()

find_package(Threads REQUIRED)
xbuffer_public_test(test_model)
xbuffer_public_test(test_debug)
target_compile_definitions(test_debug PRIVATE XBUFFER_DEBUG=1)
