# The headers, and a package for find_package(XBuffer) with the targets of include/CMakeLists.txt.
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
set(XBUFFER_PACKAGE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/XBuffer")

install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/xbuffer" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING PATTERN "*.hpp" PATTERN "ext" EXCLUDE)
foreach(extension IN LISTS XBUFFER_EXTENSIONS)
    install(FILES "${PROJECT_SOURCE_DIR}/include/xbuffer/ext/${extension}.hpp"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/xbuffer/ext")
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/XBuffer")
target_include_directories(XBuffer_CORE INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
install(TARGETS ${XBUFFER_TARGETS} EXPORT XBufferTargets)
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
