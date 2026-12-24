// The library version, equal to the XBUFFER_VERSION file; a release changes both
// (docs/RELEASING.md). XBUFFER_VERSION_PRERELEASE names its identifier, such as "rc.1", and
// XBUFFER_VERSION_AT_LEAST ignores it. Also included from C.
#ifndef XBUFFER_VERSION_HPP
#define XBUFFER_VERSION_HPP

#define XBUFFER_VERSION_MAJOR 2
#define XBUFFER_VERSION_MINOR 5
#define XBUFFER_VERSION_PATCH 0
#define XBUFFER_VERSION_PRERELEASE ""
#define XBUFFER_VERSION_STRING "2.5.0"

#define XBUFFER_VERSION_AT_LEAST(major, minor, patch)                          \
    (XBUFFER_VERSION_MAJOR > (major) ||                                        \
     (XBUFFER_VERSION_MAJOR == (major) &&                                      \
      (XBUFFER_VERSION_MINOR > (minor) ||                                      \
       (XBUFFER_VERSION_MINOR == (minor) && XBUFFER_VERSION_PATCH >= (patch)))))

// The prerelease as one integer: kind * 1000000 + number (alpha 1, beta 2, preview 3, rc 4,
// stable 9).
#define XBUFFER_DETAIL_VERSION_PRERELEASE_CODE 9000000

#endif // XBUFFER_VERSION_HPP
