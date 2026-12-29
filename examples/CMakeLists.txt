# Every example is one program that runs under CTest too, once more without exceptions, as many game clients build.
foreach(example IN ITEMS hello server_to_server server_to_client client_to_server buy_item save_file)
    foreach(suffix IN ITEMS "" _noexc)
        add_executable(example_${example}${suffix} ${example}.cpp)
        target_link_libraries(example_${example}${suffix}
                              PRIVATE XBuffer::delta XBuffer::evolution XBuffer::handshake XBuffer::transact)
        if(XBUFFER_BUILD_TESTS)
            add_test(NAME example_${example}${suffix} COMMAND example_${example}${suffix})
        endif()
    endforeach()
    xbuffer_disable_exceptions(example_${example}_noexc)
endforeach()
