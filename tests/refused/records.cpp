// Must not compile, except CASE_plain: a record used outside its buffer, padding where none is allowed, a
// pin that does not match, and a root type that is not a record.
#include "xbuffer.hpp"

#include <cstdint>

using namespace xbuffer;

struct Item {
    std::uint32_t id{};
    XString name;
};
struct Root { XVector<Item> items; };
struct Padded { std::uint8_t tag{}; std::uint64_t value{}; };
struct Plain { std::int32_t value = 7; };
struct Polymorphic {
    std::int32_t value = 7;
    virtual ~Polymorphic() = default;
};
XBUFFER_RECORD(Item, id, name)
XBUFFER_RECORD(Root, items)
XBUFFER_RECORD(Padded, tag, value)
XBUFFER_RECORD(Plain, value)
XBUFFER_REGISTER_SCHEMA_NAME(Root, "test.refused.records")

#if defined(CASE_require_no_padding)
XBUFFER_REQUIRE_NO_PADDING(Padded);
#elif defined(CASE_pin)   // value is an i32
XBUFFER_PIN_SCHEMA(Plain, "record[s:4,a:4]{@0:u32}");
#endif

int main() {
#if defined(CASE_copied_out)        // a local copy of a record with a string
    auto buffer = XBuffer<Root>::create();
    std::uint32_t sum = 0;
    (void)buffer.edit([&](Root& root) { Item copy = root.items[0]; sum += copy.id; });
    return static_cast<int>(sum);
#elif defined(CASE_from_outside)    // a record with a string, made outside a buffer
    auto buffer = XBuffer<Item>::create();
    Item local;
    buffer.root() = local;
#elif defined(CASE_plain)
    XUntypedBuffer buffer;
    return buffer.make<Plain>()->value == 7 ? 0 : 1;
#elif defined(CASE_polymorphic)
    XUntypedBuffer buffer;
    return buffer.make<Polymorphic>()->value == 7 ? 0 : 1;
#endif
}
