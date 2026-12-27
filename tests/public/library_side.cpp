// One of the two shared libraries of test_libraries.cpp; SIDE_NAME is the name of its only visible function.
#include "library_side.hpp"

#if XBUFFER_SHARED_SCOPES == 2
XBUFFER_DEFINE_SHARED_SCOPES
#endif

SIDE_EXPORT side::Functions SIDE_NAME() { return side::functions(); }
