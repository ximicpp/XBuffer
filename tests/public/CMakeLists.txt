# Tests of include/xbuffer/ through its public interface. The same sources also run on 2.x, through on_2x.hpp: that is how
# they were tested before the new library could run them. INTENDED_DIFFERENCES.md says where the two differ.
#
# Each test is a program test_NAME on the new library and test_NAME_on_2x. As long as the library is being written, a test
# only runs once it is in `linking`; the others are compiled, so that they follow the interface.
set(linking test_buffer test_damaged_messages test_model test_no_memory test_operations test_receive)
set(XBUFFER_2X_DIR ${PROJECT_SOURCE_DIR} CACHE PATH "The checkout of 2.x that the tests of the public interface also run on")

function(xbuffer_public_options target)
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3 /Zc:preprocessor /Zc:__cplusplus /permissive- /bigobj)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# xbuffer_public_test(NAME [SOURCE file] [NEW_ONLY] [TRANSACT] [FAILING_MEMORY] [ARGUMENTS argument...])
#   SOURCE          NAME.cpp if it is left out
#   NEW_ONLY        about something that 2.x does not have
#   TRANSACT        uses the extension; the others are built with the core alone
#   FAILING_MEMORY  takes the heap away from the library, where the linker can do that: failing_memory.hpp
function(xbuffer_public_test name)
    cmake_parse_arguments(test "NEW_ONLY;TRANSACT;FAILING_MEMORY" "SOURCE" "ARGUMENTS" ${ARGN})
    if(NOT test_SOURCE)
        set(test_SOURCE ${name}.cpp)
    endif()
    if(name IN_LIST linking)
        add_executable(${name} ${test_SOURCE})
        add_test(NAME ${name} COMMAND ${name} ${test_ARGUMENTS})
    else()
        add_library(${name} OBJECT ${test_SOURCE})
    endif()
    xbuffer_public_options(${name})
    target_link_libraries(${name} PRIVATE XBuffer::core)
    if(test_TRANSACT)
        target_link_libraries(${name} PRIVATE XBuffer::transact)
        target_compile_definitions(${name} PRIVATE TEST_WITH_TRANSACT=1)
    endif()
    if(test_FAILING_MEMORY AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_definitions(${name} PRIVATE TEST_FAILING_MEMORY=1)
        target_link_options(${name} PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc)
    endif()
    if(NOT MSVC)
        target_compile_options(${name} PRIVATE -Wpedantic -Wshadow -Wconversion)
    endif()
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
    if(NOT test_NEW_ONLY)
        add_executable(${name}_on_2x ${test_SOURCE})
        xbuffer_public_options(${name}_on_2x)
        target_include_directories(${name}_on_2x SYSTEM PRIVATE ${XBUFFER_2X_DIR})
        # A type for players needs it in 2.x.
        target_compile_definitions(${name}_on_2x PRIVATE TEST_ON_2X=1 XBUFFER_SCRUB=1)
        if(test_TRANSACT)
            target_compile_definitions(${name}_on_2x PRIVATE TEST_WITH_TRANSACT=1)
        endif()
        if(NOT MSVC)
            target_compile_options(${name}_on_2x PRIVATE -O1)  # 2.x takes minutes with more
        endif()
        add_test(NAME ${name}_on_2x COMMAND ${name}_on_2x ${test_ARGUMENTS})
    endif()
endfunction()

xbuffer_public_test(test_buffer FAILING_MEMORY)
xbuffer_public_test(test_buffer_transact SOURCE test_buffer.cpp TRANSACT FAILING_MEMORY)
xbuffer_public_test(test_operations)
xbuffer_public_test(test_damaged_messages NEW_ONLY)
xbuffer_public_test(test_model)
xbuffer_public_test(test_no_memory NEW_ONLY FAILING_MEMORY)
xbuffer_public_test(test_receive FAILING_MEMORY)
