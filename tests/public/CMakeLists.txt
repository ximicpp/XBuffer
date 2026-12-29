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
xbuffer_public_test(test_buffer HEAP)
xbuffer_public_test(test_buffer_bare SOURCE test_buffer.cpp HEAP BARE)
xbuffer_public_test(test_damaged_messages)
xbuffer_public_test(test_maps HEAP)
xbuffer_public_test(test_model)
xbuffer_public_test(test_no_memory HEAP)
xbuffer_public_test(test_operations)
xbuffer_public_test(test_operations_bare SOURCE test_operations.cpp BARE)
xbuffer_public_test(test_receive HEAP)
xbuffer_public_test(test_receive_bare SOURCE test_receive.cpp HEAP BARE)
xbuffer_public_test(test_same_bytes)
xbuffer_public_test(test_threads)
xbuffer_public_test(test_traces HEAP)
xbuffer_public_test(test_wide_records)

# A program and two shared libraries, with hidden symbols and each with its own heap.
if(NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-static")   # a static program loads no library
    foreach(side IN ITEMS side_a side_b)
        add_library(test_libraries_${side} SHARED library_side.cpp)
        target_compile_definitions(test_libraries_${side} PRIVATE SIDE_NAME=${side})
    endforeach()
    add_executable(test_libraries test_libraries.cpp)
    target_link_libraries(test_libraries PRIVATE test_libraries_side_a test_libraries_side_b)
    add_test(NAME test_libraries COMMAND test_libraries)
    foreach(target IN ITEMS test_libraries test_libraries_side_a test_libraries_side_b)
        xbuffer_public_options(${target})
        target_link_libraries(${target} PRIVATE XBuffer::core)
        set_target_properties(${target} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
        if(NOT CMAKE_CXX_FLAGS MATCHES "fsanitize")   # the runtime of a sanitizer calls these functions itself
            xbuffer_public_heap(${target} malloc realloc free)
        endif()
    endforeach()
else()
    add_library(test_libraries OBJECT test_libraries.cpp library_side.cpp)
    target_compile_definitions(test_libraries PRIVATE SIDE_NAME=side_a)
    target_link_libraries(test_libraries PRIVATE XBuffer::core)
    xbuffer_public_options(test_libraries)
endif()

# Two files of one program include the library: with the same settings they link, with different ones they do not.
add_library(test_second_file OBJECT two_files.cpp)
add_executable(test_two_files two_files.cpp $<TARGET_OBJECTS:test_second_file>)
add_executable(test_settings_differ EXCLUDE_FROM_ALL two_files.cpp $<TARGET_OBJECTS:test_second_file>)
target_compile_definitions(test_second_file PRIVATE FUNCTION=second)
target_compile_definitions(test_two_files PRIVATE FUNCTION=main)
target_compile_definitions(test_settings_differ PRIVATE FUNCTION=main XBUFFER_DEBUG=2)
foreach(target IN ITEMS test_second_file test_two_files test_settings_differ)
    xbuffer_public_options(${target})
    target_link_libraries(${target} PRIVATE XBuffer::core XBuffer::evolution XBuffer::fixed XBuffer::handshake XBuffer::share)
endforeach()
add_test(NAME test_two_files COMMAND test_two_files)
if(MSVC OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME test_settings_differ
             COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target test_settings_differ)
    set_tests_properties(test_settings_differ PROPERTIES
                         PASS_REGULAR_EXPRESSION "XBUFFER_settings_differ_between_files|mismatch detected for 'XBUFFER_DEBUG'")
endif()
