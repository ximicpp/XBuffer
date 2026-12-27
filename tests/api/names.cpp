// The types of a program may have the names that the library uses inside. Compiled only.
#include <xbuffer/ext/evolution.hpp>
#include <xbuffer/xbuffer.hpp>

#include <cstdint>

namespace image {
struct Pixel {
    std::uint32_t color;
};
}  // namespace image

struct Head {
    std::int32_t id;
};
struct Record {
    image::Pixel pixel;
    Head head;
};
struct Table {
    xbuffer::XVector<Record> records;
    xbuffer::XSpare<8> spare;
};
struct Type {
    xbuffer::XVector<Record> records;
    Head head;
    xbuffer::XSpare<4> spare;
};

XBUFFER_RECORD(image::Pixel, color)
XBUFFER_RECORD(Head, id)
XBUFFER_RECORD(Record, pixel, head)
XBUFFER_RECORD(Table, records, spare)
XBUFFER_RECORD(Type, records, head, spare)
XBUFFER_CLIENT_MESSAGE(Table, "test.Table")
XBUFFER_CLIENT_MESSAGE(Type, "test.Table")
XBUFFER_EVOLVES(Type, Table)

static_assert(xbuffer::fingerprint<Type>() == xbuffer::fingerprint<Table>());
