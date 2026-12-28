# bench/README.md says how to build and run this.
cmake_minimum_required(VERSION 3.20)
project(slg_bench LANGUAGES CXX)

get_filename_component(_repository "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(XBUFFER_ROOT "${_repository}" CACHE PATH "XBuffer checkout to measure")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(slg_bench bench/slg_bench.cpp)
target_include_directories(slg_bench PRIVATE include adapters bench "${XBUFFER_ROOT}/include")
target_compile_definitions(slg_bench PRIVATE SLG_WITH_XBUFFER=1)

# The other formats take part if they are found. Their paths can be given: -DZPP_BITS_INCLUDE=...
find_path(CEREAL_INCLUDE cereal/cereal.hpp)
find_path(ZPP_BITS_INCLUDE zpp_bits.h)
find_path(CISTA_INCLUDE cista/serialization.h)
find_path(ZSTD_INCLUDE zstd.h)
find_library(ZSTD_LIB zstd)
foreach(format CEREAL ZPP_BITS CISTA)
  if(${format}_INCLUDE)
    target_include_directories(slg_bench SYSTEM PRIVATE "${${format}_INCLUDE}")
    target_compile_definitions(slg_bench PRIVATE SLG_WITH_${format}=1)
  endif()
endforeach()
if(ZSTD_INCLUDE AND ZSTD_LIB)
  target_include_directories(slg_bench SYSTEM PRIVATE "${ZSTD_INCLUDE}")
  target_link_libraries(slg_bench PRIVATE "${ZSTD_LIB}")
  target_compile_definitions(slg_bench PRIVATE SLG_WITH_COMPRESSION=1)
endif()

set(_generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${_generated}")
target_include_directories(slg_bench SYSTEM PRIVATE "${_generated}")
find_package(Protobuf QUIET)
if(Protobuf_FOUND)
  add_custom_command(OUTPUT "${_generated}/slg.pb.cc" "${_generated}/slg.pb.h"
    COMMAND "${Protobuf_PROTOC_EXECUTABLE}" "--cpp_out=${_generated}" -I "${CMAKE_CURRENT_SOURCE_DIR}/schema"
            "${CMAKE_CURRENT_SOURCE_DIR}/schema/slg.proto"
    DEPENDS schema/slg.proto)
  target_sources(slg_bench PRIVATE "${_generated}/slg.pb.cc")
  target_link_libraries(slg_bench PRIVATE protobuf::libprotobuf)
  target_compile_definitions(slg_bench PRIVATE SLG_WITH_PROTOBUF=1)
endif()
find_path(FLATBUFFERS_INCLUDE flatbuffers/flatbuffers.h)
find_program(FLATC flatc)
if(FLATBUFFERS_INCLUDE AND FLATC)
  add_custom_command(OUTPUT "${_generated}/slg_generated.h"
    COMMAND "${FLATC}" --cpp -o "${_generated}" "${CMAKE_CURRENT_SOURCE_DIR}/schema/slg.fbs"
    DEPENDS schema/slg.fbs)
  target_sources(slg_bench PRIVATE "${_generated}/slg_generated.h")
  target_include_directories(slg_bench SYSTEM PRIVATE "${FLATBUFFERS_INCLUDE}")
  target_compile_definitions(slg_bench PRIVATE SLG_WITH_FLATBUFFERS=1)
endif()

get_target_property(_formats slg_bench COMPILE_DEFINITIONS)
message(STATUS "slg_bench: ${_formats}")
