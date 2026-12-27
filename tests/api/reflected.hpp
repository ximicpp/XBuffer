// For a build of a test with C++26 reflection, included before its first line: the XBUFFER_RECORD lines of the test say
// nothing, and its records are described by xbuffer/ext/reflection.hpp.
#pragma once

#include <xbuffer/ext/reflection.hpp>

#undef XBUFFER_RECORD
#define XBUFFER_RECORD(...)
