// Must not compile: an XVariant alternative outside the scope rule (a type
// every byte pattern of which is valid and that owns no block), a duplicate
// alternative, and a value put straight into the bytes. One case per build,
// chosen by CASE_<case>; tests/CMakeLists.txt checks each
// diagnostic. The forms that compile are in tests/test_xvariant.cpp.
#include "xbuffer.hpp"

#include <cstdint>

using namespace xbuffer;

struct Damage { std::int32_t amount{}; std::int32_t source{}; };
struct Flagged { std::int32_t id{}; bool on{}; };   // a bool inside
XBUFFER_RECORD(Damage, amount, source)
XBUFFER_RECORD(Flagged, id, on)

#if defined(CASE_bool)            // a bool alternative: two of its byte patterns are valid
struct Msg { std::int32_t id{}; XVariant<bool, std::int32_t> v; };
#elif defined(CASE_record_bool)   // a record alternative that holds a bool
struct Msg { std::int32_t id{}; XVariant<Damage, Flagged> v; };
#elif defined(CASE_container)     // a container alternative owns a block
struct Msg { std::int32_t id{}; XVariant<XString, std::int32_t> v; };
#elif defined(CASE_duplicate)     // the same alternative twice
struct Msg { std::int32_t id{}; XVariant<Damage, std::int32_t, Damage> v; };
#elif defined(CASE_init)          // XVariant<...>{x} would put x in the bytes
struct Msg { std::int32_t id{}; XVariant<std::int32_t, Damage> v; };
XVariant<std::int32_t, Damage> v{7};
#else
#error "define one CASE_<case>"
#endif
XBUFFER_RECORD(Msg, id, v)
XBUFFER_REGISTER_SCHEMA_NAME(Msg, "test.xvariant.ScopeFail")

int main() {
    auto buffer = XBuffer<Msg>::create(4096);
    return static_cast<int>(buffer.save_verified().size());
}
