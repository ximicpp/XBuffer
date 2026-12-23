# The generator of the C# code. test_csharp_generator.cpp says how to write the
# committed file again.
add_executable(test_csharp_generator test_csharp_generator.cpp)
configure_xbuffer_target(test_csharp_generator)
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(test_csharp_generator PRIVATE /W3)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    target_compile_options(test_csharp_generator PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion)
endif()
add_test(NAME test_csharp_generator
    COMMAND test_csharp_generator ${CMAKE_CURRENT_SOURCE_DIR}/Messages/Messages.g.cs
        ${CMAKE_CURRENT_SOURCE_DIR}/../examples/world/World.g.cs)
set_tests_properties(test_csharp_generator PROPERTIES LABELS "csharp")

# The native library has no big-endian build.
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    return()
endif()
add_subdirectory(../native native)
set_target_properties(xbuffer_core PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin/$<CONFIG>)
if(XBUFFER_CORE_LIBRARY STREQUAL "STATIC" AND NOT APPLE)
    # The library and a test are one program: the same switches in both. (On
    # Apple systems the library keeps its own code to itself.)
    target_compile_definitions(xbuffer_core PUBLIC XBUFFER_SCRUB_PADDING=1)
endif()
add_subdirectory(native native-tests)
