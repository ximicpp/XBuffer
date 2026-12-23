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
    COMMAND test_csharp_generator ${CMAKE_CURRENT_SOURCE_DIR}/Messages/Messages.g.cs)
set_tests_properties(test_csharp_generator PROPERTIES LABELS "csharp")

# The native library against XBuffer<T> (native/test_native_core.cpp) and with
# the messages of earlier releases. It has no big-endian build.
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    return()
endif()
add_subdirectory(../native native)
set_target_properties(xbuffer_core PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin/$<CONFIG>)
foreach(name test_native_core test_native_corpus)
    add_executable(${name} native/${name}.cpp)
    configure_xbuffer_target(${name})
    target_link_libraries(${name} PRIVATE xbuffer_core)
endforeach()
# Every edit of every type is a template here: a full -O3 takes minutes.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    set_source_files_properties(native/test_native_core.cpp native/test_native_corpus.cpp
        PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-O1>")
endif()
file(GLOB corpora CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tests/compat/corpus/*.xcorpus)
add_test(NAME test_native_core COMMAND test_native_core)
add_test(NAME test_native_corpus COMMAND test_native_corpus ${corpora})
add_test(NAME test_csharp_corpus_types
    COMMAND test_native_corpus --csharp ${CMAKE_CURRENT_SOURCE_DIR}/Messages/Corpus.g.cs)
set_tests_properties(test_native_core test_native_corpus test_csharp_corpus_types PROPERTIES LABELS "csharp")

# The libraries of the C# tests (Tests.csproj), side by side in lib/:
#   cmake --build build --target xbuffer_peer
#   dotnet run --project csharp/tests/Tests.csproj -c Release
add_library(xbuffer_peer SHARED EXCLUDE_FROM_ALL native/peer.cpp)
configure_xbuffer_target(xbuffer_peer)
set_target_properties(xbuffer_peer PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
add_dependencies(xbuffer_peer xbuffer_core)
add_custom_command(TARGET xbuffer_peer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/lib
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:xbuffer_core> $<TARGET_FILE:xbuffer_peer> ${CMAKE_CURRENT_BINARY_DIR}/lib
    VERBATIM)
