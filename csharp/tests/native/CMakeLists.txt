# The C interface of the native library (../../native) against XBuffer<T>; and
# the C++ side of the C# tests.
add_executable(test_native_core test_native_core.cpp)
target_link_libraries(test_native_core PRIVATE xbuffer_core xbuffer_headers)
add_test(NAME test_native_core COMMAND test_native_core)
set_target_properties(test_native_core PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin/$<CONFIG>)  # with the DLL
set_tests_properties(test_native_core PROPERTIES LABELS "csharp")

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
