// Must not compile: a record with a string, made outside a buffer, assigned to
// a proxy. tests/CMakeLists.txt checks that the error says what to write.
#include "xbuffer.hpp"

#include <cstdint>

struct Item {
    std::int32_t id{};
    xbuffer::XString name;
};
XBUFFER_RECORD(Item, id, name)

int main() {
    auto buffer = xbuffer::XBuffer<Item>::create();
    Item local;
    local.id = 1;
    buffer.root() = local;
    return buffer.ok() ? 0 : 1;
}
