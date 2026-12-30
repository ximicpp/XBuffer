# The targets of the headers in include/xbuffer/: XBuffer::core for a program that uses the core alone, and one target for
# each extension in include/xbuffer/ext/, which brings the core along.
#
# Two headers there have no target and are not installed: untyped.hpp is for the native library of C# and Python alone, and
# big_endian.hpp is still that of v3/native.
set(XBUFFER_TARGETS "")
function(xbuffer_header_target name)
    string(TOUPPER ${name} suffix)
    set(target XBuffer_${suffix})
    set(XBUFFER_TARGETS ${XBUFFER_TARGETS} ${target} PARENT_SCOPE)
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

xbuffer_header_target(handshake core)
xbuffer_header_target(evolution core)
xbuffer_header_target(fixed core)
xbuffer_header_target(transact core)
xbuffer_header_target(delta transact)
xbuffer_header_target(share core)
xbuffer_header_target(csharp core)
xbuffer_header_target(python csharp)
# What is installed of include/xbuffer/ext/: those that work, and the two headers that transact and delta include.
set(XBUFFER_EXTENSIONS handshake evolution fixed transact delta share csharp python reflection changes delta_blocks PARENT_SCOPE)
if(XBUFFER_HAS_REFLECTION)   # cmake/XBufferToolchain.cmake
    xbuffer_header_target(reflection core)
    target_compile_features(XBuffer_REFLECTION INTERFACE cxx_std_26)
    target_compile_options(XBuffer_REFLECTION INTERFACE ${XBUFFER_REFLECTION_OPTIONS})
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_link_options(XBuffer_REFLECTION INTERFACE -stdlib=libc++)
    endif()
    if(XBUFFER_REFLECTION_LIBCXX)
        target_include_directories(XBuffer_REFLECTION SYSTEM INTERFACE
            "$<BUILD_INTERFACE:${XBUFFER_REFLECTION_LIBCXX}/include/c++/v1>")
        target_link_directories(XBuffer_REFLECTION INTERFACE "$<BUILD_INTERFACE:${XBUFFER_REFLECTION_LIBCXX}/lib>")
    endif()
endif()
set(XBUFFER_TARGETS ${XBUFFER_TARGETS} PARENT_SCOPE)
