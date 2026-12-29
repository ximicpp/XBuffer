# Tests of include/xbuffer/ext/ through its public interface. support.hpp and the other headers that they share with the tests of
# the core are in tests/public.
#
# xbuffer_extension_test(NAME EXTENSION...)   NAME.cpp with the targets of these extensions
function(xbuffer_extension_options name)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/tests/public)
    foreach(extension IN LISTS ARGN)
        target_link_libraries(${name} PRIVATE XBuffer::${extension})
    endforeach()
    # The tests count in 64 bits, which is only right on 64-bit hosts: no warnings about conversions on others.
    if(MSVC)
        target_compile_options(${name} PRIVATE /W3 /bigobj $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>:/wd4244>)
    else()
        target_compile_options(${name} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>:-Wconversion>)
    endif()
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
endfunction()
function(xbuffer_extension_test name)
    add_executable(${name} ${name}.cpp)
    add_test(NAME ${name} COMMAND ${name})
    xbuffer_extension_options(${name} ${ARGN})
endfunction()

xbuffer_extension_test(test_handshake handshake evolution)
# Until the core has XOptional this one is only compiled.
add_library(test_fixed OBJECT test_fixed.cpp)
xbuffer_extension_options(test_fixed fixed evolution)
