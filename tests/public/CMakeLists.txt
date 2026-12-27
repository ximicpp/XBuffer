# Tests of include/xbuffer/ through its public interface. The same sources also run on 2.x, through on_2x.hpp: that is how
# they were tested before the new library could run them. INTENDED_DIFFERENCES.md says where the two differ.
#
# Each test is a program test_NAME on the new library and test_NAME_on_2x. As long as the library is being written, a test
# only runs once it is in `linking`; the others are compiled, so that they follow the interface.
set(linking test_model test_damaged_messages)
set(XBUFFER_2X_DIR ${PROJECT_SOURCE_DIR} CACHE PATH "The checkout of 2.x that the tests of the public interface also run on")

function(xbuffer_public_options target)
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3 /Zc:preprocessor /Zc:__cplusplus /permissive- /bigobj)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# xbuffer_public_test(NAME [NEW_ONLY] [ARGUMENTS argument...])   NEW_ONLY: about something that 2.x does not have
function(xbuffer_public_test name)
    cmake_parse_arguments(test "NEW_ONLY" "" "ARGUMENTS" ${ARGN})
    if(name IN_LIST linking)
        add_executable(${name} ${name}.cpp)
        add_test(NAME ${name} COMMAND ${name} ${test_ARGUMENTS})
    else()
        add_library(${name} OBJECT ${name}.cpp)
    endif()
    xbuffer_public_options(${name})
    target_link_libraries(${name} PRIVATE XBuffer::transact XBuffer::delta)
    if(NOT MSVC)
        target_compile_options(${name} PRIVATE -Wpedantic -Wshadow -Wconversion)
    endif()
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
    if(NOT test_NEW_ONLY)
        add_executable(${name}_on_2x ${name}.cpp)
        xbuffer_public_options(${name}_on_2x)
        target_include_directories(${name}_on_2x SYSTEM PRIVATE ${XBUFFER_2X_DIR})
        # A type for players needs it in 2.x.
        target_compile_definitions(${name}_on_2x PRIVATE TEST_ON_2X=1 XBUFFER_SCRUB=1)
        add_test(NAME ${name}_on_2x COMMAND ${name}_on_2x ${test_ARGUMENTS})
    endif()
endfunction()

xbuffer_public_test(test_model)
xbuffer_public_test(test_damaged_messages NEW_ONLY)
