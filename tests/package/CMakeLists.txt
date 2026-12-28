# The installed package: a program that finds it with find_package() and uses it, the one of the Conan recipe.
if(NOT XBUFFER_INSTALL OR CMAKE_CROSSCOMPILING)
    return()
endif()
set(prefix ${CMAKE_CURRENT_BINARY_DIR}/prefix)
add_test(NAME package_install
         COMMAND ${CMAKE_COMMAND} --install ${PROJECT_BINARY_DIR} --config $<CONFIG> --prefix ${prefix})
add_test(NAME package_use
         COMMAND ${CMAKE_CTEST_COMMAND} --build-and-test ${PROJECT_SOURCE_DIR}/packaging/conan/all/test_package
                 ${CMAKE_CURRENT_BINARY_DIR}/use --build-generator ${CMAKE_GENERATOR} --build-config $<CONFIG>
                 --build-options -DCMAKE_PREFIX_PATH=${prefix} -DCMAKE_BUILD_TYPE=$<CONFIG>
                 -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
                 --test-command test_package)
set_tests_properties(package_install PROPERTIES FIXTURES_SETUP package)
set_tests_properties(package_use PROPERTIES FIXTURES_REQUIRED package)
