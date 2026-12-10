# A consumer of an installed XBuffer package: the vcpkg port and the Conan recipe
# (packaging/README.md) both build and run it to check the package works.
cmake_minimum_required(VERSION 3.20)
project(xbuffer_test_consumer LANGUAGES CXX)

find_package(XBuffer CONFIG REQUIRED)

add_executable(xbuffer_test_consumer main.cpp)
target_link_libraries(xbuffer_test_consumer PRIVATE XBuffer::xbuffer)
