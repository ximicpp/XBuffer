// One of the two shared libraries of test_libraries.cpp; SIDE_NAME is the name of its only visible function.
#include "library_side.hpp"

SIDE_EXPORT side::Functions SIDE_NAME() { return side::functions(); }
