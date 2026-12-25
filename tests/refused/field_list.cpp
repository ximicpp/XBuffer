// Must not compile: an XBUFFER_RECORD line that is wrong, and types that cannot be described by one.
#if defined(CASE_undescribed) || defined(CASE_std_element) || defined(CASE_std_set) || defined(CASE_proxy_undescribed)
#define XBUFFER_SCHEMA_BACKEND_DESCRIBE 1   // as without reflection
#endif
#include "xbuffer.hpp"

#include <cstdint>
#include <set>
#include <string>

using namespace xbuffer;

#if defined(CASE_omitted)         // member b is missing
namespace sdf { struct Neg { std::int32_t a{}; std::int32_t b{}; std::int32_t c{}; }; }
XBUFFER_RECORD(sdf::Neg, a, c)
#elif defined(CASE_order)
namespace sdf { struct Neg { std::int32_t a{}; std::int32_t b{}; }; }
XBUFFER_RECORD(sdf::Neg, b, a)
#elif defined(CASE_duplicate)     // the second a hides that b is missing
namespace sdf { struct Neg { std::int32_t a{}; std::int32_t b{}; std::int32_t c{}; }; }
XBUFFER_RECORD(sdf::Neg, a, a, c)
#elif defined(CASE_array)
namespace sdf { struct Neg { std::int32_t a{}; std::uint8_t tail[3]{}; }; }
XBUFFER_RECORD(sdf::Neg, a)
#elif defined(CASE_padding)       // the missing byte looks like padding: only the count of initializers shows it
namespace sdf { struct Neg { std::uint8_t a{}; std::uint8_t hidden{}; std::uint16_t c{}; std::int64_t b{}; }; }
XBUFFER_RECORD(sdf::Neg, a, c, b)
#elif defined(CASE_namespace)     // not at global scope
namespace sdf {
struct Unit { std::int32_t a{}; std::int32_t b{}; };
XBUFFER_RECORD(Unit, a, b)
}
#elif defined(CASE_promise)       // C++26: reflection sees that the record is not an ordinary one
namespace sdf { struct Neg { std::int32_t a{}; ~Neg() {} }; }
XBUFFER_RECORD(sdf::Neg, a)
#elif defined(CASE_base)          // its field list names the base
namespace sdf { struct Entity { std::int32_t id{}; }; struct Neg : Entity { std::int32_t a{}; }; }
XBUFFER_RECORD(sdf::Entity, id)
XBUFFER_RECORD_DERIVED(sdf::Neg, (sdf::Entity), a)
#elif defined(CASE_base_unnamed)  // its field list does not
namespace sdf { struct Entity { std::int32_t id{}; }; struct Neg : Entity { std::int32_t a{}; }; }
XBUFFER_RECORD(sdf::Neg, a)
#elif defined(CASE_base_reflected) || defined(CASE_base_nested)   // C++26: no field list
namespace sdf {
struct Entity { std::int32_t id{}; };
struct Unit : Entity { std::int32_t a{}; };
struct Root { XVector<Unit> units; };
}
#elif defined(CASE_pointer)
namespace sdf { struct Root { std::int64_t id{}; Root* next{}; }; }
XBUFFER_RECORD(sdf::Root, id, next)
#elif defined(CASE_std_string)
namespace sdf { struct Root { std::int32_t id{}; std::string name; }; }
XBUFFER_RECORD(sdf::Root, id, name)
#elif defined(CASE_std_element)
namespace sdf { struct Root { XMap<std::int32_t, std::string> names; }; }
XBUFFER_RECORD(sdf::Root, names)
#elif defined(CASE_std_set)
namespace sdf { struct Root { XVector<std::set<std::int32_t>> tags; }; }
XBUFFER_RECORD(sdf::Root, tags)
#elif defined(CASE_undescribed)
namespace sdf { struct Root { std::int32_t a{}; }; }
#elif defined(CASE_proxy_undescribed)
namespace sdf { struct Root { std::int32_t id{}; XString name; }; }
#else
#error "define one CASE_<case>"
#endif

int main() {
#if defined(CASE_undescribed)
    return XUntypedBuffer::create<sdf::Root>().root<sdf::Root>().a;
#elif defined(CASE_proxy_undescribed)
    auto buffer = XBuffer<sdf::Root>::create(1024);
    return static_cast<int>(buffer.root().size());
#elif defined(CASE_std_element)
    auto buffer = XBuffer<sdf::Root>::create(1024);
    (void)buffer.edit([](sdf::Root& r) { r.names[1] = "a name"; });
#elif defined(CASE_std_set)
    auto buffer = XBuffer<sdf::Root>::create(1024);
    (void)buffer.edit([](sdf::Root& r) { r.tags.emplace_back(); });
#elif defined(CASE_base_reflected)
    return XBuffer<sdf::Unit>::create(1024).ok() ? 0 : 1;
#elif defined(CASE_base_nested) || defined(CASE_pointer) || defined(CASE_std_string)
    auto buffer = XBuffer<sdf::Root>::create(1024);
    return buffer.ok() ? 0 : 1;
#endif
}
