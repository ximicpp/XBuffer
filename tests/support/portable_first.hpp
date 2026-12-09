#pragma once
// On a big-endian host (XBUFFER_PORTABLE=1) the delta entries take their
// conversions from contrib/portable, which comes before any XBuffer header
// there (contrib/portable/README.md). A test that uses them includes this
// file after the configuration macros it sets and before any XBuffer header;
// on a little-endian host it includes nothing, unless the executable takes
// the big-endian receive path there too (XBUFFER_TEST_DELTA_WIRE_PATH).
#if (defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__) || \
    defined(XBUFFER_TEST_DELTA_WIRE_PATH)
#  include "../../contrib/portable/xbuffer_portable.hpp"
#endif
