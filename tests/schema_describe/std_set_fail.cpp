// Must NOT compile: a std::set, which <xbuffer.hpp> knows without including
// <set>. The error (field lists forced) says to use XSet.
// CTest schema_describe_std_set_fail requires the diagnostic.
#define XBUFFER_SCHEMA_BACKEND_DESCRIBE 1
#include "xbuffer.hpp"
#include <cstdint>
#include <set>

namespace sdf { struct Tags { xbuffer::XVector<std::set<std::int32_t>> tags; }; }
XBUFFER_RECORD(sdf::Tags, tags)

int main() {
    auto buffer = xbuffer::XBuffer<sdf::Tags>::create(1024);
    (void)buffer.edit([](sdf::Tags& r) { r.tags.emplace_back(); });
    return buffer.ok() ? 0 : 1;
}
