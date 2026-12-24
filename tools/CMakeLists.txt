# Checks that need C++26 reflection.
if(NOT XBUFFER_CXX_STANDARD STREQUAL "26" OR XBUFFER_SCHEMA_BACKEND STREQUAL "describe")
    return()
endif()

function(xbuffer_tool_test name)
    if(XBUFFER_BUILD_TESTS)
        add_test(NAME ${name} COMMAND ${ARGN})
        set_tests_properties(${name} PROPERTIES LABELS tooling)
    endif()
endfunction()

if(TARGET typelayout)
    # export_signatures DIR writes the layout signatures of the basic types for
    # every platform; they must equal tools/sigs. After an intended change:
    # export_signatures tools/sigs.
    add_executable(export_signatures export_signatures.cpp)
    configure_xbuffer_target(export_signatures)
    target_link_libraries(export_signatures PRIVATE typelayout)
    xbuffer_tool_test(check_signature_regeneration ${CMAKE_COMMAND}
        -DEXPORTER=$<TARGET_FILE:export_signatures>
        "-DEMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
        -DSOURCE_SIG_DIR=${CMAKE_CURRENT_SOURCE_DIR}/sigs
        -DGENERATED_SIG_DIR=${PROJECT_BINARY_DIR}/generated_sigs
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_signature_regeneration.cmake)

    # check_compat: the platforms of tools/sigs have the same layout.
    file(GLOB signature_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sigs/*.sig.hpp")
    foreach(file IN LISTS signature_files)
        get_filename_component(platform "${file}" NAME)
        string(REPLACE ".sig.hpp" "" platform "${platform}")
        string(APPEND XBUFFER_CHECK_COMPAT_INCLUDES "#include \"tools/sigs/${platform}.sig.hpp\"\n")
        string(APPEND XBUFFER_CHECK_COMPAT_ADD_PLATFORMS
            "    reporter.add_platform(::boost::typelayout::platform::${platform}::get_platform_info());\n")
        string(APPEND XBUFFER_CHECK_COMPAT_PLATFORM_NAMES "        \"${platform}\",\n")
    endforeach()
    list(LENGTH signature_files XBUFFER_CHECK_COMPAT_PLATFORM_COUNT)
    configure_file(check_compat_baselines.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/check_compat_baselines.hpp" @ONLY)
    add_executable(check_compat check_compat.cpp)
    configure_xbuffer_target(check_compat)
    target_link_libraries(check_compat PRIVATE typelayout)
    target_include_directories(check_compat PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    xbuffer_tool_test(check_compat check_compat)
endif()

# describe_dump prints the XBUFFER_RECORD lines of the records reachable from
# ROOTS; the lines committed in HEADER must be its output.
function(xbuffer_describe_dump name header roots)
    get_filename_component(directory "${PROJECT_SOURCE_DIR}/${header}" DIRECTORY)
    get_filename_component(file "${header}" NAME)
    add_executable(${name} describe_dump.cpp)
    configure_xbuffer_target(${name})
    target_include_directories(${name} PRIVATE "${directory}" "${directory}/..")
    target_compile_definitions(${name} PRIVATE
        "XBUFFER_DESCRIBE_DUMP_INCLUDE=\"${file}\"" "XBUFFER_DESCRIBE_DUMP_ROOTS=${roots}")
    xbuffer_tool_test(${name} ${name} --check "${PROJECT_SOURCE_DIR}/${header}")
endfunction()
xbuffer_describe_dump(describe_dump_slg bench/slg/include/slg/model_xbuffer.hpp
    "slg::xm::PlayerState, slg::xm::BattleMsg, slg::xm::ShardState, slg::xm::ViewSnapshot, slg::xm::D3Root, slg::xm::ViewDelta, slg::xm::PlayerPatch")
xbuffer_describe_dump(describe_dump_cases tests/schema_describe/dump_cases.hpp "sdc::CaseRoot, sdc::Overlap")
