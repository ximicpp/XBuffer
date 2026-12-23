// Must NOT compile: a container of a std type. Without reflection (field lists
// forced) the error says what to use instead, not that std::string lacks an
// XBUFFER_RECORD line.
// CTest schema_describe_std_element_fail requires the diagnostic.
#define XBUFFER_SCHEMA_BACKEND_DESCRIBE 1
#include "xbuffer.hpp"
#include <cstdint>
#include <string>

namespace sdf { struct Names { xbuffer::XMap<std::int32_t, std::string> names; }; }
XBUFFER_RECORD(sdf::Names, names)

int main() {
    auto buffer = xbuffer::XBuffer<sdf::Names>::create(1024);
    (void)buffer.edit([](sdf::Names& r) { r.names[1] = "a name"; });
    return buffer.ok() ? 0 : 1;
}
