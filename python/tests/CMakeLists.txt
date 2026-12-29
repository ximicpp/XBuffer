# Python needs a little-endian host, and so does the program that writes its code.
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    return()
endif()

# The generator of the Python modules. test_python_generator.cpp says how to write the committed files again.
add_executable(test_python_generator test_python_generator.cpp)
target_link_libraries(test_python_generator PRIVATE XBuffer::python XBuffer::evolution)
add_executable(xbuffer_example_generate_python ../examples/generate.cpp)
target_link_libraries(xbuffer_example_generate_python PRIVATE XBuffer::python)
foreach(program test_python_generator xbuffer_example_generate_python)
    if(MSVC)
        target_compile_options(${program} PRIVATE /W3)
    else()
        target_compile_options(${program} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
    endif()
endforeach()
add_test(NAME test_python_generator
    COMMAND test_python_generator ${CMAKE_CURRENT_SOURCE_DIR}/kitchen.py ${CMAKE_CURRENT_SOURCE_DIR}/../examples/messages.py)
set_tests_properties(test_python_generator PROPERTIES LABELS "python")

# The tests in Python load the libraries of the C# tests, and have to be able to: not in a program for another machine, and not
# with a sanitizer, which has to be in the process from the start (../README.md).
find_package(Python3 3.11 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT XBUFFER_CORE_LIBRARY STREQUAL "SHARED" OR CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    return()
endif()
add_custom_target(xbuffer_python_tests ALL)
add_dependencies(xbuffer_python_tests xbuffer_peer xbuffer_example_game)
set(examples ${CMAKE_CURRENT_SOURCE_DIR}/../examples)
function(xbuffer_python_test name directory)
    add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} -W error ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS "python"
        ENVIRONMENT "XBUFFER_CORE=${CMAKE_BINARY_DIR}/csharp/${directory}/lib/$<TARGET_FILE_NAME:xbuffer_core>;PYTHONPATH=${PROJECT_SOURCE_DIR}/python;PYTHONDONTWRITEBYTECODE=1")
endfunction()
xbuffer_python_test(test_python_same tests ${CMAKE_CURRENT_SOURCE_DIR}/test_same.py)
xbuffer_python_test(test_python_use tests ${CMAKE_CURRENT_SOURCE_DIR}/test_use.py)
xbuffer_python_test(example_python_world examples ${examples}/world.py)
xbuffer_python_test(example_python_shared examples ${examples}/shared.py $<TARGET_FILE:xbuffer_example_game>)
