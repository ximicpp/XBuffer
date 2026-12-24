add_executable(helloworld helloworld.cpp)
configure_xbuffer_target(helloworld)

add_executable(stable_storage stable_storage.cpp)
configure_xbuffer_target(stable_storage)

add_executable(borrowed_send_example borrowed_send.cpp)
configure_xbuffer_target(borrowed_send_example)

add_executable(schema_handshake schema_handshake.cpp)
configure_xbuffer_target(schema_handshake)

# On a big-endian host delta sync, shared deltas and the publisher need
# contrib/portable/xbuffer_portable.hpp included first
# (contrib/portable/README.md); these examples include the library alone, so
# a big-endian build leaves them out.
if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    set(xbuffer_examples_little_endian OFF)
else()
    set(xbuffer_examples_little_endian ON)
endif()

if(xbuffer_examples_little_endian)
    # A server that sends to a client: XBUFFER_SCRUB=1, as server_to_client below.
    add_executable(delta_sync_example delta_sync.cpp)
    configure_xbuffer_target(delta_sync_example)
    target_compile_definitions(delta_sync_example PRIVATE XBUFFER_SCRUB=1)

    add_executable(shared_delta_example shared_delta.cpp)
    configure_xbuffer_target(shared_delta_example)
endif()

# The examples above run under CTest too, with assert() on, so an example that
# no longer matches the library fails the test run instead of going unnoticed.
if(XBUFFER_BUILD_TESTS)
    set(xbuffer_example_programs helloworld stable_storage borrowed_send_example schema_handshake)
    if(xbuffer_examples_little_endian)
        list(APPEND xbuffer_example_programs delta_sync_example shared_delta_example)
    endif()
    foreach(example IN LISTS xbuffer_example_programs)
        xbuffer_enable_test_assertions(${example})
        add_test(NAME example_${example} COMMAND ${example})
        set_tests_properties(example_${example} PROPERTIES LABELS "examples")
    endforeach()
endif()

# Getting-started use cases (docs/GETTING_STARTED.md). Each is also built
# without exceptions (-fno-exceptions, MSVC /EHs-c-), as client engines are,
# and runs under CTest.
foreach(use_case server_to_client client_uplink server_to_server inplace_receive save_file)
    add_executable(${use_case} ${use_case}.cpp)
    configure_xbuffer_target(${use_case})
    add_executable(${use_case}_noexc ${use_case}.cpp)
    configure_xbuffer_target(${use_case}_noexc)
    xbuffer_disable_exceptions(${use_case}_noexc)
    if(XBUFFER_BUILD_TESTS)
        add_test(NAME example_${use_case} COMMAND ${use_case})
        add_test(NAME example_${use_case}_noexc COMMAND ${use_case}_noexc)
        set_tests_properties(example_${use_case} example_${use_case}_noexc PROPERTIES LABELS "examples")
    endif()
endforeach()

# server_to_client sends a type marked XBUFFER_CLIENT_VISIBLE; a server project
# turns the switch on for all of its targets (cmake -DXBUFFER_SCRUB=ON).
foreach(target server_to_client server_to_client_noexc)
    target_compile_definitions(${target} PRIVATE XBUFFER_SCRUB=1)
endforeach()

# Several changes as one: transact() (docs/USER_GUIDE.md section 3.7,
# experimental). It sends deltas, so little-endian only, as delta_sync; also
# built without exceptions, and both run under CTest.
if(xbuffer_examples_little_endian)
    add_executable(transact_example transact.cpp)
    configure_xbuffer_target(transact_example)
    add_executable(transact_example_noexc transact.cpp)
    configure_xbuffer_target(transact_example_noexc)
    xbuffer_disable_exceptions(transact_example_noexc)
    if(XBUFFER_BUILD_TESTS)
        foreach(example transact_example transact_example_noexc)
            xbuffer_enable_test_assertions(${example})
            add_test(NAME example_${example} COMMAND ${example})
            set_tests_properties(example_${example} PROPERTIES LABELS "examples")
        endforeach()
    endif()
endif()

# Test host builds (XBUFFER_TEST_HOST): the examples also become test host modules.
xbuffer_test_host_modules()
