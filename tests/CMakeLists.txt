# Every test_NAME.cpp is a test program. The lists below build some a second time with other settings.
# refused/ has what must not compile, fuzz/ the fuzz targets, which also run here on stored inputs.
#
# Tests name their program as COMMAND, not as $<TARGET_FILE:...>: only then does CTest put
# CMAKE_CROSSCOMPILING_EMULATOR (qemu, wine) in front of it.
include_directories(${PROJECT_SOURCE_DIR} support)

# A big-endian host reads messages through contrib/portable. The tests below read stored little-endian ones, or
# test what has no big-endian build.
set(not_built "")
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    list(APPEND not_built test_compat_corpus test_fixed_message test_save_compact test_v2_fuzz test_v2_golden
        fuzz/fuzz_v2_wire)
endif()
# These use std::meta themselves, or records without a field list.
if(XBUFFER_CXX_STANDARD STREQUAL "26" AND NOT XBUFFER_SCHEMA_BACKEND STREQUAL "describe")
    set(reflection ON)
else()
    set(reflection OFF)
    list(APPEND not_built test_reflection_advanced test_reflection_core test_subtree_copy test_zero_boilerplate)
endif()
if(NOT TARGET typelayout)
    list(APPEND not_built test_admission_typelayout)
endif()
if(not_built)
    list(JOIN not_built ", " text)
    message(STATUS "Tests not built here: ${text}")
endif()

# xbuffer_test(NAME [SOURCE file] [DEFINES definition...] [NOEXC])
function(xbuffer_test name)
    cmake_parse_arguments(test "NOEXC" "SOURCE" "DEFINES" ${ARGN})
    if(NOT test_SOURCE)
        set(test_SOURCE ${name})
    endif()
    if(test_SOURCE IN_LIST not_built)
        return()
    endif()
    add_executable(${name} ${test_SOURCE}.cpp)
    configure_xbuffer_target(${name})
    xbuffer_enable_test_assertions(${name})
    target_compile_definitions(${name} PRIVATE ${test_DEFINES})
    if(test_NOEXC)
        xbuffer_disable_exceptions(${name})
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

file(GLOB sources RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS test_*.cpp)
foreach(source IN LISTS sources)
    string(REPLACE ".cpp" "" name ${source})
    xbuffer_test(${name})
endforeach()

# Without exceptions, as many clients build.
foreach(test
        test_array_fields test_automatic_emission test_big_endian_refusals test_borrowed_send test_compact_limit
        test_container_ranges test_control_blocks test_dangling_reports test_delta_changes test_delta_format
        test_delta_small test_delta_sync test_delta_touch_levels test_element_order test_engine_macros
        test_enum_support test_error_message test_fixed_message test_free_directory_room test_free_directory_size
        test_free_run_emission test_fresh_fast_paths test_hash_map test_hot_path_constants test_implicit_padding
        test_inheritance test_inplace_receive test_layout_before_growth test_lower_bound_index test_memory_efficiency
        test_no_exceptions test_ordinary_records test_pin_quarantine test_pin_scope_emit test_portable
        test_proxy_copy test_proxy_first_write test_proxy_fuzz test_proxy_host_memory test_proxy_limit
        test_proxy_records test_proxy_scopes test_proxy_touch test_public_surface test_receive_arguments
        test_received_fuzz test_received_mutation test_receiver test_receiver_forced test_receiver_view
        test_reflection_advanced test_reflection_core test_regrow_used_range test_relayout test_relocating_storage
        test_reset_after_failed_reload test_resize_steps test_retire_discard test_root_spare test_save_compact
        test_schema_family test_schema_family_xs test_schema_handshake test_schema_pin test_scope_split
        test_shared_delta test_shared_delta_format test_shared_delta_publisher test_shared_delta_publisher_abandon
        test_shared_delta_slots test_shared_delta_sync test_shift_relocate test_spare_watch test_stability_contract
        test_storage_by_content test_string_append test_transact test_v2_fuzz test_wire_populate
        test_write_arguments test_xoptional test_xspare test_xstring_direct_assign test_xvariant)
    xbuffer_test(${test}_noexc SOURCE ${test} NOEXC)
endforeach()

# With every hardening switch (docs/V2_THREAT_MODEL.md section 4), which are off by default.
if(NOT XBUFFER_HARDENED)
    foreach(test
            test_assign_range test_borrowed_send test_compact_limit test_dangling_reports test_fixed_layout_containers
            test_free_directory_room test_free_directory_size test_implicit_padding test_inplace_receive
            test_layout_before_growth test_main_containers test_map_set test_ordinary_records test_pin_quarantine
            test_pin_scope_emit test_proxy_limit test_proxy_scopes test_proxy_touch test_regrow_used_range
            test_relayout test_reload_reset test_reset_after_failed_reload test_reset_used_range test_resize_growth
            test_resize_steps test_runtime_regressions test_save_composed test_scope_split test_shift_relocate
            test_slot_ranges test_slot_storage test_storage_by_content test_string_append test_subtree_copy
            test_transact test_vector test_verified_paths test_wire_hole_zeroing test_xstring_direct_assign)
        xbuffer_test(${test}_hardened SOURCE ${test} DEFINES XBUFFER_HARDENED=1)
    endforeach()
    foreach(test test_pin_quarantine test_pin_scope_emit)
        xbuffer_test(${test}_hardened_noexc SOURCE ${test} DEFINES XBUFFER_HARDENED=1 NOEXC)
    endforeach()
endif()

# Any free block brings on the layout before longer storage (XBufferCore::layout_pays).
if(NOT XBUFFER_STRESS_LAYOUT)
    foreach(test test_layout_before_growth test_proxy_fuzz test_proxy_touch test_scope_split test_transact
            test_write_arguments)
        xbuffer_test(${test}_layout SOURCE ${test} DEFINES XBUFFER_STRESS_LAYOUT=1)
    endforeach()
endif()

# Messages of clients without the check, and other single settings.
foreach(test test_inplace_receive test_receiver test_receiver_view)
    xbuffer_test(${test}_uplink_unchecked SOURCE ${test} DEFINES XBUFFER_CHECK_UPLINK=0)
endforeach()
xbuffer_test(test_relocating_storage_step SOURCE test_relocating_storage DEFINES XBUFFER_RELOCATE_STEP_BYTES=4194304u)
xbuffer_test(test_client_visible_scrub SOURCE test_client_visible DEFINES XBUFFER_SCRUB=1)
xbuffer_test(test_inplace_receive_forced SOURCE test_inplace_receive DEFINES XBUFFER_FORCE_FULL_CHECK=1)

# ---------------------------------------------------------------- single programs

# A file that includes only xbuffer_buffer.hpp, and leaves no inline function undefined.
target_sources(test_element_order PRIVATE header_buffer_alone.cpp)
set_source_files_properties(header_buffer_alone.cpp PROPERTIES COMPILE_OPTIONS
    $<$<CXX_COMPILER_ID:Clang,AppleClang>:-Werror=undefined-inline>)
# What the storage reports without exceptions, from two files of one program.
xbuffer_test(test_vm_storage_noexc SOURCE vm_storage_noexc NOEXC)
target_sources(test_vm_storage_noexc PRIVATE vm_storage_other_unit.cpp)
if(TARGET test_admission_typelayout)
    target_link_libraries(test_admission_typelayout PRIVATE typelayout)
endif()
target_compile_definitions(test_version PRIVATE
    "XBUFFER_TEST_CMAKE_VERSION_FULL=\"${XBUFFER_VERSION_FULL}\""
    "XBUFFER_TEST_CMAKE_VERSION_MAJOR=${XBUFFER_VERSION_MAJOR}"
    "XBUFFER_TEST_CMAKE_VERSION_MINOR=${XBUFFER_VERSION_MINOR}"
    "XBUFFER_TEST_CMAKE_VERSION_PATCH=${XBUFFER_VERSION_PATCH}"
    "XBUFFER_TEST_CMAKE_VERSION_PRERELEASE=\"${XBUFFER_VERSION_PRERELEASE}\"")

# Warnings as errors: every public header with the warnings that strict projects turn on; two warnings that only
# these tests bring out; and a schema pin below C++26, where a static_assert has no computed text.
# (COMPILE_WARNING_AS_ERROR needs CMake 3.24; `cmake --compile-no-warning-as-error` turns it off.)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(test_public_headers_warnings PRIVATE /W3)
elseif(NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    target_compile_options(test_public_headers_warnings PRIVATE -Wall -Wextra
        -Wshadow -Wconversion -Wsign-conversion -Wold-style-cast)
endif()
set_target_properties(test_public_headers_warnings PROPERTIES COMPILE_WARNING_AS_ERROR ON)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set_target_properties(test_shared_delta_publisher PROPERTIES COMPILE_WARNING_AS_ERROR ON)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    target_compile_options(test_stable_erase_if PRIVATE -Werror=nontrivial-memcall)
    if(NOT reflection)
        target_compile_options(test_schema_pin PRIVATE -Werror=c++26-extensions)
    endif()
endif()

# The messages and deltas that earlier releases wrote (compat/README.md). They are compiled in, so the program runs
# the same under wine and qemu. tools/compat_corpus.sh checks the other direction.
if(NOT "test_compat_corpus" IN_LIST not_built)
    file(GLOB corpora CONFIGURE_DEPENDS "compat/corpus/*.xcorpus")
    set(arrays "")
    set(list "")
    string(REPEAT "0x[0-9a-f][0-9a-f]," 16 line)
    foreach(corpus IN LISTS corpora)
        get_filename_component(version "${corpus}" NAME)
        string(REPLACE ".xcorpus" "" version "${version}")
        string(MAKE_C_IDENTIFIER "corpus_${version}" id)
        file(READ "${corpus}" bytes HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
        string(REGEX REPLACE "(${line})" "\\1\n" bytes "${bytes}")
        string(APPEND arrays "static const unsigned char ${id}[] = {\n${bytes}};\n")
        string(APPEND list "    {\"${version}\", ${id}, sizeof ${id}},\n")
    endforeach()
    file(CONFIGURE OUTPUT compat/compat_corpus_embedded.inc CONTENT "${arrays}const Embedded kEmbedded[] = {\n${list}};\n" @ONLY)
    xbuffer_test(test_compat_corpus SOURCE compat/compat_corpus DEFINES COMPAT_CORPUS_EMBEDDED=1)
    target_include_directories(test_compat_corpus PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/compat")
endif()

# ---------------------------------------------------------------- programs run with arguments

# What ends the process or its static objects needs a process of its own.
foreach(mode empty-globals global-assigned static-before-registry static-after-registry shutdown-transfers)
    add_test(NAME test_vm_lifecycle_${mode} COMMAND test_vm_lifecycle --exit-${mode})
endforeach()
foreach(mode up down mid)
    add_test(NAME test_shift_relocate_overflow-${mode} COMMAND test_shift_relocate --overflow-${mode})
endforeach()
foreach(mode fail-record record-only)
    add_test(NAME test_owner_registry_${mode} COMMAND test_owner_registry --${mode})
endforeach()
# A failure without a caller to return it to goes to the fatal handler.
foreach(program test_no_exceptions test_no_exceptions_noexc)
    add_test(NAME ${program}_fatal COMMAND ${program} --fatal)
    set_tests_properties(${program}_fatal PROPERTIES
        PASS_REGULAR_EXPRESSION "fatal no_root: root<T>\\(\\): typed root access requires")
    add_test(NAME ${program}_fatal_save COMMAND ${program} --fatal-save)
    set_tests_properties(${program}_fatal_save PROPERTIES
        PASS_REGULAR_EXPRESSION "fatal capacity_exceeded: the buffer has a recorded failure \\(capacity_exceeded\\)")
endforeach()
add_test(NAME test_no_exceptions_noexc_fatal_default COMMAND test_no_exceptions_noexc --fatal-default)
set_tests_properties(test_no_exceptions_noexc_fatal_default PROPERTIES
    PASS_REGULAR_EXPRESSION "XBuffer fatal error \\(out_of_storage\\): default handler message")
# One case of the fuzz test alone gives what it gave in the full run.
if(TARGET test_v2_fuzz)
    add_test(NAME test_v2_fuzz_replay COMMAND test_v2_fuzz --replay 20261021 17)
    add_test(NAME test_v2_fuzz_replay_boundary COMMAND test_v2_fuzz --replay 20261021 b302)
endif()
# AddressSanitizer names the function that uses a reference kept too long.
if(CMAKE_CXX_FLAGS MATCHES "fsanitize=address")
    foreach(way RANGE 1 7)
        add_test(NAME dangling_report_${way} COMMAND test_dangling_reports ${way})
        set_tests_properties(dangling_report_${way} PROPERTIES
            PASS_REGULAR_EXPRESSION "use-after-poison[^#]*#0 [^#]*use_kept")
    endforeach()
endif()

# ---------------------------------------------------------------- what must not compile

# xbuffer_refuses(FILE CASE|ERROR...): the build of refused/FILE.cpp with -DCASE_<CASE> prints ERROR. A case without
# an error must build: it shows that the others fail for their reason only.
function(xbuffer_refuses file)
    foreach(entry IN LISTS ARGN)
        string(REGEX MATCH "^([^|]+)\\|(.*)$" entry "${entry}")
        set(name refused_${file}_${CMAKE_MATCH_1})
        set(error "${CMAKE_MATCH_2}")
        add_executable(${name} EXCLUDE_FROM_ALL refused/${file}.cpp)
        configure_xbuffer_target(${name})
        target_compile_definitions(${name} PRIVATE CASE_${CMAKE_MATCH_1})
        add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target ${name} --config $<CONFIG>)
        if(error)
            set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "${error}")
        endif()
    endforeach()
endfunction()

set(field_list
    "omitted|the list does not name every non-static data member"
    "array|the list does not name every non-static data member"
    "padding|the list does not name every non-static data member"
    "order|list every member once, in declaration order"
    # MSVC stops before, at the second definition of the generated type.
    "duplicate|list every member once, in declaration order|fields<sdf::Neg>::field_a': 'struct' type redefinition"
    "undescribed|this record has no field list"
    "proxy_undescribed|but no field list: add XBUFFER_RECORD"
    "namespace|XBUFFER_RECORD must be used at global namespace scope"
    "std_string|is a std::string or std::string_view: use XString"
    "std_element|container's element is a std::string or std::string_view: use XString"
    "std_set|std::set and std::unordered_set cannot be in a buffer: use XSet"
    "pointer|holds a pointer or smart pointer")
if(reflection)
    list(APPEND field_list "promise|declares a destructor, copy/move constructor or assignment")
    xbuffer_refuses(ordinary_records
        "overlap|has overlapping members"
        "base|must not have base classes"
        "bit_field|must not have bit-fields")
endif()
xbuffer_refuses(field_list ${field_list})
xbuffer_refuses(records
    "plain|"
    "polymorphic|static(_assert| assertion) failed[^\n]*Type is not byte-copy safe"
    "copied_out|cannot leave its buffer: read it there|C2280"
    "from_outside|a record with strings or containers lives in a buffer|C2280"
    "require_no_padding|has implicit padding bytes"
    "pin|XBuffer schema pin mismatch \\(K7\\)")
xbuffer_refuses(wire_admission
    "align|alignment above 8"
    "pointer|a pointer, member pointer or reference is not a wire value"
    "base|a wire record has no base classes"
    "recursive|this type contains itself"
    "recursive_load|this type contains itself")
set(plain_char "a set or map key orders by plain char")
xbuffer_refuses(portable_schema
    "portable|"
    "set_char|${plain_char}"
    "map_char|${plain_char}"
    "char_enum|${plain_char}"
    "record_member|${plain_char}"
    "array_member|${plain_char}"
    "unfixed_enum|an enum without a fixed underlying type has a compiler-chosen representation"
    "long_double|encountered a non-admitted v1 type"
    "wchar|encountered a non-admitted v1 type"
    "pragma_pack|does not have the natural layout"
    "member_alignas|does not have the natural layout"
    "unnamed_bit_field|does not have the natural layout"
    "empty_std_array|std::array<E, 0> is an empty class")
xbuffer_refuses(xoptional
    "value|XOptionalState"
    "elision|XOptionalState"
    "array|T is a built-in array")
xbuffer_refuses(xvariant
    "bool|an XVariant alternative must be a type every byte pattern of which is valid"
    "record_bool|an XVariant alternative must be a type every byte pattern of which is valid"
    "container|owns no block"
    "duplicate|an alternative is listed twice"
    "init|std::byte")
xbuffer_refuses(xvariant_family
    "reorder|XVariant alternatives can only be appended"
    "remove|XVariant alternatives can only be appended"
    "replace|XVariant alternatives can only be appended"
    "storage|XVariant alternatives can only be appended")
xbuffer_refuses(schema_family
    "padding|a new field is not inside the previous version's XSpare bytes"
    "removed|a field of the previous version is missing"
    "renamed|a field of the previous version is missing"
    "type|a field of the previous version changed its type"
    "container|a new field taken from XSpare bytes holds a container"
    "optional_container|a new field taken from XSpare bytes holds a container"
    "list|a new field taken from XSpare bytes holds a container"
    "spare_padding|spare bytes of the previous version became padding"
    "nested_padding|spare bytes of the previous version became padding"
    "list_padding|spare bytes of the previous version became padding"
    "moved|a field of the previous version moved to another offset"
    "element|a record or a container element changed its size"
    "size|a record or a container element changed its size")
xbuffer_refuses(client_visible
    "save|this build leaves removed content in the buffer"
    "save_into|this build leaves removed content in the buffer"
    "borrow|this build leaves removed content in the buffer"
    "delta|this build leaves removed content in the buffer"
    "delta_span|this build leaves removed content in the buffer"
    "record|a record in this type has implicit padding"
    "record_scrubbed|a record in this type has implicit padding"
    "record_image|a record in this type has implicit padding"
    "alternative|a record in this type has implicit padding"
    "entry|a map entry in this type has implicit padding")
xbuffer_refuses(receiver
    "admit|data from a client is never admitted unchecked"
    "commit_admit|data from a client is never admitted unchecked"
    "view_admit|view it with XCheck::bounds"
    "view_write|VIEW_WRITE_MARKER|C2662|C3490|C3892"
    "sync|a client's uplink is not read as one")
# Deltas need contrib/portable on a big-endian host, fixed messages have no big-endian form.
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    set(needs_portable "static(_assert| assertion) failed[^\n]*need[^\n]*contrib/portable")
    xbuffer_refuses(big_endian
        "whole_image|"
        "delta|${needs_portable}"
        "delta_apply|${needs_portable}"
        "shared_delta|${needs_portable}"
        "shared_delta_apply|${needs_portable}"
        "publisher|${needs_portable}")
    set(no_fixed "static(_assert| assertion) failed[^\n]*fixed messages[^\n]*big-endian host")
    xbuffer_refuses(big_endian_fixed
        "header|"
        "write_message|${no_fixed}"
        "write_batch|${no_fixed}"
        "place_batch|${no_fixed}"
        "view_message|${no_fixed}"
        "view_batch|${no_fixed}"
        "peek_batch_tag|${no_fixed}")
endif()

# ---------------------------------------------------------------- one program, two configurations

# Two files of one program with different settings, or from two versions of XBuffer (xbuffer_config.hpp). The linker
# refuses it; on Apple the program ends before main. "same" has equal settings; MSVC compares their text.
function(xbuffer_config_check case save_define load_define)
    set(name config_check_${case})
    add_library(${name}_save OBJECT config_check/save.cpp)
    add_executable(${name} config_check/load.cpp $<TARGET_OBJECTS:${name}_save>)
    configure_xbuffer_target(${name}_save)
    configure_xbuffer_target(${name})
    target_compile_definitions(${name}_save PRIVATE ${save_define})
    target_compile_definitions(${name} PRIVATE ${load_define})
    if(case STREQUAL "same")
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "^OK")
    elseif(NOT APPLE)
        set_target_properties(${name} ${name}_save PROPERTIES EXCLUDE_FROM_ALL ON)
        add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --target ${name} --config $<CONFIG>)
    else()
        # CTest fails a program that a signal ended whatever it printed; cmake -E env, and the simulator, give an exit
        # status instead.
        if(CMAKE_CROSSCOMPILING_EMULATOR)
            add_test(NAME ${name} COMMAND ${name})
        else()
            add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} -E env $<TARGET_FILE:${name}>)
        endif()
        set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "XBuffer configuration mismatch")
    endif()
endfunction()
if(MSVC)
    xbuffer_config_check(same XBUFFER_SLOT_MAX_BYTES=262144u XBUFFER_SLOT_MAX_BYTES=262144u)
else()
    xbuffer_config_check(same XBUFFER_SLOT_MAX_BYTES=262144u "XBUFFER_SLOT_MAX_BYTES=(256u*1024u)")
endif()
if(NOT MINGW AND NOT CYGWIN)   # they have no check (XBUFFER_NO_CONFIG_CHECK)
    xbuffer_config_check(scrub XBUFFER_SCRUB_POPPED=1 XBUFFER_SCRUB_POPPED=0)
    xbuffer_config_check(uplink XBUFFER_CHECK_UPLINK=0 XBUFFER_CHECK_UPLINK=1)
    xbuffer_config_check(slot XBUFFER_SLOT_MAX_BYTES=65536u XBUFFER_SLOT_MAX_BYTES=262144u)
    xbuffer_config_check(version XBUFFER_TEST_OTHER_VERSION=1 "")
    if(MSVC)
        set_tests_properties(config_check_scrub config_check_uplink config_check_slot PROPERTIES
            PASS_REGULAR_EXPRESSION "LNK2038|failifmismatch")
        set_tests_properties(config_check_version PROPERTIES
            PASS_REGULAR_EXPRESSION "(LNK2038|failifmismatch): mismatch detected for 'XBUFFER_VERSION'")
    elseif(NOT APPLE)
        # This name must stay the same in every 2.x release.
        set_tests_properties(config_check_scrub config_check_uplink config_check_slot config_check_version PROPERTIES
            PASS_REGULAR_EXPRESSION
            "XBUFFER_CONFIG_MISMATCH__same_XBuffer_version_and_XBUFFER_switches_in_every_translation_unit")
    endif()
endif()

# ---------------------------------------------------------------- debuggers

# What the scripts of contrib/debugger show, under each debugger found. Not under macOS, which asks the user first.
set(kits "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/Debuggers/x64")
find_program(XBUFFER_GDB gdb)
find_program(XBUFFER_LLDB NAMES lldb-20 lldb-19 lldb-18 lldb)
find_program(XBUFFER_CDB cdb PATHS "${kits}")
if(NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_CXX_FLAGS MATCHES "fsanitize" AND
   (WIN32 AND XBUFFER_CDB OR CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (XBUFFER_GDB OR XBUFFER_LLDB)))
    add_executable(debugger_program debugger/program.cpp)
    configure_xbuffer_target(debugger_program)
    if(MSVC)
        target_compile_options(debugger_program PRIVATE /Zi /Od)
        target_link_options(debugger_program PRIVATE /DEBUG)
    else()
        target_compile_options(debugger_program PRIVATE -g -O0)
    endif()
    set(scripts "${PROJECT_SOURCE_DIR}/contrib/debugger")
    set(check "${CMAKE_CURRENT_SOURCE_DIR}/debugger/check.py")
    set(tests "")
    if(WIN32)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME debugger_cdb COMMAND ${Python3_EXECUTABLE} ${check} ${XBUFFER_CDB} ${scripts}/xbuffer.natvis
            $<TARGET_FILE:debugger_program>)
        list(APPEND tests debugger_cdb)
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
endif()

add_subdirectory(fuzz)
