# The targets of the headers in include/xbuffer/: XBuffer::core for a program that uses the core alone, and one target for
# each extension in include/xbuffer/ext/, which brings the core along. docs/rewrite/API.md lists them.
function(xbuffer_header_target name)
    string(TOUPPER ${name} suffix)
    set(target XBuffer_${suffix})
    add_library(${target} INTERFACE)
    add_library(XBuffer::${name} ALIAS ${target})
    set_target_properties(${target} PROPERTIES EXPORT_NAME ${name})
    foreach(dependency IN LISTS ARGN)
        target_link_libraries(${target} INTERFACE XBuffer::${dependency})
    endforeach()
endfunction()

xbuffer_header_target(core)
target_include_directories(XBuffer_CORE INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>")
target_compile_features(XBuffer_CORE INTERFACE cxx_std_20)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # __VA_OPT__ in XBUFFER_RECORD needs the conforming preprocessor.
    target_compile_options(XBuffer_CORE INTERFACE /Zc:preprocessor /Zc:__cplusplus /permissive-)
elseif(CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    target_compile_options(XBuffer_CORE INTERFACE /Zc:__cplusplus /permissive-)
endif()

xbuffer_header_target(transact core)
xbuffer_header_target(delta transact)
xbuffer_header_target(handshake core)
xbuffer_header_target(evolution core)
xbuffer_header_target(fixed core)
xbuffer_header_target(big_endian core)
target_compile_definitions(XBuffer_BIG_ENDIAN INTERFACE XBUFFER_BIG_ENDIAN=1)
if(XBUFFER_CXX_STANDARD STREQUAL "26")   # only a compiler with C++26 reflection can use it
    xbuffer_header_target(reflection core)
    xbuffer_configure_reflection(XBuffer_REFLECTION)
endif()
