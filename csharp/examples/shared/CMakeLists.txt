# The C++ library of the example, with the native library of the C# version
# beside it in <build>/csharp/examples/lib.
set(lib ${CMAKE_BINARY_DIR}/csharp/examples/lib)
add_library(xbuffer_example_game SHARED game.cpp)
target_link_libraries(xbuffer_example_game PRIVATE XBuffer::share XBuffer::delta)
set_target_properties(xbuffer_example_game PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LINK_DEPENDS $<TARGET_FILE:xbuffer_core>)
add_dependencies(xbuffer_example_game xbuffer_core)
add_custom_command(TARGET xbuffer_example_game POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${lib}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:xbuffer_core> $<TARGET_FILE:xbuffer_example_game> ${lib}
    VERBATIM)
