# What the scripts of contrib/debugger show, under each debugger that is there. Not under macOS, which asks the user first.
set(kits "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/Debuggers/x64")
find_program(XBUFFER_GDB gdb)
find_program(XBUFFER_LLDB NAMES lldb-20 lldb-19 lldb-18 lldb)
find_program(XBUFFER_CDB cdb PATHS "${kits}")
if(CMAKE_CROSSCOMPILING OR CMAKE_CXX_FLAGS MATCHES "fsanitize" OR
   NOT (MSVC AND XBUFFER_CDB OR CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (XBUFFER_GDB OR XBUFFER_LLDB)))
    return()
endif()

add_executable(debugger_program program.cpp)
target_link_libraries(debugger_program PRIVATE XBuffer::core)
if(MSVC)
    target_compile_options(debugger_program PRIVATE /Zi /Od)
    target_link_options(debugger_program PRIVATE /DEBUG)
else()
    target_compile_options(debugger_program PRIVATE -g -O0)
endif()

set(scripts "${PROJECT_SOURCE_DIR}/contrib/debugger")
set(check "${CMAKE_CURRENT_SOURCE_DIR}/check.py")
if(MSVC)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME debugger_cdb COMMAND ${Python3_EXECUTABLE} ${check} ${XBUFFER_CDB} ${scripts}/xbuffer.natvis
        $<TARGET_FILE:debugger_program>)
    set(tests debugger_cdb)
else()
    if(XBUFFER_GDB)
        add_test(NAME debugger_gdb COMMAND ${XBUFFER_GDB} -nx -batch -x ${scripts}/xbuffer_gdb.py -x ${check}
            $<TARGET_FILE:debugger_program>)
        list(APPEND tests debugger_gdb)
    endif()
    if(XBUFFER_LLDB)
        add_test(NAME debugger_lldb COMMAND ${XBUFFER_LLDB} -x -b
            -o "command script import ${scripts}/xbuffer_lldb.py" -o "command script import ${check}"
            $<TARGET_FILE:debugger_program>)
        list(APPEND tests debugger_lldb)
    endif()
endif()
set_tests_properties(${tests} PROPERTIES TIMEOUT 120
    PASS_REGULAR_EXPRESSION "debugger display: passed"
    SKIP_REGULAR_EXPRESSION "debugger display: cannot run the program")
