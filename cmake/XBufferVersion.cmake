# The version is in the file XBUFFER_VERSION (without the prefix a case-insensitive file system would take it for the
# standard header <version>), and a second time in xbuffer/version.hpp; tools/check_repo.py compares the two.
# A release is MAJOR.MINOR.PATCH; a prerelease adds -(alpha|beta|preview|rc).NUMBER.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/../XBUFFER_VERSION")
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../XBUFFER_VERSION" XBUFFER_VERSION_FULL)
set(number "(0|[1-9][0-9]*)")
if(NOT XBUFFER_VERSION_FULL MATCHES "^(${number}\\.${number}\\.${number})(-((alpha|beta|preview|rc)\\.${number}))?$")
    message(FATAL_ERROR "XBUFFER_VERSION is not MAJOR.MINOR.PATCH[-(alpha|beta|preview|rc).NUMBER]: '${XBUFFER_VERSION_FULL}'")
endif()
set(XBUFFER_VERSION_NUMERIC "${CMAKE_MATCH_1}")
set(XBUFFER_VERSION_MAJOR "${CMAKE_MATCH_2}")
set(XBUFFER_VERSION_MINOR "${CMAKE_MATCH_3}")
set(XBUFFER_VERSION_PATCH "${CMAKE_MATCH_4}")
set(XBUFFER_VERSION_PRERELEASE "${CMAKE_MATCH_6}")
