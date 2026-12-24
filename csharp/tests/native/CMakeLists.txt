# The native library (../../native) against XBuffer<T> and with the messages
# of earlier releases; a buffer whose message type is known only at run time;
# and the C++ side of the C# tests.
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
foreach(name test_native_core test_native_corpus test_runtime_root)
    add_executable(${name} ${name}.cpp)
    if(COMMAND configure_xbuffer_target)
        configure_xbuffer_target(${name})
    endif()
    target_link_libraries(${name} PRIVATE xbuffer_core xbuffer_headers)
endforeach()
# Every edit of every type is a template here: a full -O3 takes minutes.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    set_source_files_properties(test_native_core.cpp test_native_corpus.cpp
        PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-O1>")
endif()
# They have more functions than MSVC's plain object format has sections for (C1128 with Visual Studio 2022).
if(MSVC)
    set_source_files_properties(test_native_core.cpp test_native_corpus.cpp PROPERTIES COMPILE_OPTIONS /bigobj)
endif()
file(GLOB corpora CONFIGURE_DEPENDS ${root}/tests/compat/corpus/*.xcorpus)
add_test(NAME test_native_core COMMAND test_native_core)
add_test(NAME test_runtime_root COMMAND test_runtime_root)
add_test(NAME test_native_corpus COMMAND test_native_corpus ${corpora})
add_test(NAME test_csharp_corpus_types
    COMMAND test_native_corpus --csharp ${CMAKE_CURRENT_SOURCE_DIR}/../Messages/Corpus.g.cs)
set_tests_properties(test_native_core test_native_corpus test_csharp_corpus_types test_runtime_root PROPERTIES LABELS "csharp")

# Both libraries of the C# tests (../Tests.csproj) side by side in
# <build>/csharp/tests/lib:
#   cmake --build build --target xbuffer_peer
#   dotnet run --project csharp/tests/Tests.csproj -c Release
set(lib ${CMAKE_BINARY_DIR}/csharp/tests/lib)
add_library(xbuffer_peer ${XBUFFER_CORE_LIBRARY} peer.cpp)
target_link_libraries(xbuffer_peer PRIVATE xbuffer_headers)
set_target_properties(xbuffer_peer PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LINK_DEPENDS $<TARGET_FILE:xbuffer_core>    # copied again with every new core
    EXCLUDE_FROM_ALL ON)
add_dependencies(xbuffer_peer xbuffer_core)
add_custom_command(TARGET xbuffer_peer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${lib}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:xbuffer_core> $<TARGET_FILE:xbuffer_peer> ${lib}
    VERBATIM)
