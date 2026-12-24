// Must not compile: XBUFFER_SCHEMA_FAMILY(Next, Base) where Next is not an
// add-only successor of Base. One case per build, chosen by CASE_<case>;
// tests/CMakeLists.txt checks each diagnostic. The cases that hold are in
// tests/test_schema_family.cpp.
#include "xbuffer.hpp"

#include <cstdint>

using namespace xbuffer;

namespace base {
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{};
    std::int32_t level{};
    XString name;
    XVector<Item> bag;
    XVector<XSpare<16>> later;
    std::uint8_t flag{};          // three bytes of padding follow
    std::int32_t power{};
    XSpare<16> spare{};
};
} // namespace base
XBUFFER_RECORD(base::Item, id, count)
XBUFFER_RECORD(base::Hero, id, level, name, bag, later, flag, power, spare)

namespace next {
#if defined(CASE_padding)          // a new field in what was padding
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::uint8_t side{};
    std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_removed)        // a field turned into spare bytes
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; XSpare<7> was_power{}; XSpare<16> spare{};
};
#elif defined(CASE_renamed)        // a field under another name
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t rank{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_type)           // int32 -> uint32
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::uint32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_container)      // a string taken from spare bytes
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XString title; XSpare<4> spare{};
};
#elif defined(CASE_spare_padding)  // spare bytes left as padding
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{};
    std::int32_t guild{}; std::uint8_t mood{}; std::int32_t vip{}; std::int32_t rank{};   // 3 spare bytes padding
};
#elif defined(CASE_moved)          // two fields swapped
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t level{}; std::int32_t id{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_element)        // a vector element grows: 8 -> 12 bytes
struct Item { std::int32_t id{}; std::int32_t count{}; std::int32_t extra{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_size)           // appended at the end: the record grows
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{}; std::int32_t extra{};
};
#elif defined(CASE_list)           // the kept list gets a record with a container
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Rune { XString name; std::int32_t level{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<Rune> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_nested_padding) // a nested record taken from spare bytes has internal padding
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct PaddedSub { std::uint8_t tag{}; std::uint32_t val{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; PaddedSub sub{}; XSpare<8> spare{};
};
#elif defined(CASE_list_padding)   // the kept list gets a plain record with internal padding
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct PaddedRune { std::uint8_t tag{}; std::int64_t id{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<PaddedRune> later;
    std::uint8_t flag{}; std::int32_t power{}; XSpare<16> spare{};
};
#elif defined(CASE_optional_container) // an optional string taken from spare bytes
struct Item { std::int32_t id{}; std::int32_t count{}; };
struct Hero {
    std::int32_t id{}; std::int32_t level{}; XString name; XVector<Item> bag; XVector<XSpare<16>> later;
    std::uint8_t flag{}; std::int32_t power{}; XOptional<XString> title;
};
#else
#error "define one CASE_<case>"
#endif
} // namespace next

#if defined(CASE_list)
XBUFFER_RECORD(next::Rune, name, level)
#elif defined(CASE_nested_padding)
XBUFFER_RECORD(next::PaddedSub, tag, val)
#elif defined(CASE_list_padding)
XBUFFER_RECORD(next::PaddedRune, tag, id)
#endif
#if defined(CASE_element)
XBUFFER_RECORD(next::Item, id, count, extra)
#else
XBUFFER_RECORD(next::Item, id, count)
#endif
#if defined(CASE_padding)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, side, power, spare)
#elif defined(CASE_removed)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, was_power, spare)
#elif defined(CASE_renamed)
XBUFFER_RECORD(next::Hero, id, rank, name, bag, later, flag, power, spare)
#elif defined(CASE_container)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, power, title, spare)
#elif defined(CASE_spare_padding)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, power, guild, mood, vip, rank)
#elif defined(CASE_moved)
XBUFFER_RECORD(next::Hero, level, id, name, bag, later, flag, power, spare)
#elif defined(CASE_size)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, power, spare, extra)
#elif defined(CASE_nested_padding)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, power, sub, spare)
#elif defined(CASE_optional_container)
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, power, title)
#else
XBUFFER_RECORD(next::Hero, id, level, name, bag, later, flag, power, spare)
#endif

XBUFFER_SCHEMA_FAMILY(next::Hero, base::Hero)

int main() { return 0; }
