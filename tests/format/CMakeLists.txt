# The message format of include/xbuffer/, seen by a second implementation: checker.hpp, its test, and a program that checks
# a file of messages. fingerprints.cpp is compiled in tests/api. And the bytes of deltas, which the library writes and reads
# in two ways.
function(xbuffer_format_program name)
    add_executable(${name} ${name}.cpp)
    target_compile_features(${name} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W3)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)   # the programs count in 64 bits, which is only right on 64-bit hosts
            target_compile_options(${name} PRIVATE -Wconversion)
        endif()
    endif()
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
endfunction()

xbuffer_format_program(test_checker)
add_test(NAME test_checker COMMAND test_checker)
xbuffer_format_program(check_messages)

xbuffer_format_program(test_delta_blocks)
target_link_libraries(test_delta_blocks PRIVATE XBuffer::core)
add_test(NAME test_delta_blocks COMMAND test_delta_blocks)
