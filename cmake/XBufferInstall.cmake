include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
foreach(directory CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_DATADIR CMAKE_INSTALL_BINDIR)
    if(IS_ABSOLUTE "${${directory}}" OR "${${directory}}" MATCHES "(^|/)\\.\\.(/|$)")
        message(FATAL_ERROR "${directory} must be relative and stay inside the install prefix for a relocatable XBuffer package")
    endif()
endforeach()
set(XBUFFER_PACKAGE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/XBuffer")
set(XBUFFER_RELEASE_DIR "${CMAKE_INSTALL_DATADIR}/XBuffer")
set(XBUFFER_LICENSE_DIR "${CMAKE_INSTALL_DATADIR}/XBuffer/licenses")
set(XBUFFER_HAS_FULL OFF)

install(FILES "${PROJECT_SOURCE_DIR}/XBUFFER_VERSION" DESTINATION "${XBUFFER_RELEASE_DIR}" RENAME VERSION)
target_include_directories(xbuffer_storage INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
install(TARGETS xbuffer_storage EXPORT XBufferTargets)
install(FILES "${PROJECT_SOURCE_DIR}/xbuffer_virtual_memory.hpp"
    "${PROJECT_SOURCE_DIR}/xbuffer_slot_storage.hpp" "${PROJECT_SOURCE_DIR}/xbuffer_error.hpp"
    "${PROJECT_SOURCE_DIR}/xbuffer_config.hpp" "${PROJECT_SOURCE_DIR}/xbuffer_version.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${XBUFFER_LICENSE_DIR}")
if(NOT XBUFFER_STORAGE_ONLY)
    set(XBUFFER_HAS_FULL ON)
    target_include_directories(xbuffer_common INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    install(TARGETS xbuffer_common EXPORT XBufferTargets)
    foreach(header IN LISTS XBUFFER_FULL_OWN_HEADERS)
        string(REGEX MATCH "^experimental" directory "${header}")
        install(FILES "${PROJECT_SOURCE_DIR}/${header}" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/${directory}")
    endforeach()
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/contrib/debugger" DESTINATION "${XBUFFER_RELEASE_DIR}" PATTERN "__pycache__" EXCLUDE)
endif()
configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/XBufferConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/XBufferConfig.cmake"
    INSTALL_DESTINATION "${XBUFFER_PACKAGE_DIR}")
configure_file("${PROJECT_SOURCE_DIR}/cmake/XBufferConfigVersion.cmake.in"
    "${PROJECT_BINARY_DIR}/XBufferConfigVersion.cmake" @ONLY NEWLINE_STYLE LF)
install(EXPORT XBufferTargets NAMESPACE XBuffer:: DESTINATION "${XBUFFER_PACKAGE_DIR}")
install(FILES "${PROJECT_BINARY_DIR}/XBufferConfig.cmake"
    "${PROJECT_BINARY_DIR}/XBufferConfigVersion.cmake" DESTINATION "${XBUFFER_PACKAGE_DIR}")
