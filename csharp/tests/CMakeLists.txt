# C# needs a little-endian host, and so does the program that writes its code.
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    return()
endif()

# The generator of the C# code. test_csharp_generator.cpp says how to write the
# committed files again.
add_executable(test_csharp_generator test_csharp_generator.cpp)
target_link_libraries(test_csharp_generator PRIVATE XBuffer::csharp XBuffer::evolution)
if(MSVC)
    target_compile_options(test_csharp_generator PRIVATE /W3)
else()
    target_compile_options(test_csharp_generator PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
endif()
add_test(NAME test_csharp_generator
    COMMAND test_csharp_generator ${CMAKE_CURRENT_SOURCE_DIR}/Messages/Messages.g.cs
        ${CMAKE_CURRENT_SOURCE_DIR}/../examples/world/World.g.cs)
set_tests_properties(test_csharp_generator PROPERTIES LABELS "csharp")

add_subdirectory(../native native)
add_subdirectory(native native-tests)
# One world that C++ and C# change (../examples/shared).
add_subdirectory(../examples/shared example)
