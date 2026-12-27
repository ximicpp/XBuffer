# The message format of include/xbuffer/, seen by a second implementation: checker.hpp, its test, and a program that checks
# a file of messages. fingerprints.cpp is compiled in tests/api; test_samples and test_format in tests/public hold samples/ and
# frames.hpp against the library. And the bytes of deltas, which the library writes and reads in two ways.
function(xbuffer_format_program name)
    add_executable(${name} ${name}.cpp)
    target_compile_features(${name} PRIVATE cxx_std_20)
    # The programs count in 64 bits, which is only right on 64-bit hosts: no warnings about conversions on others.
    if(MSVC)
        target_compile_options(${name} PRIVATE /W3 $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>:/wd4244>)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Wshadow $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>:-Wconversion>)
    endif()
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
endfunction()

xbuffer_format_program(test_checker)
add_test(NAME test_checker COMMAND test_checker)
xbuffer_format_program(check_messages)

xbuffer_format_program(test_delta_blocks)
target_link_libraries(test_delta_blocks PRIVATE XBuffer::big_endian)   # a big-endian host needs it
add_test(NAME test_delta_blocks COMMAND test_delta_blocks)
