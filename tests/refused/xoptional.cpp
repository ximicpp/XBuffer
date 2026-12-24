// Must not compile: XOptional's state is a library enum, so no user value
// converts to it, and an XOptional<T> of a built-in array is refused. One case
// per build, chosen by CASE_<case>; tests/CMakeLists.txt checks each
// diagnostic. The forms that compile ({}, copies, XOptional<T>::of) are in
// tests/test_xoptional.cpp.
#include "xbuffer.hpp"

#include <cstdint>

using namespace xbuffer;

struct Unit {
    std::int32_t id{};
    XOptional<std::int32_t> hp;
};
XBUFFER_RECORD(Unit, id, hp)

#if defined(CASE_value)          // XOptional<T>{x} would put x in the state byte
XOptional<std::int32_t> a{5};
#elif defined(CASE_elision)      // brace elision into a record: the same
Unit u{1, 100};
#elif defined(CASE_array)        // a built-in array value
XOptional<std::int32_t[4]> a;
#else
#error "define one CASE_<case>"
#endif

int main() { return 0; }
