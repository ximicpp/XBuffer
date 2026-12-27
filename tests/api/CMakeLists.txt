# The interface of include/xbuffer/: every header by itself, programs written against it, the fingerprints of
# docs/rewrite/FINGERPRINT.md, and what must not compile. Everything here is compiled and nothing is linked.
set(extensions XBuffer::transact XBuffer::delta XBuffer::handshake XBuffer::evolution XBuffer::fixed)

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
file(GLOB_RECURSE headers RELATIVE ${PROJECT_SOURCE_DIR}/include CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/include/*.hpp)
foreach(header IN LISTS headers)
    string(MAKE_C_IDENTIFIER ${header} name)
    file(CONFIGURE OUTPUT ${name}.cpp CONTENT "#include <${header}>\n#include <${header}>\n")
    list(APPEND alone ${CMAKE_CURRENT_BINARY_DIR}/${name}.cpp)
endforeach()
xbuffer_api_objects(api_headers ${alone})
xbuffer_api_objects(api_samples samples/gameserver.cpp samples/map_server.cpp names.cpp types.cpp)
xbuffer_api_objects(api_fingerprints ../format/fingerprints.cpp)

# CASE|ERROR: the build of refused.cpp with -DCASE_<CASE> prints ERROR; `none` builds.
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
    "default_at_run_time|non-[^ ]*constexpr[^ ]* function|must be initialized by a constant expression|did not evaluate to a constant"
    "evolved_size|the new version has the size and alignment of the old one"
    "copy_out|deleted"
    "copy_string|private"
    "copy_buffer|deleted"
    "copy_sender|deleted"
    "edit_result|the function returns nothing"
    "read_view|the result would point into the buffer"
    "read_pointer|the result would point into the buffer"
    "read_reference|the result would point into the buffer"
    "read_writes|discards qualifiers|no viable overloaded operator|no operator found|cannot convert 'this' pointer"
    "const_borrow|deleted"
    "const_edit|discards qualifiers|no matching member function|no matching overloaded function|cannot convert 'this' pointer"
    "temporary_view|deleted"
    "erase_index|deleted"
    "const_key|read-only member|with const-qualified type|const-qualified data member|that is const"
    "transact_undeclared|read-only object|with const-qualified type|const object|that is const"
    "transact_result|the function returns bool"
    "transact_temporary|deleted"
    "transact_erase_index|deleted"
    "ignored_status|nodiscard")
foreach(entry IN LISTS refused)
    string(REGEX MATCH "^([^|]+)\\|(.*)$" entry "${entry}")
    set(name refused_api_${CMAKE_MATCH_1})
    set(error "${CMAKE_MATCH_2}")
    add_library(${name} OBJECT EXCLUDE_FROM_ALL refused.cpp)
    target_link_libraries(${name} PRIVATE ${extensions})
    target_compile_definitions(${name} PRIVATE CASE_${CMAKE_MATCH_1})
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target ${name} --config $<CONFIG>)
    if(error)
        set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "${error}")
    endif()
endforeach()
