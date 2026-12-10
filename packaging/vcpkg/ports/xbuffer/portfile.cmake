# Header-only. The release source archive is used rather than the GitHub tag archive: it is the
# artifact the project signs off on (SHA256SUMS on the release page), and it builds offline.
# Only the C++20 field-list path is packaged: it needs nothing beyond the standard library.
# The C++26 reflection path needs P2996 compilers and pinned Boost/TypeLayout headers, which
# vcpkg would not vendor; consumers compiling as C++23 or C++26 still use these headers.
set(VCPKG_BUILD_TYPE release)

vcpkg_download_distfile(ARCHIVE
    URLS "https://github.com/ximicpp/XBuffer/releases/download/v${VERSION}/xbuffer-${VERSION}.tar.gz"
    FILENAME "xbuffer-${VERSION}.tar.gz"
    SHA512 b5a5a181be39eb6faaa46022aee15bd5e4a45fbd60f1aba0933d8a9cb012bcbd866ac1acd9b58bc55d6dcf699902e2c5706ce33ec22643276c9bf655c482ee2a
)
vcpkg_extract_source_archive(SOURCE_PATH ARCHIVE "${ARCHIVE}")

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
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
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
