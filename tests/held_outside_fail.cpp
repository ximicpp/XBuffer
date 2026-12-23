// Must not compile: a local copy of a record with a string. GCC and Clang quote
// the deleted constructor with the comment that says what to write; MSVC
// reports C2280.
#include "xbuffer.hpp"
#include <cstdint>

struct Held {
    std::uint32_t id{};
    xbuffer::XString name;
};
struct HeldRoot {
    xbuffer::XVector<Held> items;
};
XBUFFER_RECORD(Held, id, name)
XBUFFER_RECORD(HeldRoot, items)
XBUFFER_REGISTER_SCHEMA_NAME(HeldRoot, "test.HeldRoot")

int main() {
    auto buffer = xbuffer::XBuffer<HeldRoot>::create();
    std::uint32_t sum = 0;
    (void)buffer.edit([&](HeldRoot& root) { Held copy = root.items[0]; sum += copy.id; });
    return static_cast<int>(sum);
}
