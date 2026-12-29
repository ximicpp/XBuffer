// What the types of the interface are to the compiler: sizes, layout, what can be copied, moved and compared. Compiled only.
#include <xbuffer/xbuffer.hpp>

#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace xbuffer;

namespace shapes {   // not without a name: what is only declared needs types that other files can see

struct Plain {
    std::int32_t a;
    std::int16_t b;
};
struct Rich {
    std::uint32_t id;
    XString name;
    XVector<std::uint32_t> list;
};
struct Everything {
    Rich rich;
    XVector<Rich> vector;
    XMap<std::uint32_t, Rich> map;
    XOptional<Plain> plain;
    XOptional<Rich> optional;
    std::array<Rich, 2> array;
    XSpare<8> spare;
};
enum class Key : std::uint8_t { a, b };

}  // namespace shapes
XBUFFER_RECORD(shapes::Plain, a, b)
XBUFFER_RECORD(shapes::Rich, id, name, list)
XBUFFER_RECORD(shapes::Everything, rich, vector, map, plain, optional, array, spare)
XBUFFER_CLIENT_MESSAGE(shapes::Rich, "test.Rich")
XBUFFER_MESSAGE(shapes::Everything, "test.Everything")

using namespace shapes;

// The bytes of a container in its record.
static_assert(sizeof(XString) == 8 && alignof(XString) == 4);
static_assert(sizeof(XVector<double>) == 8 && alignof(XVector<double>) == 4);
static_assert(sizeof(XMap<XString, double>) == 8 && alignof(XMap<XString, double>) == 4);
static_assert(sizeof(XOptional<bool>) == 2 && sizeof(XOptional<Plain>) == 12 && sizeof(XOptional<double>) == 16);
static_assert(sizeof(XOptional<XString>) == 12 && alignof(XOptional<double>) == 8);
static_assert(sizeof(XSpare<5>) == 5 && alignof(XSpare<5>) == 1);

// A record is a plain aggregate with fields at known offsets. With containers it can be moved and not copied; without, it is
// trivially copyable.
template <class T>
constexpr bool ONLY_MOVES = std::is_standard_layout_v<T> && std::is_nothrow_destructible_v<T> &&
                            std::is_nothrow_default_constructible_v<T> && std::is_nothrow_move_constructible_v<T> &&
                            std::is_nothrow_move_assignable_v<T> && !std::is_copy_constructible_v<T> &&
                            !std::is_copy_assignable_v<T>;
static_assert(ONLY_MOVES<XString> && ONLY_MOVES<XVector<int>> && ONLY_MOVES<XMap<int, int>>);
static_assert(ONLY_MOVES<XOptional<Rich>> && ONLY_MOVES<Rich> && ONLY_MOVES<Everything>);
static_assert(std::is_aggregate_v<Rich> && std::is_aggregate_v<Everything>);
static_assert(std::is_trivially_copyable_v<Plain> && std::is_trivially_copyable_v<XOptional<Plain>>);

// What C# and Python find at the address of a buffer.
static_assert(std::is_standard_layout_v<XBuffer<Rich>> && sizeof(XSpace) == sizeof(image::Space));
static_assert(sizeof(XBuffer<Rich>) == sizeof(XSpace) && sizeof(XBuffer<Everything>) == sizeof(XSpace));

// The objects of a program.
static_assert(!std::is_copy_constructible_v<XBuffer<Rich>> && !std::is_copy_assignable_v<XBuffer<Rich>>);
static_assert(std::is_nothrow_move_constructible_v<XBuffer<Rich>> && std::is_nothrow_move_assignable_v<XBuffer<Rich>>);
static_assert(!std::is_convertible_v<std::size_t, XBuffer<Rich>>);
static_assert(!std::is_copy_constructible_v<XIncoming<Rich>> && std::is_nothrow_move_constructible_v<XIncoming<Rich>>);
static_assert(!std::is_default_constructible_v<XIncoming<Rich>>);
static_assert(!std::is_copy_constructible_v<XSpace> && !std::is_move_constructible_v<XSpace>);
static_assert(std::is_trivially_copyable_v<XReceiver<XLink::trusted>>);
static_assert(std::is_trivially_copyable_v<XWire> && std::is_trivially_copyable_v<XView<Rich>>);

// Bytes come from any container of bytes, but not from a string literal, which has a zero at its end.
static_assert(std::is_convertible_v<std::string, XBytes> && std::is_convertible_v<std::string_view, XBytes>);
static_assert(std::is_convertible_v<std::vector<std::byte>, XBytes>);
static_assert(std::is_convertible_v<std::vector<unsigned char>&, XBytes>);
static_assert(std::is_convertible_v<std::span<const std::byte>, XBytes> && std::is_convertible_v<std::span<char>, XBytes>);
static_assert(std::is_convertible_v<XWire, XBytes> && std::is_convertible_v<std::array<std::byte, 4>&, XBytes>);
static_assert(!std::is_convertible_v<const char (&)[4], XBytes> && !std::is_convertible_v<std::vector<int>, XBytes>);
static_assert(!std::is_convertible_v<const char*, XBytes>);

// Results.
static_assert(!XStatus(XErrc::over_limit) && XStatus());
static_assert(!std::is_convertible_v<XStatus, bool>);
static_assert(!XWire() && XWire(XErrc::no_space, 100).size() == 100 && XBytes(XWire(XErrc::no_space, 100)).empty());

// Text compares and assigns like a string_view.
template <class A, class B>
concept Compares = requires(const A& a, const B& b) {
    { a == b } -> std::same_as<bool>;
    { b == a } -> std::same_as<bool>;
    { a <=> b } -> std::same_as<std::strong_ordering>;
};
static_assert(Compares<XStringAccess, XStringAccess> && Compares<XStringAccess, std::string>);
static_assert(Compares<XStringAccess, std::string_view> && Compares<XStringAccess, const char*>);
static_assert(!Compares<XString, XString>);
static_assert(std::is_assignable_v<const XStringAccess&, const char*> && std::is_assignable_v<const XStringAccess&, std::string>);
static_assert(std::is_convertible_v<XStringAccess, std::string_view>);

// What in[field] gives.
template <class S, class F>
using Gives = std::remove_const_t<decltype(std::declval<S&>()[std::declval<F&>()])>;
static_assert(std::is_same_v<Gives<XSpace, XString>, XStringAccess>);
static_assert(std::is_same_v<Gives<XBuffer<Rich>, XVector<int>>, XVectorAccess<int>>);
static_assert(std::is_same_v<Gives<XSpace, XMap<int, Rich>>, XMapAccess<int, Rich>>);
static_assert(std::is_same_v<Gives<XSpace, XOptional<Rich>>, XOptionalAccess<Rich>>);
static_assert(std::is_same_v<Gives<XSpace, const XString>, std::string_view>);
static_assert(std::is_same_v<Gives<const XSpace, XString>, std::string_view>);
static_assert(std::is_same_v<Gives<const XBuffer<Rich>, XVector<int>>, std::span<const int>>);
static_assert(std::is_same_v<Gives<XSpace, const XMap<int, Rich>>, XMapView<int, Rich>>);
static_assert(std::is_same_v<Gives<const XView<Rich>, const XVector<int>>, std::span<const int>>);
static_assert(std::is_same_v<Gives<const XConstSpace, const XVector<int>>, std::span<const int>>);
static_assert(std::is_same_v<Gives<const XConstSpace, XString>, std::string_view>);
static_assert(std::is_same_v<Gives<const XConstSpace, XMap<int, Rich>>, XMapView<int, Rich>>);

// Everything that can be read is an argument for a function that reads; what can only be read is none for one that changes.
static_assert(std::is_convertible_v<XBuffer<Rich>&, XConstSpace> && std::is_convertible_v<const XBuffer<Rich>&, XConstSpace>);
static_assert(std::is_convertible_v<const XSpace&, XConstSpace> && std::is_convertible_v<const XView<Rich>&, XConstSpace>);
static_assert(!std::is_convertible_v<XConstSpace, XSpace&> && !std::is_convertible_v<const XBuffer<Rich>&, XSpace&>);
static_assert(std::is_trivially_copyable_v<XConstSpace> && sizeof(XConstSpace) == 2 * sizeof(void*));

// Lists and maps are ranges, and positions stay valid without the access.
static_assert(std::ranges::contiguous_range<XVectorAccess<Rich>> && std::ranges::borrowed_range<XVectorAccess<Rich>>);
static_assert(std::is_convertible_v<XVectorAccess<int>, std::span<int>>);
static_assert(std::is_convertible_v<XVectorAccess<int>, std::span<const int>>);
static_assert(std::ranges::random_access_range<XMapAccess<int, Rich>> && std::ranges::borrowed_range<XMapAccess<int, Rich>>);
static_assert(std::ranges::random_access_range<XMapView<XString, int>> && std::ranges::sized_range<XMapView<XString, int>>);

// Keys.
template <class M, class K>
concept Finds = requires(const M& map, K key) {
    { map[key] } -> std::same_as<typename M::mapped_type&>;
    { map.find(key) } -> std::same_as<typename M::iterator>;
    { map.contains(key) } -> std::same_as<bool>;
    { map.erase(key) } -> std::same_as<bool>;
};
static_assert(Finds<XMapAccess<std::uint32_t, int>, int> && Finds<XMapAccess<Key, int>, Key>);
static_assert(Finds<XMapAccess<Plain, int>, Plain> && Finds<XMapAccess<XString, int>, std::string>);
static_assert(Finds<XMapAccess<XString, int>, const char*> && Finds<XMapAccess<XString, int>, XStringAccess>);
static_assert(!Finds<XMapAccess<XString, int>, XString&>);   // its text is in the message: map[world[name]]
static_assert(!image::IS_KEY<char> && !image::IS_KEY<const int> && !image::IS_KEY<double> && image::IS_KEY<std::byte>);
static_assert(!Finds<XMapAccess<Key, int>, int> && !Finds<XMapAccess<std::uint32_t, int>, std::string>);

// A position is not an index, and an index is not a position, also when it is the literal 0.
bool positions(XSpace& in, XVector<int>& list, XMap<std::uint32_t, int>& map) {
    in[list].erase(in[list].begin());
    in[map].erase(in[map].begin());
    return in[map].erase(0);
}

// The description.
static_assert(image::type_of<Everything>().kind == image::Kind::record && image::type_of<Everything>().count == 7);
static_assert(image::type_of<Everything>().fields[2].type->value == &image::type_of<Rich>());
static_assert(image::type_of<Everything>().fields[5].name == "array" && image::type_of<Everything>().fields[5].type->count == 2);
static_assert(image::message_of<Rich>().to_players && !image::message_of<Everything>().to_players);
#if LONG_MAX == LLONG_MAX
static_assert(image::type_of<long>().kind == image::type_of<long long>().kind);
#endif
