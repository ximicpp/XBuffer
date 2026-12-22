// Must not compile: assigning to a temporary proxy of a record, a container, an
// optional, a variant or an array (`u.items()[0] = u.items()[1]`). A proxy's
// `=` makes the proxy name another object, so on a temporary it changed nothing
// and reported nothing. One case per build, chosen by PROXY_ASSIGN_FAIL_<CASE>;
// tests/CMakeLists.txt checks that the assignment is a deleted function. What
// compiles (`=` between named proxies, scalar and string values) is in
// tests/test_write_arguments.cpp.
#include "../../xbuffer.hpp"

#include <cstdint>

using namespace xbuffer;

struct Unit {
    std::int32_t id{};
    XString name;
};
struct Root {
    XVector<Unit> units;
    XVector<std::int32_t> ints;
    XSet<std::int32_t> keys;
    XMap<std::int32_t, std::int32_t> map;
    XOptional<XString> optional;
    XVariant<std::int32_t, float> variant;
    std::int32_t slots[4]{};
};
XBUFFER_RECORD(Unit, id, name)
XBUFFER_RECORD(Root, units, ints, keys, map, optional, variant, slots)

int main() {
    auto a = XBuffer<Root>::create();
    auto b = XBuffer<Root>::create();
    auto p = a.root();
    auto q = b.root();
#if defined(PROXY_ASSIGN_FAIL_RECORD)
    p.units()[0] = p.units()[1];
#elif defined(PROXY_ASSIGN_FAIL_VECTOR)
    p.ints() = q.ints();
#elif defined(PROXY_ASSIGN_FAIL_SET)
    p.keys() = q.keys();
#elif defined(PROXY_ASSIGN_FAIL_MAP)
    p.map() = q.map();
#elif defined(PROXY_ASSIGN_FAIL_OPTIONAL)
    p.optional() = q.optional();
#elif defined(PROXY_ASSIGN_FAIL_VARIANT)
    p.variant() = q.variant();
#elif defined(PROXY_ASSIGN_FAIL_ARRAY)
    p.slots() = q.slots();
#elif defined(PROXY_ASSIGN_FAIL_NAMED)   // from a named proxy too
    const auto unit = p.units()[1];
    p.units()[0] = unit;
#else
#error "define one PROXY_ASSIGN_FAIL_<CASE>"
#endif
    return 0;
}
