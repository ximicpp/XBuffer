# The C interface of the native library (../../native) against XBuffer<T>, and the types that it makes at run time; and the C++
# side of the C# tests.
add_executable(test_native_core test_native_core.cpp)
target_link_libraries(test_native_core PRIVATE xbuffer_core xbuffer_headers)
add_executable(test_made_types test_made_types.cpp)
target_link_libraries(test_made_types PRIVATE xbuffer_headers)
foreach(test test_native_core test_made_types)
    if(MSVC)
        target_compile_options(${test} PRIVATE /W3)
    else()
        target_compile_options(${test} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
    endif()
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES LABELS "csharp")
endforeach()
# Windows finds the DLL beside the program. A build of ../../native alone has its programs in one place already.
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set_target_properties(xbuffer_core test_native_core PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin/$<CONFIG>)
endif()

# Both libraries of the C# tests (../Tests.csproj) side by side in <build>/csharp/tests/lib:
#   cmake --build build --target xbuffer_peer
#   dotnet run --project csharp/tests/Tests.csproj -c Release
set(lib ${CMAKE_BINARY_DIR}/csharp/tests/lib)
add_library(xbuffer_peer ${XBUFFER_CORE_LIBRARY} peer.cpp)
target_link_libraries(xbuffer_peer PRIVATE xbuffer_headers XBuffer::csharp XBuffer::evolution)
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
