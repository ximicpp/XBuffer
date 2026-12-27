// What the types of the interface are to the compiler: sizes, layout, what can be copied, moved and compared. Compiled only.
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/xbuffer.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace xbuffer;

namespace {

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

}  // namespace

XBUFFER_RECORD(Plain, a, b)
XBUFFER_RECORD(Rich, id, name, list)
XBUFFER_RECORD(Everything, rich, vector, map, plain, optional, array, spare)
XBUFFER_CLIENT_MESSAGE(Rich, "test.Rich")
XBUFFER_MESSAGE(Everything, "test.Everything")

// The bytes of a container in its record.
static_assert(sizeof(XString) == 12 && alignof(XString) == 4);
static_assert(sizeof(XVector<double>) == 12 && alignof(XVector<double>) == 4);
static_assert(sizeof(XMap<XString, double>) == 12 && alignof(XMap<XString, double>) == 4);
static_assert(sizeof(XOptional<bool>) == 2 && sizeof(XOptional<Plain>) == 12 && sizeof(XOptional<double>) == 16);
static_assert(sizeof(XOptional<XString>) == 16 && alignof(XOptional<double>) == 8);
static_assert(sizeof(XSpare<5>) == 5 && alignof(XSpare<5>) == 1);

// A record is a plain aggregate with fields at known offsets. With containers it can be assigned, but not copied out of
// its buffer; without, it is trivially copyable.
template <class T>
constexpr bool STAYS_IN_BUFFER = std::is_standard_layout_v<T> && std::is_trivially_destructible_v<T> &&
                                 std::is_nothrow_default_constructible_v<T> && std::is_copy_assignable_v<T> &&
                                 !std::is_copy_constructible_v<T> && !std::is_move_constructible_v<T>;
static_assert(STAYS_IN_BUFFER<XString> && STAYS_IN_BUFFER<XVector<int>> && STAYS_IN_BUFFER<XMap<int, int>>);
static_assert(STAYS_IN_BUFFER<XOptional<Rich>> && STAYS_IN_BUFFER<Rich> && STAYS_IN_BUFFER<Everything>);
static_assert(std::is_aggregate_v<Rich> && std::is_aggregate_v<Everything>);
static_assert(std::is_trivially_copyable_v<Plain> && std::is_trivially_copyable_v<XOptional<Plain>>);
static_assert(XFixed<Plain> && !XFixed<Rich> && !XFixed<int> && fixed_size<Plain> == 24);

// The objects of a program.
static_assert(!std::is_copy_constructible_v<XBuffer<Rich>> && !std::is_copy_assignable_v<XBuffer<Rich>>);
static_assert(std::is_nothrow_move_constructible_v<XBuffer<Rich>> && std::is_nothrow_move_assignable_v<XBuffer<Rich>>);
static_assert(!std::is_convertible_v<std::size_t, XBuffer<Rich>>);
static_assert(!std::is_copy_constructible_v<XIncoming<Rich>> && std::is_nothrow_move_constructible_v<XIncoming<Rich>>);
static_assert(!std::is_default_constructible_v<XIncoming<Rich>>);
static_assert(!std::is_copy_constructible_v<XDeltaSender<Rich>> && std::is_nothrow_move_constructible_v<XDeltaSender<Rich>>);
static_assert(std::is_trivially_copyable_v<XDeltaReceiver<Rich>> && std::is_trivially_copyable_v<XReceiver<XLink::trusted>>);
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
static_assert(!XStatus(XErrc::over_limit) && XStatus(XErrc::over_limit, true).applied() && XStatus().applied());
static_assert(!std::is_convertible_v<XStatus, bool>);
static_assert(!XWire() && XWire(XErrc::no_space, 100).size() == 100 && XBytes(XWire(XErrc::no_space, 100)).empty());

// Text compares and assigns like a string_view.
template <class A, class B>
concept Compares = requires(const A& a, const B& b) {
    { a == b } -> std::same_as<bool>;
    { b == a } -> std::same_as<bool>;
    { a <=> b } -> std::same_as<std::strong_ordering>;
};
static_assert(Compares<XString, XString> && Compares<XString, std::string> && Compares<XString, std::string_view>);
static_assert(Compares<XString, const char*>);
static_assert(std::is_assignable_v<XString&, const char*> && std::is_assignable_v<XString&, std::string>);
static_assert(std::is_convertible_v<const XString&, std::string_view>);

// A list of strings takes all text that a string takes.
void strings(XVector<XString>& names, const XVector<XString>& others, const std::vector<std::string>& strings,
             const std::vector<const char*>& literals) {
    names.emplace_back("abc");
    names.emplace_back(strings[0]);
    names.emplace_back(others[0]);
    names.assign(strings);
    names.append(strings);
    names.append(literals);
    names.append(others);
    names.insert(names.begin(), strings.begin(), strings.end());
}

// Keys.
template <class M, class K>
concept Finds = requires(M& map, const M& constant, K key) {
    { map[key] } -> std::same_as<typename M::mapped_type&>;
    { map.find(key) } -> std::same_as<typename M::iterator>;
    { constant.find(key) } -> std::same_as<typename M::const_iterator>;
    { map.contains(key) } -> std::same_as<bool>;
    { map.erase(key) } -> std::same_as<bool>;
};
static_assert(Finds<XMap<std::uint32_t, int>, int> && Finds<XMap<Key, int>, Key> && Finds<XMap<Plain, int>, Plain>);
static_assert(Finds<XMap<XString, int>, std::string> && Finds<XMap<XString, int>, const char*>);
static_assert(Finds<XMap<XString, int>, const XString&>);
static_assert(!image::IS_KEY<char> && !image::IS_KEY<const int> && !image::IS_KEY<double> && image::IS_KEY<std::byte>);
static_assert(!Finds<XMap<Key, int>, int> && !Finds<XMap<std::uint32_t, int>, std::string>);

// A position is not an index, and an index is not a position, also when it is the literal 0.
bool positions(XVector<int>& vector, XMap<std::uint32_t, int>& map) {
    vector.erase(vector.begin());
    map.erase(map.begin());
    return map.erase(0);
}

// The description.
static_assert(image::type_of<Everything>().kind == image::Kind::record && image::type_of<Everything>().count == 7);
static_assert(image::type_of<Everything>().fields[2].type->value == &image::type_of<Rich>());
static_assert(image::type_of<Everything>().fields[5].name == "array" && image::type_of<Everything>().fields[5].type->count == 2);
static_assert(image::message_of<Rich>().to_players && !image::message_of<Everything>().to_players);
#if LONG_MAX == LLONG_MAX
static_assert(image::type_of<long>().kind == image::type_of<long long>().kind);
#endif
