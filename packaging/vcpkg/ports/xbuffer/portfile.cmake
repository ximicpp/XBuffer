# Header-only, C++20 field-list path: the headers need only the standard library.
set(VCPKG_BUILD_TYPE release)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO ximicpp/XBuffer
    REF "v${VERSION}"
    SHA512 a560cdf75e57fc0037bb8a40b8c31e67b97f1a2b1fdd852a3d9ff5b9bb25da807fc78acb920927ada3ad9117f90f2a7f221400993bf900f2c7d809b0af684baa
    HEAD_REF main
)

# big-endian: XBUFFER_PORTABLE=ON puts XBUFFER_PORTABLE=1 on the exported XBuffer::xbuffer, which a
# big-endian host needs to compile; the conversion header is not part of the CMake install.
vcpkg_check_features(OUT_FEATURE_OPTIONS FEATURE_OPTIONS
    FEATURES
        big-endian XBUFFER_PORTABLE
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        ${FEATURE_OPTIONS}
        -DXBUFFER_CXX_STANDARD=20
        -DXBUFFER_INSTALL=ON
        -DXBUFFER_BUILD_TESTS=OFF
        -DXBUFFER_BUILD_TOOLS=OFF
        -DXBUFFER_BUILD_EXAMPLES=OFF
        "-DCMAKE_INSTALL_DATADIR=share/${PORT}"
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME ${PORT} CONFIG_PATH lib/cmake/XBuffer)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/lib")
# The project's own version file, license copy and debugger scripts; vcpkg keeps the license as copyright.
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/share/${PORT}/XBuffer")
if("big-endian" IN_LIST FEATURES)
    file(INSTALL "${SOURCE_PATH}/contrib/portable/xbuffer_portable.hpp" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
endif()
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
