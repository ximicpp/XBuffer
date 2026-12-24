// Must not compile: a type that cannot be a wire type, sent with
// save_verified. One case per build, chosen by CASE_<case>;
// tests/CMakeLists.txt checks that the diagnostic names the rule broken, not
// only the generic "requires an admitted fixed-schema wire type".
#include "xbuffer.hpp"

#include <cstdint>
#include <string>

using namespace xbuffer;

#if defined(CASE_align)            // a SIMD-style vector in a container
struct alignas(16) Vec4 { float x, y, z, w; };
XBUFFER_RECORD(Vec4, x, y, z, w)
struct Mesh { std::int32_t id; XVector<Vec4> points; };
XBUFFER_RECORD(Mesh, id, points)
#elif defined(CASE_pointer)        // a pointer member
struct Mesh { std::int32_t id; const char* label; };
XBUFFER_RECORD(Mesh, id, label)
#elif defined(CASE_base)           // a base class
struct Shape { std::int32_t id; };
XBUFFER_RECORD(Shape, id)
struct Mesh : Shape { std::int32_t points; };
XBUFFER_RECORD_DERIVED(Mesh, (Shape), points)
#elif defined(CASE_recursive) || defined(CASE_recursive_load)  // a record in it holds itself
struct Part { std::int32_t id; XVector<Part> parts; };
XBUFFER_RECORD(Part, id, parts)
struct Mesh { std::int32_t id; XMap<std::int32_t, Part> parts; };
XBUFFER_RECORD(Mesh, id, parts)
#else
#error "define one CASE_<case>"
#endif
XBUFFER_REGISTER_SCHEMA_NAME(Mesh, "test.wire_admission.Mesh")

int main() {
#if defined(CASE_recursive_load)   // received only
    return XBuffer<Mesh>::try_load(std::string(64, '\0')).has_value() ? 0 : 1;
#else
    auto buffer = XBuffer<Mesh>::create(4096);
    return static_cast<int>(buffer.save_verified().size());
#endif
}
