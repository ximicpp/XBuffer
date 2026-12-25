include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
set(XBUFFER_PACKAGE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/XBuffer")
set(XBUFFER_DATA_DIR "${CMAKE_INSTALL_DATADIR}/XBuffer")

file(GLOB headers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/*.hpp")
install(FILES ${headers} "${PROJECT_SOURCE_DIR}/csharp/xbuffer_csharp.hpp" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/experimental" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" FILES_MATCHING PATTERN "*.hpp")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/contrib/delta" "${PROJECT_SOURCE_DIR}/contrib/handshake"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/contrib" FILES_MATCHING PATTERN "*.hpp")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${XBUFFER_DATA_DIR}/licenses")
install(FILES "${PROJECT_SOURCE_DIR}/XBUFFER_VERSION" DESTINATION "${XBUFFER_DATA_DIR}" RENAME VERSION)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/contrib/debugger" DESTINATION "${XBUFFER_DATA_DIR}" PATTERN "__pycache__" EXCLUDE)

target_include_directories(xbuffer_common INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
install(TARGETS xbuffer_common EXPORT XBufferTargets)
install(EXPORT XBufferTargets NAMESPACE XBuffer:: DESTINATION "${XBUFFER_PACKAGE_DIR}")
configure_package_config_file(cmake/XBufferConfig.cmake.in "${PROJECT_BINARY_DIR}/XBufferConfig.cmake"
    INSTALL_DESTINATION "${XBUFFER_PACKAGE_DIR}")
if(XBUFFER_VERSION_PRERELEASE)
    # Only a search without a version finds a prerelease.
    file(WRITE "${PROJECT_BINARY_DIR}/XBufferConfigVersion.cmake" "set(PACKAGE_VERSION \"${XBUFFER_VERSION_FULL}\")
if(PACKAGE_FIND_VERSION)
    set(PACKAGE_VERSION_UNSUITABLE TRUE)
else()
    set(PACKAGE_VERSION_COMPATIBLE TRUE)
endif()
")
else()
    write_basic_package_version_file("${PROJECT_BINARY_DIR}/XBufferConfigVersion.cmake"
        COMPATIBILITY SameMajorVersion ARCH_INDEPENDENT)
endif()
install(FILES "${PROJECT_BINARY_DIR}/XBufferConfig.cmake" "${PROJECT_BINARY_DIR}/XBufferConfigVersion.cmake"
    DESTINATION "${XBUFFER_PACKAGE_DIR}")
