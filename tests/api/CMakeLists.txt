# The interface of include/xbuffer/: every header by itself, programs written against it, the fingerprints of
# docs/FINGERPRINT.md, and what must not compile. Everything here is compiled and nothing is linked.
set(extensions XBuffer::csharp XBuffer::delta XBuffer::evolution XBuffer::fixed XBuffer::handshake XBuffer::share
    XBuffer::transact)
function(xbuffer_api_objects name)
    add_library(${name} OBJECT ${ARGN})
    target_link_libraries(${name} PRIVATE ${extensions})
    if(MSVC)
        target_compile_options(${name} PRIVATE /W3)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
    endif()
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
endfunction()

set(alone "")
file(GLOB headers RELATIVE ${PROJECT_SOURCE_DIR}/include CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/include/xbuffer/*.hpp)
list(APPEND headers xbuffer/ext/changes.hpp xbuffer/ext/csharp.hpp xbuffer/ext/delta.hpp xbuffer/ext/delta_blocks.hpp xbuffer/ext/evolution.hpp
    xbuffer/ext/fixed.hpp xbuffer/ext/handshake.hpp xbuffer/ext/python.hpp xbuffer/ext/share.hpp xbuffer/ext/transact.hpp
    xbuffer/ext/untyped.hpp)
foreach(header IN LISTS headers)
    string(MAKE_C_IDENTIFIER ${header} name)
    file(CONFIGURE OUTPUT ${name}.cpp CONTENT "#include <${header}>\n#include <${header}>\n")
    list(APPEND alone ${CMAKE_CURRENT_BINARY_DIR}/${name}.cpp)
endforeach()
xbuffer_api_objects(api_headers ${alone})
set(programs calls.cpp samples/gameserver.cpp samples/map_server.cpp)
xbuffer_api_objects(api_programs ${programs} names.cpp types.cpp)
xbuffer_api_objects(api_fingerprints ../format/fingerprints.cpp)
# Every header once more as many clients build, without exceptions and without RTTI.
xbuffer_api_objects(api_bare ${alone} ${programs})
xbuffer_disable_exceptions(api_bare)
target_compile_options(api_bare PRIVATE $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
# The same types without their XBUFFER_RECORD lines, and records with a line that C++26 reflection sees the same way.
function(xbuffer_reflected target)
    target_link_libraries(${target} PRIVATE XBuffer::reflection)
    target_compile_options(${target} PRIVATE -include ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/reflected.hpp)
endfunction()
if(TARGET XBuffer::reflection)
    xbuffer_api_objects(api_reflected
        ${programs} names.cpp types.cpp ../format/fingerprints.cpp)
    xbuffer_reflected(api_reflected)
    xbuffer_api_objects(api_reflection reflection.cpp)
    target_link_libraries(api_reflection PRIVATE XBuffer::reflection)
endif()

# CASE|ERROR: the build of refused.cpp with -DCASE_<CASE> prints ERROR; `none` builds. Cases that are about the fields of a
# record are also built with C++26 reflection.
set(refused_reflected none const_field pointer base_class bit_field packed aligned_field contains_itself client_padding)
set(refused
    "none|"
    "float_key|XMap: a key is an integer"
    "bool_key|XMap: a key is an integer"
    "no_record|this record has no XBUFFER_RECORD line"
    "no_message|this message has no XBUFFER_MESSAGE line"
    "bad_name|a name is 1 to 255 ASCII characters"
    "open_enum|an enum in a record names its underlying type"
    "char_enum|the underlying type of an enum is an integer"
    "const_field|a field is not const or volatile"
    "wide_character|a field is an integer of up to 8 bytes"
    "pointer|a field is an integer of up to 8 bytes"
    "missing_field|it lists every field of the record"
    "missing_last_field|it lists every field of the record"
    "missing_small_field|it lists every field of the record"
    "field_order|it lists every field once, in the order of the record"
    "field_twice|it lists every field once, in the order of the record"
    "base_class|a plain struct without a base class"
    "bit_field|no bit-fields, no packing and no alignas"
    "packed|no bit-fields, no packing and no alignas"
    "aligned_field|no bit-fields, no packing and no alignas"
    "contains_itself|a record of this message contains itself"
    "empty_array|has at least one element"
    "client_padding|this RECORD has padding behind this FIELD"
    "key_padding|a record is a key if it has only integers"
    "key_with_float|a record is a key if it has only integers"
    "spare_in_list|it is a direct field of a record"
    "default_at_run_time|non-[^ ]*constexpr[^ ]* function|must be initialized by a constant expression|did not evaluate to a constant|cannot result in a constant expression"
    "evolved_size|the new version has the size and alignment of the old one"
    "evolved_itself|the new version is a type of its own"
    "evolved_field_gone|this FIELD of the old version is not in NEW"
    "evolved_field_moved|this FIELD of the old version is not in NEW"
    "evolved_field_type|this FIELD of the old version is not in NEW"
    "evolved_record_inside|this FIELD of the old version is not in NEW"
    "evolved_other_line|this FIELD of the old version is not in NEW"
    "evolved_from_padding|this FIELD of NEW is not in the old version"
    "evolved_container|this new FIELD has a container"
    "evolved_padding|in or behind this FIELD of NEW there is padding"
    "evolved_padding_inside|in or behind this FIELD of NEW there is padding"
    "fixed_container|constraints not satisfied|no matching function|constraints are not satisfied"
    "fixed_no_message|this message has no XBUFFER_MESSAGE line"
    "fixed_temporary|deleted"
    "copy_out|deleted"
    "copy_string|private"
    "copy_record|deleted"
    "push_record|no matching function|no matching member function|no overloaded function|no match"
    "copy_list|deleted"
    "copy_buffer|deleted"
    "copy_sender|deleted"
    "text_without_buffer|no match for|no viable overloaded|no operator found"
    "optional_without_buffer|constraints not satisfied|no function satisfied its constraints|no matching function|no matching member function|constraints are not satisfied"
    "const_number|read-only|a const value|const object|that is const"
    "const_text|discards qualifiers|no viable overloaded|no operator found"
    "const_list_assigned|discards qualifiers|no viable overloaded|no operator found|is ambiguous"
    "const_list|has no member named|no member named|is not a member of"
    "const_element|read-only|a const value|const object|that is const"
    "const_map|no match for|does not provide a subscript operator|does not define this operator"
    "const_value|read-only|with const-qualified type|const-qualified data member|const object|variable that is const"
    "const_borrow|deleted"
    "temporary_view|deleted"
    "erase_index|deleted"
    "const_key|read-only|with const-qualified type|const-qualified data member|const object|variable that is const|returns a const value"
    "transact_unnamed|read-only|with const-qualified type|const object|that is const"
    "transact_walk|read-only|with const-qualified type|const object|that is const"
    "transact_result|the function returns bool"
    "transact_temporary|deleted"
    "transact_erase_index|deleted"
    "ignored_status|nodiscard"
    "ignored_element|nodiscard")
function(xbuffer_refused name case error)
    add_library(${name} OBJECT EXCLUDE_FROM_ALL refused.cpp)
    target_link_libraries(${name} PRIVATE ${extensions})
    target_compile_definitions(${name} PRIVATE CASE_${case})
    set_target_properties(${name} PROPERTIES COMPILE_WARNING_AS_ERROR ON)  # or the second run finds the file compiled
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target ${name} --config $<CONFIG>)
    if(error)
        set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "${error}")
    endif()
endfunction()
foreach(entry IN LISTS refused)
    string(REGEX MATCH "^([^|]+)\\|(.*)$" entry "${entry}")
    set(case ${CMAKE_MATCH_1})
    set(error "${CMAKE_MATCH_2}")
    xbuffer_refused(refused_api_${case} ${case} "${error}")
    if(TARGET XBuffer::reflection AND case IN_LIST refused_reflected)
        xbuffer_refused(refused_reflected_${case} ${case} "${error}")
        xbuffer_reflected(refused_reflected_${case})
    endif()
endforeach()

# An extension costs a program that does not use it nothing: calls.cpp and programs of bench/core have the same machine code with
# the headers of all extensions in front. The core comes first in both, because the order of the headers alone moves code in GCC.
find_program(XBUFFER_OBJDUMP objdump)
find_package(Python3 COMPONENTS Interpreter)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" AND CMAKE_SIZEOF_VOID_P EQUAL 8
   AND XBUFFER_OBJDUMP AND Python3_FOUND
   AND NOT CMAKE_CXX_FLAGS MATCHES "fsanitize|coverage")
    set(extension_headers ${headers})
    list(FILTER extension_headers INCLUDE REGEX "/ext/")
    # These two are only in the programs that write C# and Python code.
    list(REMOVE_ITEM extension_headers xbuffer/ext/csharp.hpp xbuffer/ext/python.hpp)
    set(programs calls.cpp ../../bench/core/operations.cpp ../../bench/core/characters.cpp ../../bench/core/small.cpp)
    foreach(name IN ITEMS api_core_alone api_core_extended)
        add_library(${name} OBJECT ${programs})
        target_link_libraries(${name} PRIVATE XBuffer::core)
        target_compile_definitions(${name} PRIVATE BENCH_SUBJECT="subject_new.hpp" NDEBUG)
        target_compile_options(${name} PRIVATE -O2 "SHELL:-include xbuffer/xbuffer.hpp")
    endforeach()
    foreach(header IN LISTS extension_headers)
        target_compile_options(api_core_extended PRIVATE "SHELL:-include ${header}")
    endforeach()
    add_test(NAME api_same_code COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/same_code.py ${XBUFFER_OBJDUMP}
             $<TARGET_OBJECTS:api_core_alone> $<TARGET_OBJECTS:api_core_extended> COMMAND_EXPAND_LISTS)
endif()
