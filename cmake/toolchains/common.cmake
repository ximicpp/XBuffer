# The end of the other files here, not a target itself.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# CTest runs Windows programs through wine when it is installed. For 64-bit programs the 64-bit loader (Debian and
# Ubuntu keep it out of PATH): the 32-bit one starts them as another process and exits with 0 when the kernel ends
# that one for lack of memory, so CTest would count the test as passed.
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "X86")
    find_program(XBUFFER_WINE NAMES wine wine64)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    find_program(XBUFFER_WINE NAMES wine64 wine HINTS /usr/lib/wine)
endif()
if(XBUFFER_WINE)
    set(CMAKE_CROSSCOMPILING_EMULATOR "${XBUFFER_WINE}")
endif()
