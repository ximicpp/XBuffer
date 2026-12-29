# The C interface of the native library (../../native) against XBuffer<T>; and
# the C++ side of the C# tests.
add_executable(test_native_core test_native_core.cpp)
target_link_libraries(test_native_core PRIVATE xbuffer_core xbuffer_headers)
add_test(NAME test_native_core COMMAND test_native_core)
# A buffer that both libraries change in the same memory (xbuffer/ext/share.hpp).
add_executable(test_share test_share.cpp)
target_link_libraries(test_share PRIVATE xbuffer_core xbuffer_headers)
add_test(NAME test_share COMMAND test_share)
add_test(NAME test_share_destroy COMMAND test_share destroy)
set_tests_properties(test_share_destroy PROPERTIES
    PASS_REGULAR_EXPRESSION "XBuffer: a shared buffer is destroyed inside an Edit of C#")
set_tests_properties(test_native_core test_share test_share_destroy PROPERTIES LABELS "csharp")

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
