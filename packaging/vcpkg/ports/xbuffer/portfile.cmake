# Header-only. The release source archive is used rather than the GitHub tag archive: it is the
# artifact the project signs off on (SHA256SUMS on the release page), and it builds offline.
# The installed headers need nothing beyond the standard library: with a reflection compiler
# (C++26) they also use <meta>. The project's own C++26 tests and tools use pinned Boost and
# TypeLayout headers; the port builds with XBUFFER_CXX_STANDARD=20 and installs neither.
set(VCPKG_BUILD_TYPE release)

vcpkg_download_distfile(ARCHIVE
    URLS "https://github.com/ximicpp/XBuffer/releases/download/v${VERSION}/xbuffer-${VERSION}.tar.gz"
    FILENAME "xbuffer-${VERSION}.tar.gz"
    SHA512 0055deeb046c0e9739ef5112cc63cfbbf59616752c00cc5698530e089548aa7fe3d71f45f8416996b05e263b8d359206370d5806600374bf7463f1f4f6ac3076
)
vcpkg_extract_source_archive(SOURCE_PATH ARCHIVE "${ARCHIVE}")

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
# The project also installs its changelog, compatibility notes and a copy of the license under
# share/xbuffer/XBuffer; vcpkg keeps the license as share/xbuffer/copyright, and nothing reads the rest.
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/share/${PORT}/XBuffer")
if("big-endian" IN_LIST FEATURES)
    file(INSTALL "${SOURCE_PATH}/contrib/portable/xbuffer_portable.hpp" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
endif()
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
