cmake_minimum_required(VERSION 3.20)
project(test_package LANGUAGES CXX)

find_package(XBuffer CONFIG REQUIRED)

add_executable(xbuffer_test_consumer test_package.cpp)
target_link_libraries(xbuffer_test_consumer PRIVATE XBuffer::xbuffer)
target_compile_features(xbuffer_test_consumer PRIVATE cxx_std_20)
