// The library under test as `lib`: include/xbuffer, or 2.x with the interface of include/xbuffer that on_2x.hpp puts over
// it. The tests include nothing else of either, so the same source says where the two differ.
#pragma once

#if TEST_ON_2X
#include "on_2x.hpp"
#else
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/xbuffer.hpp>

namespace lib = xbuffer;
#define TEST_MESSAGE XBUFFER_MESSAGE
#define TEST_CLIENT_MESSAGE XBUFFER_CLIENT_MESSAGE
#endif
