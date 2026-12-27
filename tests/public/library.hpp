// The library under test as `lib`: include/xbuffer, or 2.x with the interface of include/xbuffer that on_2x.hpp puts over
// it. The tests include nothing else of either, so the same source says where the two differ. A test that needs an extension
// sets TEST_WITH_TRANSACT or TEST_WITH_DELTA; the others show that the core works without one.
#pragma once

#if TEST_ON_2X
#include "on_2x.hpp"
#if TEST_WITH_DELTA
#include "on_2x_deltas.hpp"
#endif
#else
#include <xbuffer/xbuffer.hpp>
#if TEST_WITH_TRANSACT
#include <xbuffer/ext/transact.hpp>
#endif
#if TEST_WITH_DELTA
#include <xbuffer/ext/delta.hpp>
#endif

namespace lib = xbuffer;
#define TEST_MESSAGE XBUFFER_MESSAGE
#define TEST_CLIENT_MESSAGE XBUFFER_CLIENT_MESSAGE
#endif

namespace test {
#if TEST_ON_2X
inline constexpr bool ON_2X = true;
#else
inline constexpr bool ON_2X = false;
#endif
#if TEST_WITH_TRANSACT
inline constexpr bool WITH_TRANSACT = true;
#else
inline constexpr bool WITH_TRANSACT = false;
#endif
}  // namespace test
