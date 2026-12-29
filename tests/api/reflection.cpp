// Two sources of one description: the XBUFFER_RECORD lines of these records, and what C++26 reflection sees. Compiled only.
#include <xbuffer/ext/reflection.hpp>
#include <xbuffer/xbuffer.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

using namespace xbuffer;

namespace {

enum class Rank : std::uint16_t { none, captain };

struct Point {
    float x;
    float y;
};
struct Padded {
    std::uint8_t a;
    std::uint64_t b;
    char c;
};
struct Everything {
    bool alive;
    Rank rank;
    std::uint32_t id;
    XString name;
    XVector<Padded> list;
    XMap<XString, XVector<Point>> map;
    XOptional<Point> optional;
    std::array<XString, 3> array;
    Padded record;
    XSpare<16> spare;
};
// The order of the declarations counts, not that of the names.
struct Order {
    std::int32_t z;
    std::int32_t a;
    std::int32_t m;
};

}  // namespace

XBUFFER_RECORD(Point, x, y)
XBUFFER_RECORD(Padded, a, b, c)
XBUFFER_RECORD(Everything, alive, rank, id, name, list, map, optional, array, record, spare)
XBUFFER_RECORD(Order, z, a, m)
XBUFFER_MESSAGE(Everything, "test.Everything")

namespace {

template <class T>
consteval bool agrees() {
    return []<std::size_t... I>(std::index_sequence<I...>) {
        const auto field = [](std::size_t at, const auto& theirs, const image::Type& type) {
            const image::Field& ours = image::FieldsOf<T>::value[at];
            return ours.name == theirs.name && ours.offset == theirs.offset && ours.type == &type;
        };
        return image::FieldsOf<T>::value.size() == sizeof...(I) &&
               (field(I, image::ReflectedField<T, I>::member,
                      image::Described<typename image::ReflectedField<T, I>::type>::type) && ...);
    }(std::make_index_sequence<image::REFLECTED_FIELDS<T>>{});
}
static_assert(agrees<Point>());
static_assert(agrees<Padded>());
static_assert(agrees<Everything>());
static_assert(agrees<Order>());
static_assert(fingerprint<Everything>() != 0);

}  // namespace
